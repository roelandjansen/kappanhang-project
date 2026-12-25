#include "civ_control.h"
#include "control_stream.h"
#include "serial_stream.h"
#include "status_log.h"
#include "args.h"
#include "log.h"
#include "audio_kiwi.h"

//
// CI-V radio control - ICOM RS-BA1 protocol implementation
//
// Manages all radio control operations via CI-V (Computer Interface V) protocol.
// This is the core of kappanhang's radio control functionality.
//
// Key responsibilities:
// - Frequency/mode/filter control and monitoring
// - Band table management (HF, VHF/UHF, IC-705 all-band)
// - Antenna tuner control (toggle, tune cycle, status tracking)
// - Power control (on/off, transmit, standby)
// - Dual receiver control (main/sub, tracking, dualwatch)
// - RF controls (power, gain, squelch, preamp, AGC, NR, NB)
// - Split/VFO control
// - Tuning step management
// - Command/response matching via reply queue
// - Debounced status logging (200ms quiet period)
//
// CI-V Protocol:
// - Commands sent as binary packets over serial stream
// - Radio echoes commands back (used for response matching)
// - Replies follow echo with FA (OK) or FB (NG/error)
// - All packets: FE FE <to> <from> <cmd> [data...] FD
//
// Reply Queue:
// - Each sent command pushed to circular queue
// - Echo matching identifies which command succeeded/failed
// - Handles multiple commands in flight simultaneously
// - Queue size: 8 entries
//
// Status Logging:
// - Frequency/mode/filter changes debounced (200ms quiet period)
// - Logs *last* state after burst, not intermediate values
// - Tuning step changes debounced (800ms quiet period)
// - Prevents duplicate log spam during continuous tuning
//
// Band Tables:
// - HF bands: IC-7610, IC-7851, IC-7300 (160m-6m)
// - VHF/UHF: IC-9700 (2m, 70cm, 23cm)
// - IC-705: All-band (HF + VHF/UHF + FM + airband)
// - Auto-selected from device name or --model override
//
// Antenna Tuner:
// - Toggle on/off (independent of tune cycle)
// - Tune cycle: sends two commands 150ms apart
// - Rate-limited to prevent overwhelming RS-BA1 server
// - Status tracked and logged
//
// Thread Safety:
// - Called from main thread (hotkeys) and network thread (CI-V replies)
// - No internal locking (assumes external synchronization)
//

// g_control_stream defined in main.c, need device_name for band table selection
extern control_stream_t g_control_stream;

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>

//
// Global CI-V control state
//

civ_control_t g_civ_control = {0};

//
// Pending freq/mode/filter state (debounced logging)
//
// Set on any change, flushed after 200ms quiet period.
// Ensures we always log the *last* state rather than first of a burst.
//

static bool     g_freqmode_pending = false;      // Pending log?
static uint32_t g_pending_freq = 0;              // Pending frequency
static int      g_pending_mode_idx = -1;         // Pending mode index
static int      g_pending_filter_idx = -1;       // Pending filter index
static struct timespec g_pending_at = {0};       // Time of last change

static uint32_t g_last_printed_freq = 0;         // Last logged frequency
static bool     g_audio_status_printed = false;  // Audio monitor status shown?
static bool     g_settled_announced = false;      // "ready" feedback emitted once?

//
// Reply queue for command/response matching
//
// Each sent command is pushed here so FA/FB replies can be matched correctly
// even when multiple commands are in flight.
//
// Flow:
// 1. Send command → push to queue
// 2. Radio echoes command → mark echo_seen
// 3. Radio sends FA (OK) or FB (NG) → match and process
//
// The rig always echoes the full command before sending FA/FB.
// We match on the echo (cmd byte + optional sub byte) to identify the
// pending entry, then act on the subsequent FA/FB.
//

#define REPLY_QUEUE_SIZE 8

typedef struct {
	char    name[32];    // Command name (for logging)
	uint8_t cmd_byte;    // data[4] of sent frame (primary command)
	uint8_t sub_byte;    // data[5] of sent frame (sub-command)
	bool    has_sub;     // true when sub_byte is meaningful
	bool    echo_seen;   // true after echo frame matched
	uint32_t freq;       // Saved freq for setMainFreq/setSubFreq FA messages
} reply_entry_t;

static reply_entry_t g_reply_queue[REPLY_QUEUE_SIZE];
static int           g_reply_queue_head = 0;  // Next slot to write
static int           g_reply_queue_tail = 0;  // Next slot to read
static int           g_reply_queue_len  = 0;  // Current queue length

//
// MOD source of an earlier connection in this run that was not restored
//

static bool g_mod_kept          = false;  // Values below are valid
static int  g_mod_kept_saved    = 0;      // The rig's original setting
static bool g_mod_kept_user_set = false;  // Set by the user: not to be restored

//
// Last printed state (for duplicate suppression)
//

static int      g_last_printed_mode_idx = -1;    // Last logged mode
static int      g_last_printed_filter_idx = -1;  // Last logged filter
static int      g_last_printed_data_mode = -1;   // Last logged data mode
static int      g_last_printed_ts_value = -1;    // Last logged tuning step
static bool     g_last_printed_vfo_b = false;    // Last logged VFO state
static uint32_t g_last_printed_sub_freq = 0;     // Last logged sub frequency

//
// Tuning step tracking (debounced)
//
// Last TS value we logged (UINT32_MAX = not yet known, suppress first log)
// TS value we sent to rig (0xFF = none pending)
// After confirming TS change, ignore unsolicited packets for 800ms
//

static uint32_t        g_last_logged_ts       = UINT32_MAX;  // Last logged TS
static uint8_t         g_ts_value_requested   = 0xFF;        // Pending TS request
static struct timespec g_ts_confirmed_at       = {0};        // Time of last TS confirm

//
// Operating mode definitions (LSB, USB, AM, CW, etc.)
//

static const civ_operating_mode_t civ_operating_modes[] = {
	{"LSB",    0x00}, {"USB",    0x01}, {"AM",     0x02}, {"CW",     0x03},
	{"RTTY",   0x04}, {"FM",     0x05}, {"WFM",    0x06}, {"CW-R",   0x07},
	{"RTTY-R", 0x08}, {"DV",     0x17}
};
#define CIV_OPERATING_MODES_COUNT (sizeof(civ_operating_modes)/sizeof(civ_operating_modes[0]))

//
// Filter definitions (FIL1, FIL2, FIL3)
//

static const civ_filter_t civ_filters[] = {
	{"FIL1", 0x01}, {"FIL2", 0x02}, {"FIL3", 0x03}
};
#define CIV_FILTERS_COUNT (sizeof(civ_filters)/sizeof(civ_filters[0]))

//
// Band tables for different radio models
//

// HF bands: IC-7610, IC-7851, IC-7300 (also HF portion of IC-9700)
static civ_band_t civ_bands_hf[] = {
	{1800000,   1999999,   0},    // 160m
	{3400000,   4099999,   0},    // 80m
	{6900000,   7499999,   0},    // 40m
	{9900000,   10499999,  0},    // 30m
	{13900000,  14499999,  0},    // 20m
	{17900000,  18499999,  0},    // 17m
	{20900000,  21499999,  0},    // 15m
	{24400000,  25099999,  0},    // 12m
	{28000000,  29999999,  0},    // 10m
	{50000000,  54000000,  0},    // 6m
	{0, 0, 0}  // Sentinel
};

// VHF/UHF bands: IC-9700
static civ_band_t civ_bands_vhfuhf[] = {
	{144000000, 148000000, 0},    // 2m
	{420000000, 450000000, 0},    // 70cm
	{1240000000, 1300000000, 0},  // 23cm
	{0, 0, 0}  // Sentinel
};

// All-band: IC-705 (HF + VHF/UHF + wide FM + airband)
static civ_band_t civ_bands_705[] = {
	{1800000,   1999999,   0},    // 160m
	{3400000,   4099999,   0},    // 80m
	{6900000,   7499999,   0},    // 40m
	{9900000,   10499999,  0},    // 30m
	{13900000,  14499999,  0},    // 20m
	{17900000,  18499999,  0},    // 17m
	{20900000,  21499999,  0},    // 15m
	{24400000,  25099999,  0},    // 12m
	{28000000,  29999999,  0},    // 10m
	{50000000,  54000000,  0},    // 6m
	{74800000,  107999999, 0},    // FM broadcast (RX only)
	{108000000, 136999999, 0},    // Airband (RX only)
	{144000000, 148000000, 0},    // 2m
	{420000000, 450000000, 0},    // 70cm
	{0, 0, 0}  // Sentinel
};

//
// Active band table (selected based on radio model detection)
//

static civ_band_t* civ_bands = civ_bands_hf;
static int civ_bands_count = sizeof(civ_bands_hf) / sizeof(civ_bands_hf[0]);

//
// Select appropriate band table based on radio model
//
// Order of precedence:
// 1. --model command-line override
// 2. Device name detection (IC-7610, IC-9700, IC-705, etc.)
// 3. Default: HF bands
//

static void select_band_table(const char* device_name) {
	// Check command-line override first
	if (args_radio_model > 0) {
		log_debug("using command-line model override: %d", args_radio_model);
		if (args_radio_model == 705) {
			civ_bands = civ_bands_705;
			civ_bands_count = sizeof(civ_bands_705) / sizeof(civ_bands_705[0]);
			log_print("using IC-705 band table (HF + FM/Air RX + VHF/UHF)");
			g_civ_control.radio_model = 705;
			g_civ_control.has_sub_rx = false;
			g_civ_control.has_wfm    = true;
			g_civ_control.has_dv     = true;
		} else if (args_radio_model == 9700) {
			civ_bands = civ_bands_vhfuhf;
			civ_bands_count = sizeof(civ_bands_vhfuhf) / sizeof(civ_bands_vhfuhf[0]);
			log_print("using IC-9700 band table (2m/70cm/23cm)");
			g_civ_control.radio_model = 9700;
			g_civ_control.has_sub_rx = false;
			g_civ_control.has_wfm    = false;
			g_civ_control.has_dv     = true;
		} else if (args_radio_model == 7610 || args_radio_model == 7851 ||
		           args_radio_model == 7760) {
			civ_bands = civ_bands_hf;
			civ_bands_count = sizeof(civ_bands_hf) / sizeof(civ_bands_hf[0]);
			log_print("using standard HF band table (160m-6m) for model %d", args_radio_model);
			g_civ_control.radio_model = args_radio_model;
			g_civ_control.has_sub_rx = true;
			g_civ_control.has_wfm    = false;
			g_civ_control.has_dv     = false;
		} else {
			// Any other model number (7300, etc.) gets HF bands, no sub rx
			civ_bands = civ_bands_hf;
			civ_bands_count = sizeof(civ_bands_hf) / sizeof(civ_bands_hf[0]);
			log_print("using standard HF band table (160m-6m) for model %d", args_radio_model);
			g_civ_control.radio_model = args_radio_model > 0 ? args_radio_model : 7300;
			g_civ_control.has_sub_rx = false;
			g_civ_control.has_wfm    = false;
			g_civ_control.has_dv     = false;
		}
		return;
	}

	// Auto-detect from device name
	if (!device_name || !device_name[0]) {
		// No device name yet, use default HF bands
		civ_bands = civ_bands_hf;
		civ_bands_count = sizeof(civ_bands_hf) / sizeof(civ_bands_hf[0]);
		return;
	}

	log_debug("auto-detecting band table from device name: %s", device_name);

	if (strstr(device_name, "IC-705")) {
		civ_bands = civ_bands_705;
		civ_bands_count = sizeof(civ_bands_705) / sizeof(civ_bands_705[0]);
		log_print("using IC-705 band table (HF + FM/Air RX + VHF/UHF)");
		g_civ_control.radio_model = 705;
		g_civ_control.has_sub_rx = false;
		g_civ_control.has_wfm    = true;
		g_civ_control.has_dv     = true;
	} else if (strstr(device_name, "IC-905")) {
		civ_bands = civ_bands_705;  // Use IC-705 bands for now (HF+VHF+UHF coverage)
		civ_bands_count = sizeof(civ_bands_705) / sizeof(civ_bands_705[0]);
		log_print("using IC-905 band table (HF through K-band satellite transceiver)");
		g_civ_control.radio_model = 905;
		g_civ_control.has_sub_rx = false;  // TODO: verify if IC-905 has sub RX
		g_civ_control.has_wfm    = false;
		g_civ_control.has_dv     = true;
	} else if (strstr(device_name, "IC-9700")) {
		civ_bands = civ_bands_vhfuhf;
		civ_bands_count = sizeof(civ_bands_vhfuhf) / sizeof(civ_bands_vhfuhf[0]);
		log_print("using IC-9700 band table (2m/70cm/23cm)");
		g_civ_control.radio_model = 9700;
		g_civ_control.has_sub_rx = false;
		g_civ_control.has_wfm    = false;
		g_civ_control.has_dv     = true;
	} else if (strstr(device_name, "IC-7610") || strstr(device_name, "IC-7851") ||
	           strstr(device_name, "IC-7760")) {
		civ_bands = civ_bands_hf;
		civ_bands_count = sizeof(civ_bands_hf) / sizeof(civ_bands_hf[0]);
		log_print("using standard HF band table (160m-6m), sub receiver enabled");
		// Extract model number from device name
		if (strstr(device_name, "IC-7610"))
			g_civ_control.radio_model = 7610;
		else if (strstr(device_name, "IC-7851"))
			g_civ_control.radio_model = 7851;
		else if (strstr(device_name, "IC-7760"))
			g_civ_control.radio_model = 7760;
		g_civ_control.has_sub_rx = true;
		g_civ_control.has_wfm    = false;
		g_civ_control.has_dv     = false;
	} else {
		// IC-7300, and any other HF rig without dual receiver
		civ_bands = civ_bands_hf;
		civ_bands_count = sizeof(civ_bands_hf) / sizeof(civ_bands_hf[0]);
		log_print("using standard HF band table (160m-6m)");
		// Try to detect IC-7300, otherwise default to 0 (unknown)
		if (strstr(device_name, "IC-7300"))
			g_civ_control.radio_model = 7300;
		else
			g_civ_control.radio_model = 0;  // Unknown model
		g_civ_control.has_sub_rx = false;
		g_civ_control.has_wfm    = false;
		g_civ_control.has_dv     = false;
	}
}

static civ_cmd_t cmd_set_ptt, cmd_set_tune, cmd_tune_cycle, cmd_set_pwr, cmd_set_rf_gain;
static civ_cmd_t cmd_set_sql, cmd_set_main_freq, cmd_set_sub_freq;
static civ_cmd_t cmd_set_sub_mode, cmd_set_sub_filter, cmd_exchange_main_sub;
static civ_cmd_t cmd_dualwatch;
static civ_cmd_t cmd_set_mode, cmd_set_data_mode, cmd_set_preamp, cmd_set_agc;
static civ_cmd_t cmd_set_nb_enabled, cmd_set_nr_enabled, cmd_set_ts, cmd_set_vfo, cmd_set_split, cmd_query_split;
static civ_cmd_t cmd_set_notch;
static civ_cmd_t cmd_set_power;
static civ_cmd_t cmd_cw_speed, cmd_cw_message, cmd_cw_stop;
static civ_cmd_t cmd_set_breakin;
// Each query type gets its own static so concurrent send_cmd calls don't
// overwrite each other's packet data before serial_stream_send reads it.
static civ_cmd_t cmd_query_freq, cmd_query_mode, cmd_query_ptt;
static civ_cmd_t cmd_query_data, cmd_query_ts, cmd_query_nr_en, cmd_query_nb_en;
static civ_cmd_t cmd_query_ts_set, cmd_query_tune;

static int send_cmd(civ_cmd_t* cmd);
static void init_cmd(civ_cmd_t* cmd, const char* name, const uint8_t* data, size_t len);

//
// Frequency / value formatting helpers
//

static uint8_t get_digit(uint32_t value, int position) {
	for (int i = 0; i < position; i++) value /= 10;
	return value % 10;
}

static void encode_freq_data(uint32_t freq, uint8_t output[5]) {
	for (int i = 0; i < 5; i++) {
		uint8_t d0 = get_digit(freq, i * 2);
		uint8_t d1 = get_digit(freq, i * 2 + 1);
		output[i] = (d1 << 4) | d0;
	}
}

static uint32_t decode_freq_data(const uint8_t* data, size_t len) {
	static const uint32_t pow10[] = {
		1, 10, 100, 1000, 10000, 100000,
		1000000, 10000000, 100000000, 1000000000
	};
	uint32_t freq = 0;
	int pos = 0;
	for (size_t i = 0; i < len; i++) {
		uint8_t s1 = data[i] & 0x0f;
		uint8_t s2 = data[i] >> 4;
		if (pos < (int)(sizeof(pow10)/sizeof(pow10[0])))
			freq += s1 * pow10[pos];
		pos++;
		if (pos < (int)(sizeof(pow10)/sizeof(pow10[0])))
			freq += s2 * pow10[pos];
		pos++;
	}
	return freq;
}

// Format a Hz value with dot-separated thousands, right-aligned in 'width' chars.
// e.g. format_hz(100000, buf, sizeof(buf), 9) → "  100.000"
static void format_hz(uint32_t hz, char* buf, size_t buf_size, int width) {
	char tmp[32];
	snprintf(tmp, sizeof(tmp), "%u", hz);
	size_t len = strlen(tmp);
	char dotted[32] = {0};
	size_t out = 0;
	int mod = len % 3;
	for (size_t i = 0; i < len; i++) {
		if (i > 0 && (int)(i - mod) % 3 == 0) dotted[out++] = '.';
		dotted[out++] = tmp[i];
	}
	dotted[out] = '\0';
	snprintf(buf, buf_size, "%*s", width, dotted);
}

static void format_freq(uint32_t freq, char* buf, size_t buf_size) {
	// Right-align in 14 characters (fits up to 10 GHz: "10.000.000.000")
	format_hz(freq, buf, buf_size, 14);
}

static int find_mode_idx(uint8_t code) {
	for (int i = 0; i < (int)CIV_OPERATING_MODES_COUNT; i++)
		if (civ_operating_modes[i].code == code) return i;
	return 0;
}

static int find_filter_idx(uint8_t code) {
	for (int i = 0; i < (int)CIV_FILTERS_COUNT; i++)
		if (civ_filters[i].code == code) return i;
	return 0;
}

static int find_band_idx(uint32_t freq) {
	for (int i = 0; i < civ_bands_count - 1; i++)
		if (freq >= civ_bands[i].freq_from && freq <= civ_bands[i].freq_to) return i;
	return 0;
}


//
// Format tuning step for display
//

static void format_ts(uint8_t ts_value, char* buf, size_t bufsize) {
	static const uint32_t ts_hz[] = {
		1, 10, 100, 500, 1000, 2500, 5000,
		9000, 10000, 12500, 20000, 25000, 50000, 100000
	};

	if (ts_value >= sizeof(ts_hz) / sizeof(ts_hz[0])) {
		snprintf(buf, bufsize, "    ???");
		return;
	}

	uint32_t hz = ts_hz[ts_value];

	if (hz >= 1000) {
		if (hz % 1000 == 0)
			snprintf(buf, bufsize, "%3u kHz", hz / 1000);
		else
			snprintf(buf, bufsize, "%4.1f kHz", hz / 1000.0);
	} else {
		snprintf(buf, bufsize, "%3u Hz ", hz);
	}
}

//
// Freq/mode/filter log — debounced to 200ms
//

static void do_print_freqmode(const civ_control_t* civ) {
	if (civ->freq == g_last_printed_freq &&
	    civ->operating_mode_idx == g_last_printed_mode_idx &&
	    civ->filter_idx == g_last_printed_filter_idx &&
	    civ->data_mode == g_last_printed_data_mode &&
	    civ->ts_value == g_last_printed_ts_value &&
	    civ->sub_active == g_last_printed_vfo_b &&
	    civ->sub_freq == g_last_printed_sub_freq)
		return;

	g_last_printed_freq       = civ->freq;
	g_last_printed_mode_idx   = civ->operating_mode_idx;
	g_last_printed_filter_idx = civ->filter_idx;
	g_last_printed_data_mode  = civ->data_mode;
	g_last_printed_ts_value   = civ->ts_value;
	g_last_printed_vfo_b      = civ->sub_active;
	g_last_printed_sub_freq   = civ->sub_freq;

	// Keep the Kiwi RX backend (if active) tuned to the same freq/mode
	// as the rig. No-op when the Kiwi backend isn't running.
	audio_kiwi_set_freq_mode(civ->freq, civ->operating_mode_idx);

	if (!g_settled_announced) {
		g_settled_announced = true;
		log_feedback("ready");
	}

	char freq_str[16];
	format_freq(civ->freq, freq_str, sizeof(freq_str));

	char filter_str[12];
	if (civ->data_mode > 0)
		snprintf(filter_str, sizeof(filter_str), "DATA %d", civ->data_mode & 0x0f);
	else
		snprintf(filter_str, sizeof(filter_str), "FIL  %d",
			civ_filters[civ->filter_idx].code);

	char ts_str[16];
	format_ts(civ->ts_value, ts_str, sizeof(ts_str));

	const char* vfo_str = civ->sub_active ? "SUB " : "MAIN";

	// Show sub freq if dual receiver radio and sub freq is known
	if (civ->has_sub_rx && civ->sub_freq > 0) {
		char sub_freq_str[16];
		format_freq(civ->sub_freq, sub_freq_str, sizeof(sub_freq_str));
		log_feedback("MAIN: %s Hz  SUB: %s Hz  step: %s  vfo: %s  mode: %-6s  filter: %s",
			freq_str,
			sub_freq_str,
			ts_str,
			vfo_str,
			civ_operating_modes[civ->operating_mode_idx].name,
			filter_str);
	} else {
		log_feedback("freq: %s Hz  step: %s  vfo: %s  mode: %-6s  filter: %s",
			freq_str,
			ts_str,
			vfo_str,
			civ_operating_modes[civ->operating_mode_idx].name,
			filter_str);
	}

	// Show audio monitor status only once at startup (if started with --silent)
	if (!g_audio_status_printed && args_silent) {
		log_print("audio monitor off");
		g_audio_status_printed = true;
	}
}

void civ_control_print_freqmode(void) {
	// Force print regardless of last-printed cache — reset cache first
	g_last_printed_freq = 0;
	do_print_freqmode(&g_civ_control);
}

static bool waiting_for_full_state(const civ_control_t* civ) {
	return civ->waiting_freq || civ->waiting_mode || civ->waiting_data;
}

//
// Returns true when the radio has sent its initial state and commands are safe
//

bool civ_control_is_settled(void) {
	const civ_control_t* civ = &g_civ_control;
	return civ->freq > 0 && !waiting_for_full_state(civ) && !civ->standby_wait;
}

static void log_freqmode(const civ_control_t* civ) {
	if (waiting_for_full_state(civ)) return;
	if (civ->freq == 0) return;
	g_pending_freq       = civ->freq;
	g_pending_mode_idx   = civ->operating_mode_idx;
	g_pending_filter_idx = civ->filter_idx;
	clock_gettime(CLOCK_MONOTONIC, &g_pending_at);
	g_freqmode_pending = true;
}

static void flush_freqmode_log(civ_control_t* civ) {
	if (!g_freqmode_pending) return;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	long ms = (now.tv_sec - g_pending_at.tv_sec) * 1000 +
	          (now.tv_nsec - g_pending_at.tv_nsec) / 1000000;
	if (ms < 200) return;
	g_freqmode_pending = false;
	do_print_freqmode(civ);
}

//
// Internal command helpers
//

static void init_cmd(civ_cmd_t* cmd, const char* name, const uint8_t* data, size_t len) {
	memset(cmd, 0, sizeof(civ_cmd_t));
	strncpy(cmd->name, name, sizeof(cmd->name) - 1);
	if (len > sizeof(cmd->cmd)) len = sizeof(cmd->cmd);
	memcpy(cmd->cmd, data, len);
	cmd->cmd_len = len;
}

static int send_cmd(civ_cmd_t* cmd) {
	civ_control_t* civ = &g_civ_control;
	log_debug("send_cmd: %s stream=%p", cmd->name, (void*)civ->stream);
	if (!civ->stream) return -1;
	if (!civ->stream->common.pkt0) {
		log_debug("send_cmd: %s dropped — serial stream not ready", cmd->name);
		return -1;
	}
	
	// Rate limit: don't send commands faster than 100ms apart to avoid overwhelming radio
	static struct timespec last_cmd_time = {0};
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	
	if (last_cmd_time.tv_sec > 0) {
		long ms_since_last = (now.tv_sec - last_cmd_time.tv_sec) * 1000 +
		                     (now.tv_nsec - last_cmd_time.tv_nsec) / 1000000;
		if (ms_since_last < 100) {
			log_debug("send_cmd: %s rate limited (only %ld ms since last command)", 
			          cmd->name, ms_since_last);
			return -1;
		}
	}
	
	last_cmd_time = now;

	// Push onto reply queue so the echo+FA/FB handler can identify this command.
	if (g_reply_queue_len < REPLY_QUEUE_SIZE) {
		reply_entry_t* e = &g_reply_queue[g_reply_queue_head];
		memset(e, 0, sizeof(*e));
		memcpy(e->name, cmd->name, sizeof(e->name));
		e->cmd_byte  = cmd->cmd_len >= 5 ? cmd->cmd[4] : 0;
		e->has_sub   = cmd->cmd_len >= 6;
		e->sub_byte  = e->has_sub ? cmd->cmd[5] : 0;
		e->echo_seen = false;
		e->freq      = 0;
		g_reply_queue_head = (g_reply_queue_head + 1) % REPLY_QUEUE_SIZE;
		g_reply_queue_len++;
	} else {
		log_debug("send_cmd: reply queue full, dropping oldest entry");
		g_reply_queue_tail = (g_reply_queue_tail + 1) % REPLY_QUEUE_SIZE;
		// head was not advanced — overwrite the slot head points to
		reply_entry_t* e = &g_reply_queue[g_reply_queue_head];
		memset(e, 0, sizeof(*e));
		memcpy(e->name, cmd->name, sizeof(e->name));
		e->cmd_byte  = cmd->cmd_len >= 5 ? cmd->cmd[4] : 0;
		e->has_sub   = cmd->cmd_len >= 6;
		e->sub_byte  = e->has_sub ? cmd->cmd[5] : 0;
		e->echo_seen = false;
		e->freq      = 0;
		g_reply_queue_head = (g_reply_queue_head + 1) % REPLY_QUEUE_SIZE;
	}

	return serial_stream_send(civ->stream, cmd->cmd, cmd->cmd_len);
}

static uint8_t civ_addr(void) {
	civ_control_t* civ = &g_civ_control;
	return civ->radio_address ? civ->radio_address : args_civ_address;
}

//
// State query helpers
//

static void civ_control_query_state(void) {
	g_civ_control.waiting_freq = true;
	g_civ_control.waiting_mode = true;
	g_civ_control.waiting_data = true;
	g_settled_announced = false;
	log_feedback("settling — commands disabled until radio state received");
	uint8_t addr = civ_addr();

	// Initial delay to avoid rate limiting from address discovery
	usleep(110000);

	uint8_t q_freq[] = {0xFE, 0xFE, addr, 0xE0, 0x03, 0xFD};
	init_cmd(&cmd_query_freq, "queryFreq", q_freq, sizeof(q_freq));
	send_cmd(&cmd_query_freq);

	usleep(110000);  // 110ms delay to avoid rate limiting

	uint8_t q_mode[] = {0xFE, 0xFE, addr, 0xE0, 0x04, 0xFD};
	init_cmd(&cmd_query_mode, "queryMode", q_mode, sizeof(q_mode));
	send_cmd(&cmd_query_mode);

	usleep(110000);  // 110ms delay to avoid rate limiting

	uint8_t q_ptt[] = {0xFE, 0xFE, addr, 0xE0, 0x1C, 0x00, 0xFD};
	init_cmd(&cmd_query_ptt, "queryPTT", q_ptt, sizeof(q_ptt));
	send_cmd(&cmd_query_ptt);

	usleep(110000);  // 110ms delay to avoid rate limiting

	uint8_t q_data[] = {0xFE, 0xFE, addr, 0xE0, 0x1A, 0x06, 0xFD};
	init_cmd(&cmd_query_data, "queryDataMode", q_data, sizeof(q_data));
	send_cmd(&cmd_query_data);

	usleep(110000);  // 110ms delay to avoid rate limiting

	// Query DATA OFF MOD input source (IC-7851: 0x1A 0x05 0x00 0x63)
	uint8_t q_mod[] = {0xFE, 0xFE, addr, 0xE0, 0x1A, 0x05, 0x00, 0x63, 0xFD};
	static civ_cmd_t cmd_query_mod;
	init_cmd(&cmd_query_mod, "queryModSource", q_mod, sizeof(q_mod));
	send_cmd(&cmd_query_mod);

	uint8_t q_ts[] = {0xFE, 0xFE, addr, 0xE0, 0x10, 0xFD};
	init_cmd(&cmd_query_ts, "queryTS", q_ts, sizeof(q_ts));
	send_cmd(&cmd_query_ts);

	uint8_t q_nr_en[] = {0xFE, 0xFE, addr, 0xE0, 0x16, 0x40, 0xFD};
	init_cmd(&cmd_query_nr_en, "queryNREnabled", q_nr_en, sizeof(q_nr_en));
	send_cmd(&cmd_query_nr_en);

	uint8_t q_nb_en[] = {0xFE, 0xFE, addr, 0xE0, 0x16, 0x22, 0xFD};
	init_cmd(&cmd_query_nb_en, "queryNBEnabled", q_nb_en, sizeof(q_nb_en));
	send_cmd(&cmd_query_nb_en);

	uint8_t q_split[] = {0xFE, 0xFE, addr, 0xE0, 0x0F, 0xFD};
	init_cmd(&cmd_query_split, "querySplit", q_split, sizeof(q_split));
	send_cmd(&cmd_query_split);

	// Sub receiver queries (IC-7610, IC-7851, IC-7760 only)
	if (g_civ_control.has_sub_rx) {
		g_civ_control.waiting_sub_freq = true;
		g_civ_control.waiting_sub_mode = true;

		usleep(110000);

		// Query dualwatch state (0x07 0xC2) and focus (0x07 0xD2)
		uint8_t q_dw[] = {0xFE, 0xFE, addr, 0xE0, 0x07, 0xC2, 0xFD};
		static civ_cmd_t cmd_query_dualwatch;
		init_cmd(&cmd_query_dualwatch, "queryDualwatch", q_dw, sizeof(q_dw));
		send_cmd(&cmd_query_dualwatch);

		usleep(110000);

		uint8_t q_focus[] = {0xFE, 0xFE, addr, 0xE0, 0x07, 0xD2, 0xFD};
		static civ_cmd_t cmd_query_focus;
		init_cmd(&cmd_query_focus, "queryFocus", q_focus, sizeof(q_focus));
		send_cmd(&cmd_query_focus);

		usleep(110000);

		uint8_t q_sub_freq[] = {0xFE, 0xFE, addr, 0xE0, 0x25, 0x01, 0xFD};
		init_cmd(&cmd_set_sub_freq, "querySubFreq", q_sub_freq, sizeof(q_sub_freq));
		send_cmd(&cmd_set_sub_freq);

		usleep(110000);

		uint8_t q_sub_mode[] = {0xFE, 0xFE, addr, 0xE0, 0x26, 0x01, 0xFD};
		init_cmd(&cmd_set_sub_mode, "querySubMode", q_sub_mode, sizeof(q_sub_mode));
		send_cmd(&cmd_set_sub_mode);
	}
}

static void query_on_mode_change(void) {
	uint8_t addr = civ_addr();
	uint8_t q_data[] = {0xFE, 0xFE, addr, 0xE0, 0x1A, 0x06, 0xFD};
	init_cmd(&cmd_query_data, "queryDataMode", q_data, sizeof(q_data));
	send_cmd(&cmd_query_data);
}

//
// Power on/off (CI-V 0x18)
//

int civ_control_power_on(void) {
	civ_control_t* civ = &g_civ_control;
	const char* name = g_control_stream.device_name[0] ? g_control_stream.device_name : "rig";
	if (civ->standby_wait) {
		log_print("CI-V: probing for rig address before power-on...");
		civ->power_cmd      = 1;
		civ->power_cmd_sent = false;
		uint8_t q[] = {0xFE, 0xFE, 0x00, 0xE0, 0x19, 0x00, 0xFD};
		serial_stream_send(&g_serial_stream, q, sizeof(q));
		return 0;
	}
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x18, 0x01, 0xFD};
	init_cmd(&cmd_set_power, "powerOn", packet, sizeof(packet));
	int result = send_cmd(&cmd_set_power);
	if (result == 0) {
		log_print("CI-V: sending power-on to %s (0x%02x)", name, civ_addr());
		civ->power_on_pending = true;
		civ->power_off_sent   = false;
		civ->powered_off      = false;
		civ->freq = 0;
	} else {
		log_error("CI-V: failed to send power-on to %s (0x%02x)", name, civ_addr());
	}
	return result;
}

int civ_control_power_off(void) {
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x18, 0x00, 0xFD};
	init_cmd(&cmd_set_power, "powerOff", packet, sizeof(packet));
	const char* name = g_control_stream.device_name[0] ? g_control_stream.device_name : "rig";
	int result = send_cmd(&cmd_set_power);
	if (result == 0) {
		log_print("CI-V: sending power-off/standby to %s (0x%02x)", name, civ_addr());
		g_civ_control.power_off_sent = true;
		g_civ_control.powered_off    = true;
	} else {
		log_error("CI-V: failed to send power-off to %s (0x%02x)", name, civ_addr());
	}
	return result;
}

//
// Recovery - try to reconnect using last known address
//

int civ_control_try_recovery(void) {
	civ_control_t* civ = &g_civ_control;
	const char* name = g_control_stream.device_name[0] ? g_control_stream.device_name : "rig";

	// If we have a last known address, try using it directly
	if (civ->last_known_address != 0) {
		log_print("CI-V: attempting recovery using last known address 0x%02x", 
		          civ->last_known_address);
		
		// Restore the address and try a frequency query
		civ->radio_address = civ->last_known_address;
		civ->standby_wait = false;
		civ->recovery_pending = true;
		civ->recovery_started_at = time(NULL);
		civ->recovery_attempts++;
		
		// Query frequency to check if radio responds
		civ->waiting_freq = true;
		uint8_t packet[] = {0xFE, 0xFE, civ->radio_address, 0xE0, 0x03, 0xFD};
		serial_stream_send(&g_serial_stream, packet, sizeof(packet));
		
		log_print("CI-V: sent frequency query to %s (0x%02x) — waiting for response",
		          name, civ->radio_address);
		return 0;
	}
	
	// No last known address - fall back to probe
	log_print("CI-V: no last known address, sending broadcast probe");
	civ->power_cmd = 0;  // Not a power command, just recovery
	civ->recovery_pending = true;
	civ->recovery_started_at = time(NULL);
	civ->recovery_attempts++;
	
	uint8_t q[] = {0xFE, 0xFE, 0x00, 0xE0, 0x19, 0x00, 0xFD};
	serial_stream_send(&g_serial_stream, q, sizeof(q));
	return 0;
}

//
// MOD source (TX audio input)
//
// CI-V command: 0x1A 0x05 <sub1> <sub2> [value]
// IC-7851 sub-address: 0x00 0x63 (DATA OFF MOD input)
// IC-7851 values:
//   00=MIC, 01=ACC-A, 02=ACC-B, 03=MIC/ACC-A, 04=MIC/ACC-B,
//   05=ACC-A/ACC-B, 06=MIC/ACC-A/ACC-B, 07=S/P DIF, 08=USB, 09=LAN, 10=MIC/USB
//

static const char* mod_source_name(int source) {
	switch (source) {
		case 0:  return "MIC";
		case 1:  return "ACC-A";
		case 2:  return "ACC-B";
		case 3:  return "MIC/ACC-A";
		case 4:  return "MIC/ACC-B";
		case 5:  return "ACC-A/ACC-B";
		case 6:  return "MIC/ACC-A/ACC-B";
		case 7:  return "S/P DIF";
		case 8:  return "USB";
		case 9:  return "LAN";
		case 10: return "MIC/USB";
		default: return "unknown";
	}
}

int civ_control_query_mod_source(void) {
	// Query DATA OFF MOD input: 0x1A 0x05 0x00 0x63 (IC-7851)
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1A, 0x05, 0x00, 0x63, 0xFD};
	static civ_cmd_t cmd_query_mod;
	init_cmd(&cmd_query_mod, "queryModSource", packet, sizeof(packet));
	return send_cmd(&cmd_query_mod);
}

int civ_control_set_mod_source(int source) {
	if (source < 0 || source > 10) return -1;
	
	civ_control_t* civ = &g_civ_control;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1A, 0x05, 0x00, 0x63, (uint8_t)source, 0xFD};
	static civ_cmd_t cmd_set_mod;
	init_cmd(&cmd_set_mod, "setModSource", packet, sizeof(packet));
	int result = send_cmd(&cmd_set_mod);
	if (result == 0) {
		log_print("MOD source: %s -> %s", mod_source_name(civ->mod_source), mod_source_name(source));
		civ->mod_source = source;
	}
	return result;
}

int civ_control_set_mod_source_lan(void) {
	civ_control_t* civ = &g_civ_control;
	
	// Save current setting if we haven't already
	if (!civ->mod_source_changed && civ->mod_source_known) {
		civ->mod_source_saved = civ->mod_source;
	}
	
	int result = civ_control_set_mod_source(9);  // 9 = LAN (IC-7851)
	if (result == 0) {
		civ->mod_source_changed = true;
	}
	return result;
}

int civ_control_restore_mod_source(void) {
	civ_control_t* civ = &g_civ_control;
	
	if (!civ->mod_source_changed) {
		return 0;  // Nothing to restore
	}

	if (civ->mod_source_user_set) {
		log_print("MOD source set by user (%s) — not restoring",
		          mod_source_name(civ->mod_source));
		return 0;
	}
	
	civ->mod_source_restoring = true;  // Prevent auto-LAN switch during restore
	log_print("restoring MOD source to %s", mod_source_name(civ->mod_source_saved));
	int result = civ_control_set_mod_source(civ->mod_source_saved);
	if (result == 0) {
		civ->mod_source_changed = false;
	}
	return result;
}

//
// MOD source name table for prefix matching
//
// Order matters: first prefix match wins, same as mode table.
// "MIC" precedes "MIC+ACC" so that "M" hints "MIC" (the common case).
// Typing '+' after accepting the MIC hint extends to "MIC+" which
// uniquely matches "MIC+ACC".
//
// The table uses display names for matching. The '+' and '/' characters
// are accepted as valid input characters in the hotkey handler.
// IC-7851 values: 0=MIC, 1=ACC-A, 2=ACC-B, 3=MIC/ACC-A, 4=MIC/ACC-B,
//   5=ACC-A/ACC-B, 6=MIC/ACC-A/ACC-B, 7=S/P DIF, 8=USB, 9=LAN, 10=MIC/USB
//

typedef struct {
	const char* name;
	int         value;
} mod_source_entry_t;

static const mod_source_entry_t mod_source_table[] = {
	{"MIC",              0},
	{"MIC/ACC-A",        3},
	{"MIC/ACC-B",        4},
	{"MIC/ACC-A/ACC-B",  6},
	{"MIC/USB",         10},
	{"ACC-A",            1},
	{"ACC-A/ACC-B",      5},
	{"ACC-B",            2},
	{"S/P DIF",          7},
	{"USB",              8},
	{"LAN",              9},
};

#define MOD_SOURCE_TABLE_COUNT (sizeof(mod_source_table) / sizeof(mod_source_table[0]))

//
// Count mod source names matching a prefix (case-insensitive).
// Returns match count; fills *full_name_out with first match name.
//

int civ_control_match_mod_source_prefix(const char *prefix, const char **full_name_out) {
	int count = 0;
	if (full_name_out) *full_name_out = NULL;
	size_t plen = strlen(prefix);
	for (int i = 0; i < (int)MOD_SOURCE_TABLE_COUNT; i++) {
		if (strncasecmp(mod_source_table[i].name, prefix, plen) == 0) {
			if (count == 0 && full_name_out)
				*full_name_out = mod_source_table[i].name;
			count++;
		}
	}
	return count;
}

//
// Set MOD source by name prefix (user-initiated, sticky).
// Marks mod_source_user_set so the value persists through shutdown.
//

int civ_control_set_mod_source_by_name(const char *prefix) {
	int match_idx = -1;
	size_t plen = strlen(prefix);
	for (int i = 0; i < (int)MOD_SOURCE_TABLE_COUNT; i++) {
		if (strncasecmp(mod_source_table[i].name, prefix, plen) == 0) {
			match_idx = i;
			break;
		}
	}
	if (match_idx < 0)
		return -1;

	civ_control_t* civ = &g_civ_control;
	int result = civ_control_set_mod_source(mod_source_table[match_idx].value);
	if (result == 0) {
		civ->mod_source_user_set = true;
		civ->mod_source_changed  = true;
	}
	return result;
}

//
// PTT / tune
//

int civ_control_set_ptt(bool enable) {
	civ_control_t* civ = &g_civ_control;
	uint8_t b = enable ? 1 : 0;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1C, 0x00, b, 0xFD};
	init_cmd(&cmd_set_ptt, "setPTT", packet, sizeof(packet));
	if (enable) civ->ptt_timeout_at = time(NULL) + PTT_TIMEOUT_SEC;
	return send_cmd(&cmd_set_ptt);
}

int civ_control_toggle_tune(void) {
	civ_control_t* civ = &g_civ_control;
	if (civ->ptt) return 0;
	if (!civ->tune) {
		// Start tuning
		uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1C, 0x01, 0x01, 0xFD};
		init_cmd(&cmd_set_tune, "setTune", packet, sizeof(packet));
		civ->tune = true;
		civ->tune_timeout_at = time(NULL) + TUNE_TIMEOUT_SEC;
		log_feedback("tune: on");
	} else {
		// Stop tuning
		uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1C, 0x01, 0x00, 0xFD};
		init_cmd(&cmd_set_tune, "setTune", packet, sizeof(packet));
		civ->tune            = false;
		civ->tune_cycling    = false;
		civ->tune_timeout_at = 0;
		log_feedback("tune: off");
	}
	return send_cmd(&cmd_set_tune);
}
int civ_control_start_tune_cycle(void) {
	civ_control_t* civ = &g_civ_control;
	if (civ->ptt) return 0;
	// Step 1: enable the tuner
	uint8_t pkt_on[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1C, 0x01, 0x01, 0xFD};
	init_cmd(&cmd_set_tune, "setTuneOn", pkt_on, sizeof(pkt_on));
	int rc = send_cmd(&cmd_set_tune);
	if (rc != 0) return rc;
	civ->tune = true;
	civ->tune_timeout_at = time(NULL) + TUNE_TIMEOUT_SEC;
	// Step 2: schedule the tune-cycle packet (0x02) for 150 ms later so it
	// doesn't get dropped by the 100 ms rate limiter in send_cmd.
	clock_gettime(CLOCK_MONOTONIC, &civ->tune_cycle_after);
	civ->tune_cycle_after.tv_nsec += 150000000L;   // +150 ms
	if (civ->tune_cycle_after.tv_nsec >= 1000000000L) {
		civ->tune_cycle_after.tv_sec  += 1;
		civ->tune_cycle_after.tv_nsec -= 1000000000L;
	}
	civ->tune_cycle_pending = true;
	log_feedback("tune: cycle starting");
	return 0;
}



int civ_control_set_pwr(int percent) {
	if (percent < 0)   percent = 0;
	if (percent > 100) percent = 100;
	uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x0A,
	                    (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
	init_cmd(&cmd_set_pwr, "setPwr", packet, sizeof(packet));
	log_print("TX power: %d%%", percent);
	return send_cmd(&cmd_set_pwr);
}

int civ_control_inc_pwr(void) {
	if (g_civ_control.pwr_percent >= 100) return 0;
	g_civ_control.pwr_percent++;
	return civ_control_set_pwr(g_civ_control.pwr_percent);
}

int civ_control_dec_pwr(void) {
	if (g_civ_control.pwr_percent <= 0) return 0;
	g_civ_control.pwr_percent--;
	return civ_control_set_pwr(g_civ_control.pwr_percent);
}

//
// RF gain
//

int civ_control_set_rf_gain(int percent) {
	if (percent < 0)   percent = 0;
	if (percent > 100) percent = 100;
	uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x02,
	                    (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
	init_cmd(&cmd_set_rf_gain, "setRFGain", packet, sizeof(packet));
	log_print("RF gain: %d%%", percent);
	return send_cmd(&cmd_set_rf_gain);
}

int civ_control_inc_rf_gain(void) {
	if (g_civ_control.rf_gain_percent >= 100) return 0;
	g_civ_control.rf_gain_percent++;
	return civ_control_set_rf_gain(g_civ_control.rf_gain_percent);
}

int civ_control_dec_rf_gain(void) {
	if (g_civ_control.rf_gain_percent <= 0) return 0;
	g_civ_control.rf_gain_percent--;
	return civ_control_set_rf_gain(g_civ_control.rf_gain_percent);
}

//
// Squelch
//

static int civ_control_set_sql(int percent) {
	if (percent < 0)   percent = 0;
	if (percent > 100) percent = 100;
	uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x03,
	                    (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
	init_cmd(&cmd_set_sql, "setSQL", packet, sizeof(packet));
	log_print("squelch: %d%%", percent);
	return send_cmd(&cmd_set_sql);
}

int civ_control_inc_sql(void) {
	if (g_civ_control.sql_percent >= 100) return 0;
	g_civ_control.sql_percent++;
	return civ_control_set_sql(g_civ_control.sql_percent);
}

int civ_control_dec_sql(void) {
	if (g_civ_control.sql_percent <= 0) return 0;
	g_civ_control.sql_percent--;
	return civ_control_set_sql(g_civ_control.sql_percent);
}

//
// Noise reduction
//

int civ_control_toggle_nr(void) {
	return civ_control_set_nr(!g_civ_control.nr_enabled);
}

int civ_control_toggle_nb(void) {
	return civ_control_set_nb(!g_civ_control.nb_enabled);
}

int civ_control_set_nr(bool enable) {
	uint8_t b = enable ? 1 : 0;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x40, b, 0xFD};
	init_cmd(&cmd_set_nr_enabled, "setNREnabled", packet, sizeof(packet));
	log_feedback("NR: %s", b ? "on" : "off");
	return send_cmd(&cmd_set_nr_enabled);
}

int civ_control_set_nb(bool enable) {
	uint8_t b = enable ? 1 : 0;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x22, b, 0xFD};
	init_cmd(&cmd_set_nb_enabled, "setNBEnabled", packet, sizeof(packet));
	log_feedback("NB: %s", b ? "on" : "off");
	return send_cmd(&cmd_set_nb_enabled);
}

//
// Notch filter
//

typedef struct {
	const char *name;   // Display name
	int         value;  // CI-V value (0=off, 1=man, 2=auto)
} notch_option_t;

static const notch_option_t notch_options[] = {
	{"auto", 2},
	{"man",  1},
	{"off",  0},
};
#define NOTCH_OPTIONS_COUNT (sizeof(notch_options) / sizeof(notch_options[0]))

static const char *notch_mode_name(int mode) {
	switch (mode) {
	case 2:  return "auto";
	case 1:  return "man";
	default: return "off";
	}
}

int civ_control_match_notch_prefix(const char *prefix, const char **full_name_out) {
	int count = 0;
	if (full_name_out) *full_name_out = NULL;
	size_t plen = strlen(prefix);
	for (int i = 0; i < (int)NOTCH_OPTIONS_COUNT; i++) {
		if (strncasecmp(notch_options[i].name, prefix, plen) == 0) {
			if (count == 0 && full_name_out)
				*full_name_out = notch_options[i].name;
			count++;
		}
	}
	return count;
}

int civ_control_set_notch(int mode) {
	if (mode < 0 || mode > 2) return -1;
	uint8_t b = (uint8_t)mode;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x41, b, 0xFD};
	init_cmd(&cmd_set_notch, "setNotch", packet, sizeof(packet));
	log_feedback("NF: %s", notch_mode_name(mode));
	return send_cmd(&cmd_set_notch);
}

int civ_control_set_notch_by_name(const char *prefix) {
	size_t plen = strlen(prefix);
	for (int i = 0; i < (int)NOTCH_OPTIONS_COUNT; i++) {
		if (strncasecmp(notch_options[i].name, prefix, plen) == 0)
			return civ_control_set_notch(notch_options[i].value);
	}
	return -1;
}

//
// Frequency
//

int civ_control_set_main_vfo_freq(uint32_t freq) {
	// Validate frequency is within a valid band range
	uint8_t bcd[5];
	encode_freq_data(freq, bcd);
	log_debug("set_main_vfo_freq: setting freq to %u Hz, BCD: %02x %02x %02x %02x %02x",
		freq, bcd[0], bcd[1], bcd[2], bcd[3], bcd[4]);
	// Use 0x05 (set operating frequency) — supported by all ICOM rigs including
	// IC-7851. The extended 0x25 command is IC-9700 specific and silently ignored
	// by older rigs.
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x05,
	                    bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
	init_cmd(&cmd_set_main_freq, "setMainFreq", packet, sizeof(packet));
	// Optimistic update so inc_freq/dec_freq guards don't block on the next keypress
	g_civ_control.freq     = freq;
	g_civ_control.band_idx = find_band_idx(freq);
	int result = send_cmd(&cmd_set_main_freq);
	// Save the attempted freq in the queue entry just pushed, for the FA error message.
	if (result == 0 && g_reply_queue_len > 0) {
		int last = (g_reply_queue_head - 1 + REPLY_QUEUE_SIZE) % REPLY_QUEUE_SIZE;
		g_reply_queue[last].freq = freq;
	}
	// Apply tracking: move sub by same delta if tracking is on
	// Do this regardless of send_cmd result since we've already done the optimistic update
	if (g_civ_control.has_sub_rx && g_civ_control.tracking &&
	    g_civ_control.sub_freq > 0) {
		int32_t new_sub = (int32_t)freq + g_civ_control.tracking_offset;
		if (new_sub > 0) {
			usleep(110000);  // Wait for rate limit window
			civ_control_set_sub_vfo_freq((uint32_t)new_sub);
		}
	}
	// Always confirm with a 0x03 query: the rig silently ignores 0x05 for
	// out-of-range frequencies without sending a NAK, so the only way to
	// discover a rejection is to read back what the rig actually tuned to.
	// The 0x03 response handler calls do_print_freqmode, which also covers
	// the normal (accepted) case — so we skip the optimistic print here.
	if (result == 0 && g_control_stream.common.connected) {
		// Schedule a deferred 0x03 confirm query (150ms) to verify the rig
		// accepted the frequency. The rig silently ignores out-of-range 0x05
		// without a NAK, so we must read back what it actually tuned to.
		// We defer because send_cmd has a 100ms rate limit and the 0x05 was
		// just sent — an immediate 0x03 would be dropped.
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		g_civ_control.freq_confirm_after.tv_sec  = now.tv_sec;
		g_civ_control.freq_confirm_after.tv_nsec = now.tv_nsec + 150000000L;
		if (g_civ_control.freq_confirm_after.tv_nsec >= 1000000000L) {
			g_civ_control.freq_confirm_after.tv_sec++;
			g_civ_control.freq_confirm_after.tv_nsec -= 1000000000L;
		}
		g_civ_control.freq_confirm_pending = true;
		// Force debouncer to print: clear last-printed freq so the 0x03
		// response always triggers a log line (accepted or rejected).
		g_last_printed_freq = 0;
	}
	return result;
}

int civ_control_set_sub_vfo_freq(uint32_t freq) {
	// Validate frequency is within a valid band range
	uint8_t bcd[5];
	encode_freq_data(freq, bcd);
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x25, 0x01,
	                    bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
	init_cmd(&cmd_set_sub_freq, "setSubFreq", packet, sizeof(packet));
	// Optimistic update — keeps local state consistent if tracking moves sub
	// multiple times before the rig's 0x25 0x01 echo arrives.
	g_civ_control.sub_freq = freq;
	int result = send_cmd(&cmd_set_sub_freq);
	// Save the attempted freq in the queue entry just pushed, for the FA error message.
	if (result == 0 && g_reply_queue_len > 0) {
		int last = (g_reply_queue_head - 1 + REPLY_QUEUE_SIZE) % REPLY_QUEUE_SIZE;
		g_reply_queue[last].freq = freq;
	}
	return result;
}

//
// Sub receiver mode / filter (IC-7610, IC-7851, IC-7760)
//

int civ_control_set_sub_mode(int mode_idx) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	if (mode_idx < 0 || mode_idx >= (int)CIV_OPERATING_MODES_COUNT) return -1;
	// 0x26 0x01 <mode> <filter> — keep current filter
	uint8_t filter_code = civ_filters[civ->sub_filter_idx].code;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x26, 0x01,
	                    civ_operating_modes[mode_idx].code, filter_code, 0xFD};
	init_cmd(&cmd_set_sub_mode, "setSubMode", packet, sizeof(packet));
	int result = send_cmd(&cmd_set_sub_mode);
	if (result == 0) {
		civ->sub_mode_idx = mode_idx;
		log_print("sub:                     mode: %-6s  filter: %s",
		          civ_operating_modes[mode_idx].name,
		          civ_filters[civ->sub_filter_idx].name);
		status_log_report_sub_mode(
			civ_operating_modes[mode_idx].name,
			civ->sub_data_mode != 0,
			civ_filters[civ->sub_filter_idx].name);
	}
	return result;
}

int civ_control_inc_sub_mode(void) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	if (!civ->dualwatch) return 0;
	int idx = (civ->sub_mode_idx + 1) % (int)CIV_OPERATING_MODES_COUNT;
	return civ_control_set_sub_mode(idx);
}

int civ_control_set_sub_filter(int filter_idx) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	if (!civ->dualwatch) return 0;
	if (filter_idx < 0 || filter_idx >= (int)CIV_FILTERS_COUNT) return -1;
	uint8_t mode_code = civ_operating_modes[civ->sub_mode_idx].code;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x26, 0x01,
	                    mode_code, civ_filters[filter_idx].code, 0xFD};
	init_cmd(&cmd_set_sub_filter, "setSubFilter", packet, sizeof(packet));
	int result = send_cmd(&cmd_set_sub_filter);
	if (result == 0) {
		civ->sub_filter_idx = filter_idx;
		status_log_report_sub_mode(
			civ_operating_modes[civ->sub_mode_idx].name,
			civ->sub_data_mode != 0,
			civ_filters[filter_idx].name);
	}
	return result;
}

int civ_control_inc_sub_filter(void) {
	civ_control_t* civ = &g_civ_control;
	int idx = (civ->sub_filter_idx + 1) % (int)CIV_FILTERS_COUNT;
	return civ_control_set_sub_filter(idx);
}

int civ_control_exchange_main_sub(void) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	// Toggle focus: D0 = main, D1 = sub
	bool new_sub_active = !civ->sub_active;
	uint8_t subcmd = new_sub_active ? 0xD1 : 0xD0;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x07, subcmd, 0xFD};
	init_cmd(&cmd_exchange_main_sub, "focusMainSub", packet, sizeof(packet));
	int result = send_cmd(&cmd_exchange_main_sub);
	if (result == 0) {
		civ->sub_active = new_sub_active;
		log_print("focus:                   %4s", new_sub_active ? "SUB" : "MAIN");
		// Re-query the newly focused receiver's freq and mode so the status bar
		// reflects current state (0x03/0x04 always return the focused VFO).
		usleep(150000);
		uint8_t addr = civ_addr();
		uint8_t q_freq[] = {0xFE, 0xFE, addr, 0xE0, 0x03, 0xFD};
		init_cmd(&cmd_query_freq, "queryFreqAfterFocus", q_freq, sizeof(q_freq));
		send_cmd(&cmd_query_freq);
		usleep(110000);
		uint8_t q_mode[] = {0xFE, 0xFE, addr, 0xE0, 0x04, 0xFD};
		init_cmd(&cmd_query_mode, "queryModeAfterFocus", q_mode, sizeof(q_mode));
		send_cmd(&cmd_query_mode);
	}
	return result;
}

int civ_control_toggle_dualwatch(void) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	civ->dualwatch = !civ->dualwatch;
	uint8_t subcmd = civ->dualwatch ? 0xC1 : 0xC0;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x07, subcmd, 0xFD};
	init_cmd(&cmd_dualwatch, "toggleDualwatch", packet, sizeof(packet));
	int result = send_cmd(&cmd_dualwatch);
	if (result == 0)
		log_print("dualwatch:               %3s", civ->dualwatch ? "ON" : "OFF");
	else
		civ->dualwatch = !civ->dualwatch;  // revert on failure
	return result;
}

//
// Main/Sub tracking (IC-7610, IC-7851, IC-7760)
// Sub follows main with a fixed frequency offset.
// Offset = sub_freq - main_freq, preserved across main freq changes.
//

static civ_cmd_t cmd_equalize_main_sub;

int civ_control_toggle_tracking(void) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	civ->tracking = !civ->tracking;
	if (civ->tracking && civ->freq > 0 && civ->sub_freq > 0)
		civ->tracking_offset = (int32_t)civ->sub_freq - (int32_t)civ->freq;
	log_print("tracking:                %3s  offset: %+d Hz", 
	          civ->tracking ? "ON" : "OFF", civ->tracking_offset);
	return 0;
}

int civ_control_set_sub_equal_to_main(void) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	if (civ->freq == 0) {
		log_error("main freq not yet known");
		return -1;
	}
	civ->tracking_offset = 0;
	int result = civ_control_set_sub_vfo_freq(civ->freq);
	if (result == 0)
		log_print("tracking:                M=S @ %u Hz", civ->freq);
	return result;
}

int civ_control_equalize_main_sub(void) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->has_sub_rx) {
		log_error("sub receiver not supported on this model");
		return -1;
	}
	// 0x07 0xB1 — radio copies main freq/mode to sub
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x07, 0xB1, 0xFD};
	init_cmd(&cmd_equalize_main_sub, "equalizeMainSub", packet, sizeof(packet));
	int result = send_cmd(&cmd_equalize_main_sub);
	if (result == 0) {
		civ->tracking_offset = 0;
		civ->sub_freq = civ->freq;
		log_print("tracking:                M=S (equalized)");
	}
	return result;
}

int civ_control_inc_freq(void) {
	if (g_civ_control.freq == 0) { log_error("freq not yet known, ignoring"); return -1; }
	uint32_t new_freq = g_civ_control.freq + g_civ_control.ts;
	int result = civ_control_set_main_vfo_freq(new_freq);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0) {
		do_print_freqmode(&g_civ_control);
		g_freqmode_pending = false;
	}
	return result;
}

int civ_control_dec_freq(void) {
	if (g_civ_control.freq == 0) { log_error("freq not yet known, ignoring"); return -1; }
	if (g_civ_control.freq <= g_civ_control.ts) return -1;
	uint32_t new_freq = g_civ_control.freq - g_civ_control.ts;
	int result = civ_control_set_main_vfo_freq(new_freq);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0) {
		do_print_freqmode(&g_civ_control);
		g_freqmode_pending = false;
	}
	return result;
}

int civ_control_inc_freq_mhz(void) {
	if (g_civ_control.freq == 0) { log_error("freq not yet known, ignoring"); return -1; }
	uint32_t new_freq = g_civ_control.freq + 1000000;
	int result = civ_control_set_main_vfo_freq(new_freq);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0) {
		do_print_freqmode(&g_civ_control);
		g_freqmode_pending = false;
	}
	return result;
}

int civ_control_dec_freq_mhz(void) {
	if (g_civ_control.freq == 0) { log_error("freq not yet known, ignoring"); return -1; }
	if (g_civ_control.freq <= 1000000) return -1;
	uint32_t new_freq = g_civ_control.freq - 1000000;
	int result = civ_control_set_main_vfo_freq(new_freq);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0) {
		do_print_freqmode(&g_civ_control);
		g_freqmode_pending = false;
	}
	return result;
}

//
// Tuning step
//

static int civ_control_set_ts(uint8_t ts_value) {
	uint8_t addr = civ_addr();
	uint8_t packet[] = {0xFE, 0xFE, addr, 0xE0, 0x10, ts_value, 0xFD};
	init_cmd(&cmd_set_ts, "setTS", packet, sizeof(packet));
	g_ts_value_requested = ts_value;
	int r = send_cmd(&cmd_set_ts);
	// Query back — rig may not broadcast TS changes via transceive
	uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x10, 0xFD};
	init_cmd(&cmd_query_ts_set, "queryTS", q, sizeof(q));
	send_cmd(&cmd_query_ts_set);
	return r;
}

int civ_control_inc_ts(void) {
	if (g_civ_control.ts_value >= 13) return 0;
	g_civ_control.ts_value++;
	return civ_control_set_ts(g_civ_control.ts_value);
}

int civ_control_dec_ts(void) {
	if (g_civ_control.ts_value == 0) return 0;
	g_civ_control.ts_value--;
	return civ_control_set_ts(g_civ_control.ts_value);
}

//
// Mode / filter
//

static int civ_control_set_operating_mode_and_filter(uint8_t mode_code, uint8_t filter_code) {
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x06, mode_code, filter_code, 0xFD};
	init_cmd(&cmd_set_mode, "setMode", packet, sizeof(packet));
	return send_cmd(&cmd_set_mode);
}

int civ_control_inc_operating_mode(void) {
	civ_control_t* civ = &g_civ_control;
	int idx = civ->operating_mode_idx + 1;
	if (idx >= (int)CIV_OPERATING_MODES_COUNT) idx = 0;
	civ->operating_mode_idx = idx;
	int result = civ_control_set_operating_mode_and_filter(
		civ_operating_modes[idx].code, civ_filters[civ->filter_idx].code);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0 && civ->freq > 0) {
		do_print_freqmode(civ);
		g_freqmode_pending = false;  // Prevent duplicate from radio echo
	}
	return result;
}

int civ_control_dec_operating_mode(void) {
	civ_control_t* civ = &g_civ_control;
	int idx = civ->operating_mode_idx - 1;
	if (idx < 0) idx = CIV_OPERATING_MODES_COUNT - 1;
	civ->operating_mode_idx = idx;
	int result = civ_control_set_operating_mode_and_filter(
		civ_operating_modes[idx].code, civ_filters[civ->filter_idx].code);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0 && civ->freq > 0) {
		do_print_freqmode(civ);
		g_freqmode_pending = false;  // Prevent duplicate from radio echo
	}
	return result;
}

//
// Return true if a mode index is available on the current radio model
//

static bool mode_is_available(int i) {
	if (strcmp(civ_operating_modes[i].name, "WFM") == 0) return g_civ_control.has_wfm;
	if (strcmp(civ_operating_modes[i].name, "DV")  == 0) return g_civ_control.has_dv;
	return true;
}

int civ_control_match_mode_prefix(const char *prefix, const char **full_name_out) {
	// Count prefix matches; fill *full_name_out with the first match's name.
	int count = 0;
	if (full_name_out) *full_name_out = NULL;
	size_t plen = strlen(prefix);
	for (int i = 0; i < (int)CIV_OPERATING_MODES_COUNT; i++) {
		if (!mode_is_available(i)) continue;
		if (strncasecmp(civ_operating_modes[i].name, prefix, plen) == 0) {
			if (count == 0 && full_name_out)
				*full_name_out = civ_operating_modes[i].name;
			count++;
		}
	}
	return count;
}

int civ_control_set_operating_mode_by_name(const char *prefix) {
	// Case-insensitive prefix match against mode name table.
	// Returns 0 on success, -1 if no match found.
	int match_idx = -1;
	size_t plen = strlen(prefix);
	for (int i = 0; i < (int)CIV_OPERATING_MODES_COUNT; i++) {
		if (!mode_is_available(i)) continue;
		if (strncasecmp(civ_operating_modes[i].name, prefix, plen) == 0) {
			match_idx = i;
			break;  // First match wins (table is ordered)
		}
	}
	if (match_idx < 0)
		return -1;
	civ_control_t* civ = &g_civ_control;
	civ->operating_mode_idx = match_idx;
	int result = civ_control_set_operating_mode_and_filter(
		civ_operating_modes[match_idx].code, civ_filters[civ->filter_idx].code);
	if (result == 0 && civ->freq > 0) {
		do_print_freqmode(civ);
		g_freqmode_pending = false;
	}
	return result;
}

int civ_control_inc_filter(void) {
	civ_control_t* civ = &g_civ_control;
	int idx = civ->filter_idx + 1;
	if (idx >= (int)CIV_FILTERS_COUNT) idx = 0;
	civ->filter_idx = idx;
	int result = civ_control_set_operating_mode_and_filter(
		civ_operating_modes[civ->operating_mode_idx].code, civ_filters[idx].code);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0 && civ->freq > 0) {
		do_print_freqmode(civ);
		g_freqmode_pending = false;  // Prevent duplicate from radio echo
	}
	return result;
}

int civ_control_dec_filter(void) {
	civ_control_t* civ = &g_civ_control;
	int idx = civ->filter_idx - 1;
	if (idx < 0) idx = CIV_FILTERS_COUNT - 1;
	civ->filter_idx = idx;
	int result = civ_control_set_operating_mode_and_filter(
		civ_operating_modes[civ->operating_mode_idx].code, civ_filters[idx].code);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0 && civ->freq > 0) {
		do_print_freqmode(civ);
		g_freqmode_pending = false;  // Prevent duplicate from radio echo
	}
	return result;
}

int civ_control_toggle_data_mode(void) {
	civ_control_t* civ = &g_civ_control;
	// Cycle through: 0 (off) → 1 (D1) → 2 (D2) → 3 (D3) → 0 (off)
	uint8_t b = (civ->data_mode + 1) % 4;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1A, 0x06, b, b, 0xFD};
	init_cmd(&cmd_set_data_mode, "setDataMode", packet, sizeof(packet));
	return send_cmd(&cmd_set_data_mode);
}

//
// Band
//

int civ_control_inc_band(void) {
	civ_control_t* civ = &g_civ_control;
	int idx = civ->band_idx + 1;
	// Skip sentinel entry at the end (civ_bands_count - 1)
	if (idx >= civ_bands_count - 1) idx = 0;
	uint32_t freq = civ_bands[idx].freq;
	if (freq == 0) freq = (civ_bands[idx].freq_from + civ_bands[idx].freq_to) / 2;
	int result = civ_control_set_main_vfo_freq(freq);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0) {
		do_print_freqmode(civ);
		g_freqmode_pending = false;
	}
	return result;
}

int civ_control_dec_band(void) {
	civ_control_t* civ = &g_civ_control;
	int idx = civ->band_idx - 1;
	// Wrap to last valid band (not the sentinel)
	if (idx < 0) idx = civ_bands_count - 2;
	uint32_t freq = civ_bands[idx].freq;
	if (freq == 0) freq = civ_bands[idx].freq_from;
	int result = civ_control_set_main_vfo_freq(freq);
	// Immediately log the change (don't wait for radio echo)
	if (result == 0) {
		do_print_freqmode(civ);
		g_freqmode_pending = false;
	}
	return result;
}

//
// Receiver
//

int civ_control_toggle_preamp(void) {
	civ_control_t* civ = &g_civ_control;
	uint8_t b = (civ->preamp + 1) % 3;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x02, b, 0xFD};
	init_cmd(&cmd_set_preamp, "setPreamp", packet, sizeof(packet));
	log_feedback("preamp: %d", b);
	return send_cmd(&cmd_set_preamp);
}

int civ_control_toggle_agc(void) {
	civ_control_t* civ = &g_civ_control;
	uint8_t b = civ->agc + 1;
	if (b > 3) b = 1;
	static const char* AGC_NAMES[] = { "?", "slow", "mid", "fast" };
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x12, b, 0xFD};
	init_cmd(&cmd_set_agc, "setAGC", packet, sizeof(packet));
	log_feedback("AGC: %s", AGC_NAMES[b < 4 ? b : 0]);
	return send_cmd(&cmd_set_agc);
}

//
// VFO / split
//

int civ_control_set_vfo(uint8_t vfo) {
	civ_control_t* civ = &g_civ_control;
	uint8_t subcmd;
	
	// For dual-receiver radios (IC-7610/7851/7760), use Main/Sub select (0xD0/0xD1)
	// For single-receiver radios, use VFO A/B select (0x00/0x01)
	if (civ->has_sub_rx) {
		subcmd = (vfo == 0) ? 0xD0 : 0xD1;  // 0xD0 = Main, 0xD1 = Sub
	} else {
		subcmd = (vfo == 0) ? 0x00 : 0x01;  // 0x00 = VFO A, 0x01 = VFO B
	}
	
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x07, subcmd, 0xFD};
	init_cmd(&cmd_set_vfo, "setVFO", packet, sizeof(packet));
	int result = send_cmd(&cmd_set_vfo);
	if (result == 0)
		log_feedback("VFO: %s", (vfo == 0) ? "MAIN" : "SUB");
	return result;
}

int civ_control_toggle_vfo(void) {
	return civ_control_set_vfo(g_civ_control.vfo_b_active ? 0 : 1);
}

int civ_control_set_split(int mode) {
	uint8_t b;
	switch (mode) {
		case SPLIT_MODE_ON:        b = 0x01; break;
		case SPLIT_MODE_DUP_MINUS: b = 0x11; break;
		case SPLIT_MODE_DUP_PLUS:  b = 0x12; break;
		default:                   b = 0x00; break;
	}
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x0F, b, 0xFD};
	init_cmd(&cmd_set_split, "setSplit", packet, sizeof(packet));
	return send_cmd(&cmd_set_split);
}

int civ_control_toggle_split(void) {
	civ_control_t* civ = &g_civ_control;
	int mode = (civ->split_mode == SPLIT_MODE_OFF) ? SPLIT_MODE_ON : SPLIT_MODE_OFF;
	civ->split_mode = mode;
	log_feedback("split: %s", (mode == SPLIT_MODE_ON) ? "on" : "off");
	return civ_control_set_split(mode);
}

//
// Decode incoming CI-V packets
//

bool civ_control_decode(const uint8_t* data, size_t len) {
	if (len < 6) return true;
	if (data[0] != 0xFE || data[1] != 0xFE) return true;
	if (data[len - 1] != 0xFD) return true;

	uint8_t src = data[3];
	civ_control_t* civ = &g_civ_control;

	if (civ->radio_address == 0 &&
	    src != 0x00 && src != 0xE0 &&
	    args_civ_address == 0x00) {
		civ->radio_address = src;
		civ->standby_wait  = false;
		civ->powered_off   = false;
		log_print("CI-V: auto-detected radio address 0x%02x", src);
		if (civ->power_cmd != 0) {
			civ->standby_wait = false;
			if (civ->power_cmd > 0)
				civ_control_power_on();
			else
				civ_control_power_off();
			civ->power_cmd_sent = true;
			int cmd_was = civ->power_cmd;
			civ->power_cmd = 0;
			if (cmd_was > 0)
				civ_control_query_state();
		} else {
			civ_control_query_state();
		}
	}

	uint8_t        cmd         = data[4];
	const uint8_t* payload     = data + 5;
	size_t         payload_len = len - 6;

	// Echo matching: the rig echoes every command back before sending FA/FB.
	// Match echoes to queued entries so FA/FB can be correctly attributed.
	// Echoes are addressed to us (data[2]==0xE0) and come from the rig.
	if (data[2] == 0xE0 && cmd != 0xfa && cmd != 0xfb) {
		for (int i = 0; i < g_reply_queue_len; i++) {
			int idx = (g_reply_queue_tail + i) % REPLY_QUEUE_SIZE;
			reply_entry_t* e = &g_reply_queue[idx];
			if (!e->echo_seen && e->cmd_byte == cmd) {
				if (!e->has_sub || (payload_len >= 1 && e->sub_byte == payload[0])) {
					e->echo_seen = true;
					log_debug("civ: echo matched cmd=0x%02x name=%s", cmd, e->name);
					break;
				}
			}
		}
	}

	pthread_mutex_lock(&civ->mutex);

	switch (cmd) {
		case 0x00:
		case 0x03:
			if (payload_len >= 5) {
				uint32_t new_freq = decode_freq_data(payload, 5);
				civ->band_idx = find_band_idx(new_freq);
				civ->last_vfo_freq_received_at = time(NULL);
				if (cmd == 0x03 || cmd == 0x00)
					civ->waiting_freq = false;
				
				// Recovery success: we got a frequency response
				if (civ->recovery_pending && new_freq > 0) {
					civ->recovery_pending = false;
					civ->standby_wait = false;
					civ->powered_off = false;
					log_print("CI-V: recovery successful — radio responding at 0x%02x",
					          civ->radio_address);
					// Query full state now that we're reconnected
					pthread_mutex_unlock(&civ->mutex);
					civ_control_query_state();
					pthread_mutex_lock(&civ->mutex);
				}
				
				if (new_freq > 0 && new_freq != civ->freq) {
					// Apply tracking before updating freq so we can compute delta
					if (civ->has_sub_rx && civ->tracking && civ->sub_freq > 0) {
						int32_t new_sub = (int32_t)new_freq + civ->tracking_offset;
						if (new_sub > 0) {
							pthread_mutex_unlock(&civ->mutex);
							civ_control_set_sub_vfo_freq((uint32_t)new_sub);
							pthread_mutex_lock(&civ->mutex);
						}
					}
					civ->freq = new_freq;
					log_freqmode(civ);
				} else {
					civ->freq = new_freq;
				}
			}
			break;

		case 0x01:
		case 0x04:
		case 0x06:
			log_debug("civ: mode/filter cmd=0x%02x payload_len=%zu bytes=%02x %02x",
				cmd, payload_len,
				payload_len > 0 ? payload[0] : 0,
				payload_len > 1 ? payload[1] : 0);
			if (payload_len >= 1) {
				int new_mode_idx   = find_mode_idx(payload[0]);
				int new_filter_idx = civ->filter_idx;
				if (payload_len >= 2 && payload[1] != 0x00)
					new_filter_idx = find_filter_idx(payload[1]);
				bool changed = (new_mode_idx != civ->operating_mode_idx ||
				                new_filter_idx != civ->filter_idx);
				civ->operating_mode_idx = new_mode_idx;
				civ->filter_idx         = new_filter_idx;
				if (cmd == 0x04 || cmd == 0x06) {
					civ->waiting_mode = false;
					// Always log after initial query response to flush settled state.
					if (!waiting_for_full_state(civ) && civ->freq > 0)
						log_freqmode(civ);
				} else if (cmd == 0x01) {
					// Unsolicited transceive update: only log if state changed.
					if (!waiting_for_full_state(civ))
						query_on_mode_change();
					if (changed && civ->freq > 0)
						log_freqmode(civ);
				}
			}
			break;

		case 0x07:
			if (payload_len >= 1) {
				switch (payload[0]) {
					case 0xD0:
						civ->sub_active = false;
						break;
					case 0xD1:
						civ->sub_active = true;
						break;
					case 0xD2:
						// Read response for focus query: payload[1] = 0x00 (main) or 0x01 (sub)
						if (payload_len >= 2)
							civ->sub_active = (payload[1] == 0x01);
						log_debug("civ: focus state = %s", civ->sub_active ? "SUB" : "MAIN");
						break;
					case 0xC0:
						civ->dualwatch = false;
						log_debug("civ: dualwatch OFF");
						break;
					case 0xC1:
						civ->dualwatch = true;
						log_debug("civ: dualwatch ON");
						break;
					case 0xC2:
						// Read response for dualwatch query: payload[1] = 0x00 (off) or 0x01 (on)
						if (payload_len >= 2)
							civ->dualwatch = (payload[1] == 0x01);
						log_debug("civ: dualwatch state = %s", civ->dualwatch ? "ON" : "OFF");
						break;
					default:
						break;
				}
			}
			break;

		case 0x0F:
			if (payload_len >= 1) {
				switch (payload[0]) {
					case 0x00: civ->split_mode = SPLIT_MODE_OFF;       break;
					case 0x01: civ->split_mode = SPLIT_MODE_ON;        break;
					case 0x11: civ->split_mode = SPLIT_MODE_DUP_MINUS; break;
					case 0x12: civ->split_mode = SPLIT_MODE_DUP_PLUS;  break;
				}
			}
			break;

		case 0x10:
			if (payload_len >= 1) {
				static const uint32_t ts_hz[] = {
					1, 10, 100, 500, 1000, 2500, 5000,
					9000, 10000, 12500, 20000, 25000, 50000, 100000
				};
				uint8_t new_ts_value = payload[0];
				if (new_ts_value >= sizeof(ts_hz) / sizeof(ts_hz[0]))
					break;
				uint32_t new_ts = ts_hz[new_ts_value];

				if (g_ts_value_requested != 0xFF) {
					// Response to our set command
					if (new_ts_value != g_ts_value_requested) {
						// Rig rejected it -- restore local state, clear pending
						g_ts_value_requested = 0xFF;
						break;
					}
					// Confirmed -- record time, log, update state
					g_ts_value_requested = 0xFF;
					clock_gettime(CLOCK_MONOTONIC, &g_ts_confirmed_at);
					if (new_ts != g_last_logged_ts && g_last_logged_ts != UINT32_MAX) {
						char old_buf[16], new_buf[16];
						format_hz(civ->ts, old_buf, sizeof(old_buf), 7);
						format_hz(new_ts,  new_buf, sizeof(new_buf), 7);
						log_print("TS step: %s Hz -> %s Hz", old_buf, new_buf);
					}
					g_last_logged_ts = new_ts;
					civ->ts       = new_ts;
					civ->ts_value = new_ts_value;
				} else {
					// Unsolicited transceive broadcast.
					// Suppress for 800ms after a confirmed change -- rig echoes old value.
					if (g_ts_confirmed_at.tv_sec != 0) {
						struct timespec now;
						clock_gettime(CLOCK_MONOTONIC, &now);
						long ms = (now.tv_sec  - g_ts_confirmed_at.tv_sec)  * 1000 +
						          (now.tv_nsec - g_ts_confirmed_at.tv_nsec) / 1000000;
						if (ms < 800)
							break;
					}
					// Genuine change (e.g. changed on rig front panel)
					if (new_ts != g_last_logged_ts && g_last_logged_ts != UINT32_MAX) {
						char old_buf[16], new_buf[16];
						format_hz(civ->ts, old_buf, sizeof(old_buf), 7);
						format_hz(new_ts,  new_buf, sizeof(new_buf), 7);
						log_print("TS step: %s Hz -> %s Hz", old_buf, new_buf);
					}
					g_last_logged_ts = new_ts;
					civ->ts       = new_ts;
					civ->ts_value = new_ts_value;
				}
			}
			break;

		case 0x14:
			if (payload_len >= 3) {
				uint16_t v   = ((uint16_t)payload[1] << 8) | payload[2];
				int      pct = (int)((v / (double)0x0255) * 100.0);
				switch (payload[0]) {
					case 0x02: civ->rf_gain_percent = pct; break;
					case 0x03: civ->sql_percent     = pct; break;
					case 0x0A: civ->pwr_percent     = pct; break;
				}
			}
			break;

		case 0x15:
			if (payload_len >= 1) {
				switch (payload[0]) {
					case 0x02: civ->last_s_received_at   = time(NULL); break;
					case 0x12: civ->last_swr_received_at = time(NULL); break;
					case 0x16: civ->last_ovf_received_at = time(NULL); break;
				}
			}
			break;

		case 0x16:
			if (payload_len >= 2) {
				switch (payload[0]) {
					case 0x02: civ->preamp     = payload[1];        break;
					case 0x12: civ->agc        = payload[1];        break;
					case 0x22: civ->nb_enabled = (payload[1] != 0); status_log_report_nb_enabled(civ->nb_enabled); break;
					case 0x40: civ->nr_enabled = (payload[1] != 0); status_log_report_nr_enabled(civ->nr_enabled); break;
					case 0x41:
						civ->notch_mode = (int)payload[1];
						status_log_report_notch(civ->notch_mode);
						break;
				}
			}
			break;

		case 0x1A:
			if (payload_len >= 2 && payload[0] == 0x06) {
				int new_data_mode  = payload[1] & 0x0f;
				civ->waiting_data  = false;
				if (new_data_mode != civ->data_mode) {
					civ->data_mode = new_data_mode;
					log_freqmode(civ);
				} else if (!waiting_for_full_state(civ)) {
					// All three replies received — log the settled state.
					log_freqmode(civ);
				}
			} else if (payload_len >= 4 && payload[0] == 0x05 && 
			           payload[1] == 0x00 && payload[2] == 0x63) {
				// DATA OFF MOD input source response: 0x1A 0x05 0x00 0x63 <value> (IC-7851)
				int new_mod_source = payload[3];
				if (!civ->mod_source_known) {
					civ->mod_source = new_mod_source;
					civ->mod_source_saved = new_mod_source;
					civ->mod_source_known = true;
					log_print("MOD source: %s", mod_source_name(new_mod_source));
					if (g_mod_kept) {
						// Reconnected: the rig is still on our setting, the
						// original is the one from before the first connection
						civ->mod_source_saved    = g_mod_kept_saved;
						civ->mod_source_user_set = g_mod_kept_user_set;
						civ->mod_source_changed  = g_mod_kept_user_set ||
						                           new_mod_source != g_mod_kept_saved;
					}
				} else {
					civ->mod_source = new_mod_source;
				}
			} else {
				log_debug("civ: 0x1A subcode=0x%02x payload_len=%zu bytes=%02x %02x %02x %02x",
					payload[0], payload_len,
					payload_len > 0 ? payload[0] : 0,
					payload_len > 1 ? payload[1] : 0,
					payload_len > 2 ? payload[2] : 0,
					payload_len > 3 ? payload[3] : 0);
			}
			break;

		case 0x1C:
			if (payload_len >= 2) {
				switch (payload[0]) {
					case 0x00:
						civ->ptt = (payload[1] != 0);
						if (!civ->ptt) civ->ptt_timeout_at = 0;
						log_debug("civ: PTT=%d ptt_timeout_at=%ld", civ->ptt, civ->ptt_timeout_at);
						log_feedback("PTT: %s", civ->ptt ? "TX" : "RX");
						break;
					case 0x01: {
						bool was_tuning  = civ->tune;
						bool was_cycling = civ->tune_cycling;
						civ->tune         = (payload[1] != 0x00);
						civ->tune_cycling = (payload[1] == 0x02);
						if (!civ->tune) {
							civ->tune_timeout_at = 0;
							civ->tune_cycling    = false;
						}
						log_debug("civ: tune=%d cycling=%d tune_timeout_at=%ld",
						          civ->tune, civ->tune_cycling, civ->tune_timeout_at);
						if (was_cycling && !civ->tune_cycling) {
							// tune cycle finished — tuner stays enabled
							civ->tune_timeout_at = 0;
							log_feedback("tune: cycle complete, tuner %s",
							          civ->tune ? "on" : "off");
						} else if (civ->tune_cycling && !was_cycling) {
							log_feedback("tune: cycle running");
						} else if (civ->tune && !was_tuning) {
							log_feedback("tune: on");
						} else if (!civ->tune && was_tuning) {
							log_feedback("tune: off");
						} else if (civ->tune_log_next_reply) {
							log_feedback("tune: %s",
							          civ->tune_cycling ? "cycle running" :
							          civ->tune         ? "on" : "off");
						}
						civ->tune_log_next_reply = false;
						break;
					}
				}
			}
			break;

		case 0x25:
			if (payload_len >= 6) {
				uint32_t freq = decode_freq_data(payload + 1, 5);
				if (payload[0] == 0x00) {
					bool changed = (freq != civ->freq && freq > 0);
					if (changed && civ->has_sub_rx && civ->tracking && civ->sub_freq > 0) {
						int32_t new_sub = (int32_t)freq + civ->tracking_offset;
						if (new_sub > 0) {
							pthread_mutex_unlock(&civ->mutex);
							civ_control_set_sub_vfo_freq((uint32_t)new_sub);
							pthread_mutex_lock(&civ->mutex);
						}
					}
					civ->freq    = freq;
					civ->band_idx = find_band_idx(freq);
					civ->last_vfo_freq_received_at = time(NULL);
					if (changed) log_freqmode(civ);
				} else if (payload[0] == 0x01) {
					bool changed = (freq != civ->sub_freq);
					civ->sub_freq = freq;
					civ->waiting_sub_freq = false;
					if (freq > 0) status_log_report_sub_frequency(freq);
					if (changed) log_freqmode(civ);
				}
			}
			break;

		case 0x26:
			// Sub receiver mode/filter (IC-7610, IC-7851, IC-7760)
			if (payload_len >= 3 && payload[0] == 0x01) {
				int mode_idx   = find_mode_idx(payload[1]);
				int filter_idx = find_filter_idx(payload[2]);
				civ->sub_mode_idx   = mode_idx;
				civ->sub_filter_idx = filter_idx;
				civ->waiting_sub_mode = false;
				status_log_report_sub_mode(
					civ_operating_modes[mode_idx].name,
					civ->sub_data_mode != 0,
					civ_filters[filter_idx].name);
				log_debug("civ: sub mode=%s filter=%s",
				          civ_operating_modes[mode_idx].name,
				          civ_filters[filter_idx].name);
			}
			break;

		case 0xfa: {
			// FA — rig rejected the command.
			// Find the oldest queued entry whose echo has been seen and dispatch.
			reply_entry_t* e = NULL;
			for (int i = 0; i < g_reply_queue_len; i++) {
				int idx = (g_reply_queue_tail + i) % REPLY_QUEUE_SIZE;
				if (g_reply_queue[idx].echo_seen) {
					e = &g_reply_queue[idx];
					// Pop everything up to and including this entry
					g_reply_queue_tail = (idx + 1) % REPLY_QUEUE_SIZE;
					g_reply_queue_len -= (i + 1);
					break;
				}
			}
			if (!e) {
				log_debug("civ: FA with no matching queued command");
				break;
			}
			log_debug("civ: FA for cmd=%s", e->name);
			uint8_t addr = civ_addr();
			const char* cn = e->name;

			if (strcmp(cn, "setMainFreq") == 0) {
				char freq_str[32];
				format_freq(e->freq, freq_str, sizeof(freq_str));
				log_print("rejected by rig: %s out of range — keeping current freq", freq_str);
				civ->freq = 0;  // force 0x03 reply to update and redisplay
				uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x03, 0xFD};
				init_cmd(&cmd_query_freq, "queryFreq", q, sizeof(q));
				pthread_mutex_unlock(&civ->mutex);
				send_cmd(&cmd_query_freq);
				pthread_mutex_lock(&civ->mutex);

			} else if (strcmp(cn, "setSubFreq") == 0) {
				char freq_str[32];
				format_freq(e->freq, freq_str, sizeof(freq_str));
				log_print("rejected by rig: sub freq %s out of range — keeping current sub freq", freq_str);
				civ->sub_freq = 0;  // force 0x25 0x01 reply to update
				uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x25, 0x01, 0xFD};
				init_cmd(&cmd_set_sub_freq, "querySubFreq", q, sizeof(q));
				pthread_mutex_unlock(&civ->mutex);
				send_cmd(&cmd_set_sub_freq);
				pthread_mutex_lock(&civ->mutex);

			} else if (strcmp(cn, "setMode") == 0 || strcmp(cn, "setDataMode") == 0) {
				log_print("rejected by rig: mode/filter change not accepted — re-querying");
				uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x04, 0xFD};
				init_cmd(&cmd_query_mode, "queryMode", q, sizeof(q));
				pthread_mutex_unlock(&civ->mutex);
				send_cmd(&cmd_query_mode);
				pthread_mutex_lock(&civ->mutex);

			} else if (strcmp(cn, "setSplit") == 0) {
				log_print("rejected by rig: split change not accepted — re-querying");
				uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x0F, 0xFD};
				init_cmd(&cmd_query_split, "querySplit", q, sizeof(q));
				pthread_mutex_unlock(&civ->mutex);
				send_cmd(&cmd_query_split);
				pthread_mutex_lock(&civ->mutex);

			} else if (strcmp(cn, "setVFO") == 0 || strcmp(cn, "focusMainSub") == 0) {
				log_print("rejected by rig: VFO change not accepted — re-querying");
				uint8_t q_freq[] = {0xFE, 0xFE, addr, 0xE0, 0x03, 0xFD};
				uint8_t q_mode[] = {0xFE, 0xFE, addr, 0xE0, 0x04, 0xFD};
				init_cmd(&cmd_query_freq, "queryFreq", q_freq, sizeof(q_freq));
				init_cmd(&cmd_query_mode, "queryMode", q_mode, sizeof(q_mode));
				pthread_mutex_unlock(&civ->mutex);
				send_cmd(&cmd_query_freq);
				send_cmd(&cmd_query_mode);
				pthread_mutex_lock(&civ->mutex);

			} else {
				log_debug("civ: FA unhandled for cmd=%s", cn);
			}
			break;
		}

		case 0xfb: {
			// FB — rig accepted the command. Pop the oldest echo-seen queue entry.
			bool popped = false;
			for (int i = 0; i < g_reply_queue_len; i++) {
				int idx = (g_reply_queue_tail + i) % REPLY_QUEUE_SIZE;
				if (g_reply_queue[idx].echo_seen) {
					log_debug("civ: FB for cmd=%s", g_reply_queue[idx].name);
					g_reply_queue_tail = (idx + 1) % REPLY_QUEUE_SIZE;
					g_reply_queue_len -= (i + 1);
					popped = true;
					break;
				}
			}
			if (!popped)
				log_debug("civ: FB with no matching queued command");
			break;
		}

		default:
			log_debug("civ: unhandled cmd=0x%02x payload_len=%zu", cmd, payload_len);
			break;
	}

	pthread_mutex_unlock(&civ->mutex);
	return true;
}

//
// Main loop
//

static void* civ_control_loop(void* arg) {
	civ_control_t* civ = (civ_control_t*)arg;
	time_t last_tune_poll    = 0;
	time_t last_status_print = 0;
	time_t last_dw_poll      = 0;
	struct timespec last_sub_poll = {0, 0};  // Sub freq poll (ms precision)

	while (!civ->stop_requested) {
		time_t now = time(NULL);

		if (civ->ptt_timeout_at > 0 && now >= civ->ptt_timeout_at) {
			civ->ptt_timeout_at = 0;
			if (civ->ptt) {
				log_print("PTT timeout, releasing");
				civ_control_set_ptt(false);
			}
		}

		if (civ->tune_timeout_at > 0 && now >= civ->tune_timeout_at) {
			civ->tune_timeout_at = 0;
			log_debug("civ: tune timeout fired, tune=%d cycling=%d — polling final state",
			          civ->tune, civ->tune_cycling);
			if (civ->tune) {
				uint8_t addr = civ->radio_address ? civ->radio_address : args_civ_address;
				uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x1C, 0x01, 0xFD};
				init_cmd(&cmd_query_tune, "queryTuneFinal", q, sizeof(q));
				civ->tune_log_next_reply = true;
				send_cmd(&cmd_query_tune);
			}
		}

		if (civ->tune_cycle_pending) {
			struct timespec ts_now;
			clock_gettime(CLOCK_MONOTONIC, &ts_now);
			if (ts_now.tv_sec > civ->tune_cycle_after.tv_sec ||
			    (ts_now.tv_sec == civ->tune_cycle_after.tv_sec &&
			     ts_now.tv_nsec >= civ->tune_cycle_after.tv_nsec)) {
				civ->tune_cycle_pending = false;
				uint8_t addr = civ->radio_address ? civ->radio_address : args_civ_address;
				uint8_t pkt[] = {0xFE, 0xFE, addr, 0xE0, 0x1C, 0x01, 0x02, 0xFD};
				init_cmd(&cmd_tune_cycle, "setTuneCycle", pkt, sizeof(pkt));
				log_debug("civ: firing deferred tune cycle packet");
				send_cmd(&cmd_tune_cycle);
			}
		}

		if (civ->freq_confirm_pending) {
			struct timespec ts_now;
			clock_gettime(CLOCK_MONOTONIC, &ts_now);
			if (ts_now.tv_sec > civ->freq_confirm_after.tv_sec ||
			    (ts_now.tv_sec == civ->freq_confirm_after.tv_sec &&
			     ts_now.tv_nsec >= civ->freq_confirm_after.tv_nsec)) {
				civ->freq_confirm_pending = false;
				uint8_t addr = civ->radio_address ? civ->radio_address : args_civ_address;
				uint8_t q[]  = {0xFE, 0xFE, addr, 0xE0, 0x03, 0xFD};
				civ->waiting_freq = true;
				init_cmd(&cmd_query_freq, "queryFreqConfirm", q, sizeof(q));
				send_cmd(&cmd_query_freq);
			}
		}

		if (civ->tune && now - last_tune_poll >= 2) {
			last_tune_poll = now;
			uint8_t addr = civ->radio_address ? civ->radio_address : args_civ_address;
			uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x1C, 0x01, 0xFD};
			init_cmd(&cmd_query_tune, "queryTune", q, sizeof(q));
			send_cmd(&cmd_query_tune);
		}

		if (args_stereo && civ->has_sub_rx && now - last_dw_poll >= 2) {
			last_dw_poll = now;
			uint8_t addr = civ->radio_address ? civ->radio_address : args_civ_address;
			uint8_t q_dw[] = {0xFE, 0xFE, addr, 0xE0, 0x07, 0xC2, 0xFD};
			static civ_cmd_t cmd_poll_dualwatch;
			init_cmd(&cmd_poll_dualwatch, "pollDualwatch", q_dw, sizeof(q_dw));
			send_cmd(&cmd_poll_dualwatch);
		}

		// Poll sub frequency every 500ms when dualwatch is active
		if (civ->has_sub_rx && civ->dualwatch) {
			struct timespec ts_now;
			clock_gettime(CLOCK_MONOTONIC, &ts_now);
			long ms_since_sub_poll = (ts_now.tv_sec - last_sub_poll.tv_sec) * 1000 +
			                         (ts_now.tv_nsec - last_sub_poll.tv_nsec) / 1000000;
			if (ms_since_sub_poll >= 500) {
				last_sub_poll = ts_now;
				uint8_t addr = civ->radio_address ? civ->radio_address : args_civ_address;
				uint8_t q_sub[] = {0xFE, 0xFE, addr, 0xE0, 0x25, 0x01, 0xFD};
				static civ_cmd_t cmd_poll_sub_freq;
				init_cmd(&cmd_poll_sub_freq, "pollSubFreq", q_sub, sizeof(q_sub));
				send_cmd(&cmd_poll_sub_freq);
			}
		}

		if (civ->power_on_pending && civ->freq == 0) {
			static time_t last_query_retry = 0;
			if (now - last_query_retry >= 5) {
				last_query_retry = now;
				log_debug("civ: freq not yet known after power-on, retrying query_state");
				civ_control_query_state();
			}
		} else if (civ->power_on_pending && civ->freq > 0) {
			civ->power_on_pending = false;
		}

		// Recovery timeout handling
		if (civ->recovery_pending) {
			time_t elapsed = now - civ->recovery_started_at;
			if (elapsed >= 3) {
				// Recovery attempt timed out
				civ->recovery_pending = false;
				if (civ->recovery_attempts < 3) {
					log_print("CI-V: no response — retrying recovery (attempt %d/3)",
					          civ->recovery_attempts + 1);
					// Reset address and try probe instead
					civ->radio_address = 0;
					civ_control_try_recovery();
				} else {
					log_print("CI-V: recovery failed after 3 attempts");
					log_print("radio may be powered off — press P to power on, q to quit");
					civ->standby_wait = true;
					civ->radio_address = 0;
					civ->recovery_attempts = 0;
				}
			}
		}

		// Set MOD source to LAN once we know the current setting
		// This enables TX audio over the network
		// Skip if currently restoring MOD source during shutdown
		if (civ->mod_source_known && !civ->mod_source_changed && 
		    civ->mod_source != 4 && !civ->standby_wait && !civ->mod_source_restoring) {
			civ_control_set_mod_source_lan();
		}

		flush_freqmode_log(civ);

		if (!civ->standby_wait && civ->freq > 0 && !waiting_for_full_state(civ) &&
		    now - last_status_print >= 30) {
			last_status_print = now;
			do_print_freqmode(civ);
		}

		usleep(100000);
	}

	return NULL;
}

//
// Init / deinit
//

int civ_control_init(serial_stream_t* stream) {
	civ_control_t* civ = &g_civ_control;

	// Still the state of the previous connection, if there was one
	if (civ->mod_source_known && civ->mod_source_changed) {
		g_mod_kept          = true;
		g_mod_kept_saved    = civ->mod_source_saved;
		g_mod_kept_user_set = civ->mod_source_user_set;
	}
	g_reply_queue_head = g_reply_queue_tail = g_reply_queue_len = 0;

	memset(civ, 0, sizeof(civ_control_t));
	civ->stream = stream;
	civ->ts     = 1000;
	pthread_mutex_init(&civ->mutex, NULL);
	civ->stop_requested = false;
	civ->running        = true;

	// Try to select band table from control stream device name if available
	if (g_control_stream.device_name[0]) {
		select_band_table(g_control_stream.device_name);
	}

	if (args_power_on)
		civ->power_cmd = 1;
	else if (args_power_off)
		civ->power_cmd = -1;

	if (args_civ_address != 0x00) {
		civ->radio_address = args_civ_address;
		log_print("CI-V control initialized (radio address 0x%02x, user-specified)", civ->radio_address);
		if (civ->power_cmd != 0) {
			if (civ->power_cmd > 0)
				civ_control_power_on();
			else
				civ_control_power_off();
			civ->power_cmd_sent = true;
			int cmd_was = civ->power_cmd;
			civ->power_cmd = 0;
			if (cmd_was > 0)
				civ_control_query_state();
		} else {
			civ_control_query_state();
		}
	} else {
		log_print("CI-V control initialized (radio address: auto-detect)");
	}

	if (pthread_create(&civ->thread, NULL, civ_control_loop, civ) != 0) {
		log_error("failed to create civ control thread");
		return -1;
	}

	return 0;
}

//
// CW sending (CI-V command 0x17)
//

int civ_control_set_cw_speed(const uint8_t bcd[2]) {
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x0C, bcd[0], bcd[1], 0xFD};
	init_cmd(&cmd_cw_speed, "setCWSpeed", packet, sizeof(packet));
	return send_cmd(&cmd_cw_speed);
}

int civ_control_send_cw_message(const uint8_t *msg, size_t len) {
	if (len == 0 || len > 30) return -1;

	// Build packet: FE FE <addr> E0 17 <msg bytes> FD
	uint8_t packet[36];  // 4 header + 1 cmd + 30 data + 1 FD = 36 max
	size_t pkt_len = 0;

	packet[pkt_len++] = 0xFE;
	packet[pkt_len++] = 0xFE;
	packet[pkt_len++] = civ_addr();
	packet[pkt_len++] = 0xE0;
	packet[pkt_len++] = 0x17;

	for (size_t i = 0; i < len; i++)
		packet[pkt_len++] = msg[i];

	packet[pkt_len++] = 0xFD;

	init_cmd(&cmd_cw_message, "sendCW", packet, pkt_len);
	return send_cmd(&cmd_cw_message);
}

int civ_control_send_cw_stop(void) {
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x17, 0xFF, 0xFD};
	init_cmd(&cmd_cw_stop, "stopCW", packet, sizeof(packet));
	return send_cmd(&cmd_cw_stop);
}

//
// Break-in control (CI-V command 0x16 0x47)
//
// 0 = off, 1 = semi break-in, 2 = full break-in
//

int civ_control_set_breakin(int mode) {
	if (mode < 0 || mode > 2) return -1;
	uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x47, (uint8_t)mode, 0xFD};
	init_cmd(&cmd_set_breakin, "setBreakIn", packet, sizeof(packet));
	return send_cmd(&cmd_set_breakin);
}

//
// CW mode helpers
//

bool civ_control_is_cw_mode(void) {
	civ_control_t* civ = &g_civ_control;
	if (civ->operating_mode_idx < 0 ||
	    civ->operating_mode_idx >= (int)CIV_OPERATING_MODES_COUNT)
		return false;
	uint8_t code = civ_operating_modes[civ->operating_mode_idx].code;
	return (code == 0x03 || code == 0x07);  // CW=0x03, CW-R=0x07
}

int civ_control_ensure_cw_mode(void) {
	if (civ_control_is_cw_mode()) return 0;
	civ_control_t* civ = &g_civ_control;
	const char *cur = "unknown";
	if (civ->operating_mode_idx >= 0 &&
	    civ->operating_mode_idx < (int)CIV_OPERATING_MODES_COUNT)
		cur = civ_operating_modes[civ->operating_mode_idx].name;
	log_print("current mode is %s, switching to CW", cur);
	return civ_control_set_operating_mode_by_name("CW");
}

void civ_control_set_device_model(const char* device_name) {
	select_band_table(device_name);
}

void civ_control_deinit(void) {
	civ_control_t* civ = &g_civ_control;
	if (!civ->running) return;
	civ->stop_requested = true;
	pthread_join(civ->thread, NULL);
	pthread_mutex_destroy(&civ->mutex);
	civ->running = false;
	log_print("CI-V control deinitialized");
}
