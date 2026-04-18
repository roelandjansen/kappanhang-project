#include "status_log.h"
#include "args.h"
#include "netstat.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>
#include <sys/time.h>
#include <math.h>

//
// Status log - Real-time status bar display
//
// Displays live radio status in a compact 3-line format with ANSI colors.
// Updates continuously while radio is active.
//
// Display format (3 lines):
// Line 1: Frequency, Mode, Filter, S-meter, Preamp, AGC, TX power
// Line 2: Network stats (BPS up/down, latency, packet loss, retransmits)
// Line 3: Audio state, Runtime, Split mode
//
// Features:
// - Color-coded TX/RX/TUNE states
// - Live S-meter display
// - Network performance monitoring
// - Audio recording/monitoring indicators
// - Split mode visualization
// - Overflow (OVF) warnings
//
// Colors:
// - RX: White on green
// - TX: White on red (blinking during TX)
// - TUNE: White on yellow
// - OFF: White on white
// - OVF: Hi magenta (overflow warning)
// - Split: White on green when active
//
// Update mechanism:
// - Report functions called from various modules
// - Mutex-protected data structure
// - Background thread prints status every 500ms
// - ANSI sequences move cursor and clear lines
//
// Integration:
// - civ_control reports: frequency, mode, PTT, S-meter, etc.
// - netstat reports: bandwidth, latency, packet loss
// - audio_stream reports: monitoring/recording state
// - pkt7 reports: RTT latency
//
// Thread safety:
// - All report_* functions are mutex-protected
// - Print loop runs in dedicated thread
// - Safe concurrent updates from multiple sources
//

//
// ANSI color codes
//

#define COLOR_RESET         "\033[0m"
#define COLOR_WHITE_ON_WHITE "\033[97;47m"
#define COLOR_WHITE_ON_GREEN "\033[97;42m"
#define COLOR_WHITE_ON_RED   "\033[97;41m"
#define COLOR_WHITE_ON_RED_BLINK "\033[97;5;41m"
#define COLOR_WHITE_ON_YELLOW "\033[97;43m"
#define COLOR_HI_MAGENTA    "\033[95m"

//
// ANSI control sequences
//

#define ANSI_CLEAR_LINE     "\033[2K"
#define ANSI_CURSOR_UP      "\033[1A"

//
// External keyboard module
//

extern bool keyboard_is_initialized(void);

//
// Status log data structure
//
// Contains all radio state for display.
//

typedef struct {
	char line1[256];  // Frequency, mode, S-meter, controls
	char line2[256];  // Network statistics
	char line3[256];  // Audio state, runtime, split

	// Radio state
	bool ptt;
	bool tune;
	uint32_t frequency;
	uint32_t sub_frequency;

	// Mode and filter
	char mode[32];
	char data_mode[8];
	char filter[32];
	char sub_mode[32];
	char sub_data_mode[8];
	char sub_filter[32];

	// Controls and meters
	char preamp[32];
	char agc[32];
	char tx_power[32];
	char rf_gain[32];
	char sql[32];
	bool nr_enabled;
	bool nb_enabled;
	int  notch_mode;    // 0=off, 1=man, 2=auto
	char s[16];          // S-meter
	bool ovf;            // Overflow
	char swr[16];        // SWR meter
	char ts[32];         // Tuning step
	char split[64];      // Split mode display
	int split_mode;      // Split mode status

	// Timing
	time_t start_time;
	char rtt_str[16];    // RTT latency

	// Audio state
	bool audio_mon_on;
	bool audio_rec_on;
	char audio_state_str[32];
} status_log_data_t;

//
// Pre-generated color strings (for performance)
//

typedef struct {
	char rx_color_start[32];
	char state_tx[32];
	char state_tune[32];
	char audio_off[32];
	char audio_mon_on[32];
	char audio_rec[32];
	char ovf[32];
	char split_color_start[32];
    char color_end[32];
} pregenerated_t;

// Global status log state
typedef struct {
    pthread_t thread;
    pthread_mutex_t mutex;
    bool stop_requested;
    bool thread_running;
    
    pregenerated_t pregen;
    status_log_data_t* data;
} status_log_t;

static status_log_t g_status_log = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .stop_requested = false,
    .thread_running = false,
    .data = NULL
};

// Forward declarations
static void status_log_update(void);
static void status_log_init_colors(void);

// Check if terminal supports colors and realtime display
bool status_log_is_realtime_internal(void) {
    // Disabled - we now print status as regular log lines, not ANSI in-place updates
    return false;
}

// Thread-safe check
bool status_log_is_realtime(void) {
    pthread_mutex_lock(&g_status_log.mutex);
    bool result = g_status_log.thread_running && status_log_is_realtime_internal();
    pthread_mutex_unlock(&g_status_log.mutex);
    return result;
}

// Lock/unlock for external use
void status_log_lock(void) {
    pthread_mutex_lock(&g_status_log.mutex);
}

void status_log_unlock(void) {
    pthread_mutex_unlock(&g_status_log.mutex);
}

// Clear current line
void status_log_clear_internal(void) {
    printf(ANSI_CLEAR_LINE);
}

// Print the status display
void status_log_print(void) {
    pthread_mutex_lock(&g_status_log.mutex);
    
    if (!g_status_log.data) {
        pthread_mutex_unlock(&g_status_log.mutex);
        return;
    }
    
    // Update status data before printing
    status_log_update();
    
    // Copy line3 to local buffer before unlocking
    char line3_copy[256];
    strncpy(line3_copy, g_status_log.data->line3, sizeof(line3_copy) - 1);
    line3_copy[sizeof(line3_copy) - 1] = '\0';
    
    pthread_mutex_unlock(&g_status_log.mutex);
    
    // Print after unlocking to avoid deadlock with log_impl
    log_print("%s", line3_copy);
}

// Padding helpers
static void pad_left(char* dst, const char* src, int length) {
	int src_len = strlen(src);
	int pad_count = length - src_len;
	
	// Cap to buffer size (16-byte buffers)
	if (length > 15) length = 15;
	
	if (pad_count <= 0) {
		strncpy(dst, src, 15);
		dst[15] = '\0';
		return;
	}
	
	if (pad_count > 15) pad_count = 15;
	
	memset(dst, ' ', pad_count);
	int copy_len = length - pad_count;
	if (copy_len > 15 - pad_count) copy_len = 15 - pad_count;
	if (copy_len > src_len) copy_len = src_len;
	memcpy(dst + pad_count, src, copy_len);
	dst[length] = '\0';
}

static void pad_right(char* dst, const char* src, int length) {
	// Cap to buffer size (16-byte buffers)
	if (length > 15) length = 15;
	
	// Copy source (up to 15 bytes)
	int src_len = strlen(src);
	if (src_len > 15) src_len = 15;
	memcpy(dst, src, src_len);
	
	// Pad with spaces
	for (int i = src_len; i < length && i < 15; i++) {
		dst[i] = ' ';
	}
	dst[length] = '\0';
}

// Format uptime
static void format_uptime(char* buf, size_t size, time_t start_time) {
    time_t uptime = time(NULL) - start_time;
    int days = uptime / 86400;
    int hours = (uptime % 86400) / 3600;
    int minutes = (uptime % 3600) / 60;
    int seconds = uptime % 60;
    
    snprintf(buf, size, "%02d:%02d:%02d:%02d", days, hours, minutes, seconds);
}

// Update audio state string
static void update_audio_state_str(void) {
    if (!g_status_log.data) {
        return;
    }
    
    const char* state_str;
    if (g_status_log.data->audio_rec_on) {
        state_str = g_status_log.pregen.audio_rec;
    } else if (g_status_log.data->audio_mon_on) {
        state_str = g_status_log.pregen.audio_mon_on;
    } else {
        state_str = g_status_log.pregen.audio_off;
    }
    
    snprintf(g_status_log.data->audio_state_str, 
             sizeof(g_status_log.data->audio_state_str), "%s", state_str);
}

// Report functions
void status_log_report_rtt_latency(uint32_t ms) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        snprintf(g_status_log.data->rtt_str, sizeof(g_status_log.data->rtt_str), "%u", ms);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_audio_mon(bool enabled) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->audio_mon_on = enabled;
        update_audio_state_str();
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_audio_rec(bool enabled) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->audio_rec_on = enabled;
        update_audio_state_str();
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_frequency(uint32_t freq_hz) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->frequency = freq_hz;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_sub_frequency(uint32_t freq_hz) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->sub_frequency = freq_hz;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_mode(const char* mode, bool data_mode, const char* filter) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        strncpy(g_status_log.data->mode, mode, sizeof(g_status_log.data->mode) - 1);
        snprintf(g_status_log.data->data_mode, sizeof(g_status_log.data->data_mode), 
                 "%s", data_mode ? "-D" : "");
        strncpy(g_status_log.data->filter, filter, sizeof(g_status_log.data->filter) - 1);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_sub_mode(const char* mode, bool data_mode, const char* filter) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        strncpy(g_status_log.data->sub_mode, mode, sizeof(g_status_log.data->sub_mode) - 1);
        snprintf(g_status_log.data->sub_data_mode, sizeof(g_status_log.data->sub_data_mode),
                 "%s", data_mode ? "-D" : "");
        strncpy(g_status_log.data->sub_filter, filter, sizeof(g_status_log.data->sub_filter) - 1);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_preamp(int preamp) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        snprintf(g_status_log.data->preamp, sizeof(g_status_log.data->preamp), "PAMP%d", preamp);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_agc(const char* agc) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        snprintf(g_status_log.data->agc, sizeof(g_status_log.data->agc), "AGC%s", agc);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_nr_enabled(bool enabled) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->nr_enabled = enabled;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_nb_enabled(bool enabled) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->nb_enabled = enabled;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_notch(int mode) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->notch_mode = mode;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_s(const char* s_value) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        strncpy(g_status_log.data->s, s_value, sizeof(g_status_log.data->s) - 1);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_ovf(bool ovf) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->ovf = ovf;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_swr(double swr) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        snprintf(g_status_log.data->swr, sizeof(g_status_log.data->swr), "%.1f", swr);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_ts(uint32_t ts) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        if (ts >= 1000) {
            double ts_k = (double)ts / 1000.0;
            if (ts % 1000 == 0) {
                snprintf(g_status_log.data->ts, sizeof(g_status_log.data->ts), "TS%.0fk", ts_k);
            } else if (ts % 100 == 0) {
                snprintf(g_status_log.data->ts, sizeof(g_status_log.data->ts), "TS%.1fk", ts_k);
            } else {
                snprintf(g_status_log.data->ts, sizeof(g_status_log.data->ts), "TS%.2fk", ts_k);
            }
        } else {
            snprintf(g_status_log.data->ts, sizeof(g_status_log.data->ts), "TS%u", ts);
        }
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_ptt(bool ptt, bool tune) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->ptt = ptt;
        g_status_log.data->tune = tune;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_tx_power(int percent) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        snprintf(g_status_log.data->tx_power, sizeof(g_status_log.data->tx_power), "%d%%", percent);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_rf_gain(int percent) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        snprintf(g_status_log.data->rf_gain, sizeof(g_status_log.data->rf_gain), "%d%%", percent);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_sql(int percent) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        snprintf(g_status_log.data->sql, sizeof(g_status_log.data->sql), "%d%%", percent);
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

void status_log_report_split(int mode, const char* split) {
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data) {
        g_status_log.data->split_mode = mode;
        if (split && split[0] != '\0') {
            snprintf(g_status_log.data->split, sizeof(g_status_log.data->split),
                     "%s%s%s", g_status_log.pregen.split_color_start, split, COLOR_RESET);
        } else {
            g_status_log.data->split[0] = '\0';
        }
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}

// Update the display lines
static void status_log_update(void) {
    if (!g_status_log.data) {
        return;
    }
    
    status_log_data_t* d = g_status_log.data;
    
    // Build line 1: audio state + filter + preamp + agc + nr + nb + rf gain + sql
    char line1_tmp[256];
    int pos = 0;
    
    // Start with audio state
    pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, "%s", d->audio_state_str);
    
    // Add optional fields with space separator
    if (d->filter[0] && pos < (int)sizeof(line1_tmp)) {
        pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " %s", d->filter);
    }
    if (d->preamp[0] && pos < (int)sizeof(line1_tmp)) {
        pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " %s", d->preamp);
    }
    if (d->agc[0] && pos < (int)sizeof(line1_tmp)) {
        pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " %s", d->agc);
    }
    if (d->nr_enabled && pos < (int)sizeof(line1_tmp)) {
        pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " NR");
    }
    if (d->nb_enabled && pos < (int)sizeof(line1_tmp)) {
        pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " NB");
    }
    if (d->notch_mode > 0 && pos < (int)sizeof(line1_tmp)) {
        const char *nf_str = (d->notch_mode == 2) ? "NF:auto" :
                             (d->notch_mode == 1) ? "NF:man"  : "";
        pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " %s", nf_str);
    }
    if (d->rf_gain[0] && pos < (int)sizeof(line1_tmp)) {
        pos += snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " rfg %s", d->rf_gain);
    }
    if (d->sql[0] && pos < (int)sizeof(line1_tmp)) {
        snprintf(line1_tmp + pos, sizeof(line1_tmp) - pos, " sql %s", d->sql);
    }
    
    // Build line 2: state + frequency + ts + mode + split + tx power + swr
    char line2_tmp[256] = {0};
    char state_str[96];  // Increased from 64: rx_color[32] + s_padded[16] + space + RESET[4] + ovf[32] = 85 bytes max
    
    if (d->tune) {
        snprintf(state_str, sizeof(state_str), "%s", g_status_log.pregen.state_tune);
    } else if (d->ptt) {
        snprintf(state_str, sizeof(state_str), "%s", g_status_log.pregen.state_tx);
    } else {
        // RX mode
        char s_padded[16];
        const char* ovf_str = d->ovf ? g_status_log.pregen.ovf : "";
        
        if (strlen(d->s) <= 2) {
            char temp[16];
            snprintf(temp, sizeof(temp), "  %s", d->s);
            pad_right(s_padded, temp, 4);
            snprintf(state_str, sizeof(state_str), "%s%s %s%s",
                     g_status_log.pregen.rx_color_start, s_padded, 
                     COLOR_RESET, ovf_str);
        } else {
            char temp[16];
            snprintf(temp, sizeof(temp), " %s", d->s);
            pad_right(s_padded, temp, 5);
            snprintf(state_str, sizeof(state_str), "%s%s%s%s",
                     g_status_log.pregen.rx_color_start, s_padded,
                     COLOR_RESET, ovf_str);
        }
    }
    
    pos = snprintf(line2_tmp, sizeof(line2_tmp), "%s", state_str);
    
    // Frequency
    if (pos < (int)sizeof(line2_tmp)) {
        pos += snprintf(line2_tmp + pos, sizeof(line2_tmp) - pos, 
                        " %.6f", (double)d->frequency / 1000000.0);
    }
    
    // TS
    if (d->ts[0] && pos < (int)sizeof(line2_tmp)) {
        pos += snprintf(line2_tmp + pos, sizeof(line2_tmp) - pos, " %s", d->ts);
    }
    
    // Mode
    if (d->mode[0] && pos < (int)sizeof(line2_tmp)) {
        pos += snprintf(line2_tmp + pos, sizeof(line2_tmp) - pos, 
                        " %s%s", d->mode, d->data_mode);
    }
    
    // Split
    if (d->split[0] && pos < (int)sizeof(line2_tmp)) {
        if (d->split_mode == 1) {
            pos += snprintf(line2_tmp + pos, sizeof(line2_tmp) - pos,
                            " %s/%.6f/%s%s/%s",
                            d->split,
                            (double)d->sub_frequency / 1000000.0,
                            d->sub_mode, d->sub_data_mode, d->sub_filter);
        } else {
            pos += snprintf(line2_tmp + pos, sizeof(line2_tmp) - pos, " %s", d->split);
        }
    }
    
    // TX power
    if (d->tx_power[0] && pos < (int)sizeof(line2_tmp)) {
        pos += snprintf(line2_tmp + pos, sizeof(line2_tmp) - pos, 
                        " txpwr %s", d->tx_power);
    }
    
    // SWR (only when transmitting)
    if ((d->tune || d->ptt) && d->swr[0] && pos < (int)sizeof(line2_tmp)) {
        snprintf(line2_tmp + pos, sizeof(line2_tmp) - pos, " SWR%s", d->swr);
    }
    
    // Build line 3: uptime + rtt + network stats + hourly estimates
    uint64_t up_bps, down_bps;
    uint32_t total, lost, retransmits;
    netstat_get(&up_bps, &down_bps, &total, &lost, &retransmits);
    
    uint64_t up_per_hour, down_per_hour;
    netstat_get_hourly_estimate(&up_per_hour, &down_per_hour);
    
    char uptime_str[32];
    format_uptime(uptime_str, sizeof(uptime_str), d->start_time);
    
    char uptime_padded[16], rtt_padded[16];
    char up_padded[16], down_padded[16];
    
    pad_left(uptime_padded, uptime_str, 11);
    pad_left(rtt_padded, d->rtt_str, 5);
    pad_left(up_padded, netstat_format_byte_count(up_bps), 8);
    pad_left(down_padded, netstat_format_byte_count(down_bps), 8);
    
    // Format lost/total with right-aligned fixed-width fields
    char lost_num[16], total_num[16];
    snprintf(lost_num, sizeof(lost_num), "%u", lost);
    snprintf(total_num, sizeof(total_num), "%u", total);
    
    char lost_padded[16], total_padded[16];
    pad_left(lost_padded, lost_num, 7);
    pad_left(total_padded, total_num, 7);
    
    char lost_str[64];
    if (lost > 0) {
        snprintf(lost_str, sizeof(lost_str), "%s%s%s / %s",
                 COLOR_WHITE_ON_RED, lost_padded, COLOR_RESET, total_padded);
    } else {
        snprintf(lost_str, sizeof(lost_str), "%s / %s", lost_padded, total_padded);
    }
    
    char retx_str[32];
    if (retransmits > 0) {
        snprintf(retx_str, sizeof(retx_str), "%s%3u%s",
                 COLOR_WHITE_ON_YELLOW, retransmits, COLOR_RESET);
    } else {
        snprintf(retx_str, sizeof(retx_str), "%3u", retransmits);
    }
    
    // Format hourly estimates
    char up_hour_padded[16], down_hour_padded[16];
    pad_left(up_hour_padded, netstat_format_byte_count(up_per_hour), 8);
    pad_left(down_hour_padded, netstat_format_byte_count(down_per_hour), 8);
    
    char line3_tmp[256];
    snprintf(line3_tmp, sizeof(line3_tmp),
             "up %s rtt %sms up %s/s down %s/s retx %s lost %s  ~%s/h ~%s/h",
             uptime_padded, rtt_padded, up_padded, down_padded, retx_str, lost_str,
             up_hour_padded, down_hour_padded);
    
    // Always use simplified format for log output
    snprintf(d->line1, sizeof(d->line1), "%s", line1_tmp);
    snprintf(d->line2, sizeof(d->line2), "%s", line2_tmp);
    snprintf(d->line3, sizeof(d->line3), "%s", line3_tmp);
}

// Initialize color strings
static void status_log_init_colors(void) {
    // Audio state colors
    snprintf(g_status_log.pregen.audio_off, sizeof(g_status_log.pregen.audio_off),
             "%s  MON  %s", COLOR_WHITE_ON_WHITE, COLOR_RESET);
    snprintf(g_status_log.pregen.audio_mon_on, sizeof(g_status_log.pregen.audio_mon_on),
             "%s  MON  %s", COLOR_WHITE_ON_GREEN, COLOR_RESET);
    snprintf(g_status_log.pregen.audio_rec, sizeof(g_status_log.pregen.audio_rec),
             "%s  REC  %s", COLOR_WHITE_ON_RED_BLINK, COLOR_RESET);
    
    // State colors
    snprintf(g_status_log.pregen.state_tx, sizeof(g_status_log.pregen.state_tx),
             "%s  TX   %s", COLOR_WHITE_ON_RED_BLINK, COLOR_RESET);
    snprintf(g_status_log.pregen.state_tune, sizeof(g_status_log.pregen.state_tune),
             "%s  TUNE %s", COLOR_WHITE_ON_RED_BLINK, COLOR_RESET);
    
    // RX color
    snprintf(g_status_log.pregen.rx_color_start, sizeof(g_status_log.pregen.rx_color_start), "%s", COLOR_WHITE_ON_GREEN);
    
    // OVF color
    snprintf(g_status_log.pregen.ovf, sizeof(g_status_log.pregen.ovf),
             "%s OVF %s", COLOR_WHITE_ON_RED, COLOR_RESET);
    
    // Split color
    snprintf(g_status_log.pregen.split_color_start, sizeof(g_status_log.pregen.split_color_start), "%s", COLOR_HI_MAGENTA);
    snprintf(g_status_log.pregen.color_end, sizeof(g_status_log.pregen.color_end), "%s", COLOR_RESET);
}

// Main loop thread
static void* status_log_loop(void* arg) {
    (void)arg;
    
    uint32_t interval_ms = args_status_log_interval_ms;
    
    while (!g_status_log.stop_requested) {
        pthread_mutex_lock(&g_status_log.mutex);
        status_log_update();
        pthread_mutex_unlock(&g_status_log.mutex);
        
        status_log_print();
        
        usleep(interval_ms * 1000);
    }
    
    return NULL;
}

// Initialize status log data without starting periodic thread
void status_log_init_data(void) {
    pthread_mutex_lock(&g_status_log.mutex);
    
    // Initialize colors if needed
    if (g_status_log.pregen.audio_off[0] == '\0') {
        status_log_init_colors();
    }
    
    // Allocate data
    if (!g_status_log.data) {
        g_status_log.data = calloc(1, sizeof(status_log_data_t));
        if (!g_status_log.data) {
            pthread_mutex_unlock(&g_status_log.mutex);
            return;
        }
    }
    
    // Initialize data
    snprintf(g_status_log.data->s, sizeof(g_status_log.data->s), "%s", "S0");
    g_status_log.data->start_time = time(NULL);
    snprintf(g_status_log.data->rtt_str, sizeof(g_status_log.data->rtt_str), "%s", "?");
    snprintf(g_status_log.data->audio_state_str, sizeof(g_status_log.data->audio_state_str), "%s", g_status_log.pregen.audio_off);
    
    pthread_mutex_unlock(&g_status_log.mutex);
}

// Start periodic printing
void status_log_start_periodic_print(void) {
    pthread_mutex_lock(&g_status_log.mutex);
    
    // Initialize colors if needed
    if (g_status_log.pregen.audio_off[0] == '\0') {
        status_log_init_colors();
    }
    
    // Allocate data
    g_status_log.data = calloc(1, sizeof(status_log_data_t));
    if (!g_status_log.data) {
        pthread_mutex_unlock(&g_status_log.mutex);
        return;
    }
    
    // Initialize data
    snprintf(g_status_log.data->s, sizeof(g_status_log.data->s), "%s", "S0");
    g_status_log.data->start_time = time(NULL);
    snprintf(g_status_log.data->rtt_str, sizeof(g_status_log.data->rtt_str), "%s", "?");
    snprintf(g_status_log.data->audio_state_str, sizeof(g_status_log.data->audio_state_str), "%s", g_status_log.pregen.audio_off);
    
    // Start thread
    g_status_log.stop_requested = false;
    g_status_log.thread_running = true;
    
    if (pthread_create(&g_status_log.thread, NULL, status_log_loop, NULL) != 0) {
        log_error("failed to create status log thread");
        free(g_status_log.data);
        g_status_log.data = NULL;
        g_status_log.thread_running = false;
    }
    
    pthread_mutex_unlock(&g_status_log.mutex);
}

// Stop periodic printing
void status_log_stop_periodic_print(void) {
    if (!g_status_log.thread_running) {
        return;
    }
    
    g_status_log.stop_requested = true;
    
    // Wait for thread to finish
    pthread_join(g_status_log.thread, NULL);
    
    pthread_mutex_lock(&g_status_log.mutex);
    
    // Free data
    if (g_status_log.data) {
        free(g_status_log.data);
        g_status_log.data = NULL;
    }
    
    g_status_log.thread_running = false;
    
    pthread_mutex_unlock(&g_status_log.mutex);
}

// Initialize (stub - actual init happens in start_periodic_print)
void status_log_init(void) {
    // Nothing to do here
}

// Deinitialize
void status_log_deinit(void) {
    status_log_stop_periodic_print();
    
    // Free data if it was allocated but thread never started
    pthread_mutex_lock(&g_status_log.mutex);
    if (g_status_log.data && !g_status_log.thread_running) {
        free(g_status_log.data);
        g_status_log.data = NULL;
    }
    pthread_mutex_unlock(&g_status_log.mutex);
}
