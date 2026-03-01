#include "civ_control.h"
#include "control_stream.h"
#include "serial_stream.h"
#include "status_log.h"
#include "args.h"
#include "log.h"
// g_control_stream is defined as static in main.c but we need the device_name.
// Declared extern here so the linker resolves it at link time.
extern control_stream_t g_control_stream;
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
civ_control_t g_civ_control = {0};

// Pending freq/mode/filter state — set on any change, flushed after 200ms quiet period.
// This ensures we always log the *last* state rather than the first of a burst.
static bool     g_freqmode_pending = false;
static uint32_t g_pending_freq = 0;
static int      g_pending_mode_idx = -1;
static int      g_pending_filter_idx = -1;
static struct timespec g_pending_at = {0};
static uint32_t g_last_printed_freq = 0;
static int      g_last_printed_mode_idx = -1;
static int      g_last_printed_filter_idx = -1;
static int      g_last_printed_data_mode = -1;
static const civ_operating_mode_t civ_operating_modes[] = {
    {"LSB",    0x00}, {"USB",    0x01}, {"AM",     0x02}, {"CW",     0x03},
    {"RTTY",   0x04}, {"FM",     0x05}, {"WFM",    0x06}, {"CW-R",   0x07},
    {"RTTY-R", 0x08}, {"DV",     0x17}
};
#define CIV_OPERATING_MODES_COUNT (sizeof(civ_operating_modes)/sizeof(civ_operating_modes[0]))
static const civ_filter_t civ_filters[] = {
    {"FIL1", 0x01}, {"FIL2", 0x02}, {"FIL3", 0x03}
};
#define CIV_FILTERS_COUNT (sizeof(civ_filters)/sizeof(civ_filters[0]))
static civ_band_t civ_bands[] = {
    {1800000,   1999999,   0}, {3400000,   4099999,   0},
    {6900000,   7499999,   0}, {9900000,   10499999,  0},
    {13900000,  14499999,  0}, {17900000,  18499999,  0},
    {20900000,  21499999,  0}, {24400000,  25099999,  0},
    {28000000,  29999999,  0}, {50000000,  54000000,  0},
    {74800000,  107999999, 0}, {108000000, 136999999, 0},
    {144000000, 148000000, 0}, {420000000, 450000000, 0},
    {0, 0, 0}
};
#define CIV_BANDS_COUNT (sizeof(civ_bands)/sizeof(civ_bands[0]))
static civ_cmd_t cmd_set_ptt, cmd_set_tune, cmd_set_pwr, cmd_set_rf_gain;
static civ_cmd_t cmd_set_sql, cmd_set_nr, cmd_set_main_freq, cmd_set_sub_freq;
static civ_cmd_t cmd_set_mode, cmd_set_data_mode, cmd_set_preamp, cmd_set_agc;
static civ_cmd_t cmd_set_nr_enabled, cmd_set_ts, cmd_set_vfo, cmd_set_split;
static civ_cmd_t cmd_set_power;
static civ_cmd_t cmd_query;
static int send_cmd(civ_cmd_t* cmd);
static void init_cmd(civ_cmd_t* cmd, const char* name, const uint8_t* data, size_t len);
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
    uint32_t freq = 0;
    int pos = 0;
    for (size_t i = 0; i < len; i++) {
        uint8_t s1 = data[i] & 0x0f;
        uint8_t s2 = data[i] >> 4;
        freq += s1 * (uint32_t)pow(10, pos++);
        freq += s2 * (uint32_t)pow(10, pos++);
    }
    return freq;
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
    for (int i = 0; i < (int)CIV_BANDS_COUNT - 1; i++)
        if (freq >= civ_bands[i].freq_from && freq <= civ_bands[i].freq_to) return i;
    return 0;
}
// Log freq/mode/filter — debounced to 500ms to suppress rapid successive updates
// (e.g. freq packet followed immediately by mode packet on startup).
static void format_freq(uint32_t freq, char* buf, size_t buf_size) {
    // Format as dotted thousands, right-aligned in 10 chars e.g. "21.074.050"
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%u", freq);
    size_t len = strlen(tmp);
    size_t out = 0;
    // Insert dots every 3 digits from the right
    char dotted[32] = {0};
    int mod = len % 3;
    for (size_t i = 0; i < len; i++) {
        if (i > 0 && (int)(i - mod) % 3 == 0) dotted[out++] = '.';
        dotted[out++] = tmp[i];
    }
    dotted[out] = '\0';
    // Right-align in 14 characters (fits up to 10 GHz: "10.000.000.000")
    snprintf(buf, buf_size, "%14s", dotted);
}

static void do_print_freqmode(const civ_control_t* civ);

void civ_control_print_freqmode(void) {
    do_print_freqmode(&g_civ_control);
}
    if (civ->freq == g_last_printed_freq &&
        civ->operating_mode_idx == g_last_printed_mode_idx &&
        civ->filter_idx == g_last_printed_filter_idx &&
        civ->data_mode == g_last_printed_data_mode)
        return;
    g_last_printed_freq = civ->freq;
    g_last_printed_mode_idx = civ->operating_mode_idx;
    g_last_printed_filter_idx = civ->filter_idx;
    g_last_printed_data_mode = civ->data_mode;
    char freq_str[16];
    format_freq(civ->freq, freq_str, sizeof(freq_str));
    char filter_str[12];
    if (civ->data_mode > 0)
        snprintf(filter_str, sizeof(filter_str), "DATA %d", civ->data_mode & 0x0f);
    else
        snprintf(filter_str, sizeof(filter_str), "FIL  %d",
            civ_filters[civ->filter_idx].code);  // code is 1/2/3
    log_print("freq: %s Hz  mode: %-6s  filter: %s",
        freq_str,
        civ_operating_modes[civ->operating_mode_idx].name,
        filter_str);
}

// Schedule a freq/mode/filter log. Any further changes within 200ms will
// update the pending state. The loop flushes it after the quiet period.
static void log_freqmode(const civ_control_t* civ) {
    if (civ->waiting_for_full_state)
        return;
    if (civ->freq == 0)
        return;
    g_pending_freq = civ->freq;
    g_pending_mode_idx = civ->operating_mode_idx;
    g_pending_filter_idx = civ->filter_idx;
    clock_gettime(CLOCK_MONOTONIC, &g_pending_at);
    g_freqmode_pending = true;
}

// Called from the loop — flush pending state if 200ms has elapsed.
static void flush_freqmode_log(civ_control_t* civ) {
    if (!g_freqmode_pending) return;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long ms = (now.tv_sec - g_pending_at.tv_sec) * 1000 +
              (now.tv_nsec - g_pending_at.tv_nsec) / 1000000;
    if (ms < 200) return;
    g_freqmode_pending = false;
    // Use current live state (may have advanced beyond what was pending)
    do_print_freqmode(civ);
}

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
    // Guard against sending after serial stream has been torn down
    if (!civ->stream->common.pkt0) {
        log_debug("send_cmd: %s dropped — serial stream not ready", cmd->name);
        return -1;
    }
    cmd->pending = true;
    cmd->sent_at = time(NULL);
    return serial_stream_send(civ->stream, cmd->cmd, cmd->cmd_len);
}
// Returns the radio CI-V address to use in outgoing packets.
// Uses auto-detected address if available, falls back to args_civ_address.
static uint8_t civ_addr(void) {
    civ_control_t* civ = &g_civ_control;
    return civ->radio_address ? civ->radio_address : args_civ_address;
}
static void civ_control_query_state(void) {
    // Set waiting_for_full_state so we don't log until both freq AND mode arrive.
    g_civ_control.waiting_for_full_state = true;
    uint8_t addr = civ_addr();
    uint8_t q_freq[] = {0xFE, 0xFE, addr, 0xE0, 0x03, 0xFD};
    init_cmd(&cmd_query, "queryFreq", q_freq, sizeof(q_freq));
    send_cmd(&cmd_query);
    uint8_t q_mode[] = {0xFE, 0xFE, addr, 0xE0, 0x04, 0xFD};
    init_cmd(&cmd_query, "queryMode", q_mode, sizeof(q_mode));
    send_cmd(&cmd_query);
    uint8_t q_ptt[] = {0xFE, 0xFE, addr, 0xE0, 0x1C, 0x00, 0xFD};
    init_cmd(&cmd_query, "queryPTT", q_ptt, sizeof(q_ptt));
    send_cmd(&cmd_query);
    uint8_t q_data[] = {0xFE, 0xFE, addr, 0xE0, 0x1A, 0x06, 0xFD};
    init_cmd(&cmd_query, "queryDataMode", q_data, sizeof(q_data));
    send_cmd(&cmd_query);
    uint8_t q_ts[] = {0xFE, 0xFE, addr, 0xE0, 0x10, 0xFD};
    init_cmd(&cmd_query, "queryTS", q_ts, sizeof(q_ts));
    send_cmd(&cmd_query);
}

// Queries things that aren't broadcast by transceive but change with mode.
// Called whenever a mode broadcast (0x01) is received.
// Extend this list as needed for other non-broadcast state we care about.
static void query_on_mode_change(void) {
    uint8_t addr = civ_addr();
    // Data mode (D1/D2/D3) — not broadcast, changes with mode
    uint8_t q_data[] = {0xFE, 0xFE, addr, 0xE0, 0x1A, 0x06, 0xFD};
    init_cmd(&cmd_query, "queryDataMode", q_data, sizeof(q_data));
    send_cmd(&cmd_query);
}

//=============================================================================
// POWER ON/OFF (CI-V command 0x18)
//=============================================================================
int civ_control_power_on(void) {
    civ_control_t* civ = &g_civ_control;
    const char* name = g_control_stream.device_name[0] ? g_control_stream.device_name : "rig";

    if (civ->standby_wait) {
        // Address not yet known — send broadcast ID query to provoke a response,
        // then the power-on will fire from civ_control_decode() on address detect.
        log_print("CI-V: probing for rig address before power-on...");
        civ->power_cmd = 1;
        civ->power_cmd_sent = false;
        uint8_t q[] = {0xFE, 0xFE, 0x00, 0xE0, 0x19, 0x00, 0xFD};
        serial_stream_send(&g_serial_stream, q, sizeof(q));
        return 0;
    }

    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x18, 0x01, 0xFD};
    init_cmd(&cmd_set_power, "powerOn", packet, sizeof(packet));
    log_print("CI-V: sending power-on to %s (0x%02x)", name, civ_addr());
    civ->power_on_pending = true;
    civ->freq = 0;  // reset so we know when rig has responded
    return send_cmd(&cmd_set_power);
}
int civ_control_power_off(void) {
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x18, 0x00, 0xFD};
    init_cmd(&cmd_set_power, "powerOff", packet, sizeof(packet));
    const char* name = g_control_stream.device_name[0] ? g_control_stream.device_name : "rig";
    log_print("CI-V: sending power-off/standby to %s (0x%02x)", name, civ_addr());
    g_civ_control.power_off_sent = true;
    return send_cmd(&cmd_set_power);
}
//=============================================================================
// CONTROL FUNCTIONS
//=============================================================================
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
    uint8_t b = civ->tune ? 0x02 : 0x01;  // 0x01=start, 0x02=stop
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1C, 0x01, b, 0xFD};
    init_cmd(&cmd_set_tune, "setTune", packet, sizeof(packet));
    if (!civ->tune) civ->tune_timeout_at = time(NULL) + TUNE_TIMEOUT_SEC;
    return send_cmd(&cmd_set_tune);
}
int civ_control_set_pwr(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x0A,
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_pwr, "setPwr", packet, sizeof(packet));
    return send_cmd(&cmd_set_pwr);
}
int civ_control_inc_pwr(void) {
    if (g_civ_control.pwr_percent < 100) return civ_control_set_pwr(g_civ_control.pwr_percent + 1);
    return 0;
}
int civ_control_dec_pwr(void) {
    if (g_civ_control.pwr_percent > 0) return civ_control_set_pwr(g_civ_control.pwr_percent - 1);
    return 0;
}
int civ_control_set_rf_gain(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x02,
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_rf_gain, "setRFGain", packet, sizeof(packet));
    return send_cmd(&cmd_set_rf_gain);
}
int civ_control_inc_rf_gain(void) {
    if (g_civ_control.rf_gain_percent < 100) return civ_control_set_rf_gain(g_civ_control.rf_gain_percent + 1);
    return 0;
}
int civ_control_dec_rf_gain(void) {
    if (g_civ_control.rf_gain_percent > 0) return civ_control_set_rf_gain(g_civ_control.rf_gain_percent - 1);
    return 0;
}
static int civ_control_set_sql(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x03,
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_sql, "setSQL", packet, sizeof(packet));
    return send_cmd(&cmd_set_sql);
}
int civ_control_inc_sql(void) {
    if (g_civ_control.sql_percent < 100) return civ_control_set_sql(g_civ_control.sql_percent + 1);
    return 0;
}
int civ_control_dec_sql(void) {
    if (g_civ_control.sql_percent > 0) return civ_control_set_sql(g_civ_control.sql_percent - 1);
    return 0;
}
static int civ_control_set_nr(int percent) {
    civ_control_t* civ = &g_civ_control;
    if (!civ->nr_enabled) civ_control_toggle_nr();
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x14, 0x06,
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_nr, "setNR", packet, sizeof(packet));
    return send_cmd(&cmd_set_nr);
}
int civ_control_inc_nr(void) {
    if (g_civ_control.nr_percent < 100) return civ_control_set_nr(g_civ_control.nr_percent + 1);
    return 0;
}
int civ_control_dec_nr(void) {
    if (g_civ_control.nr_percent > 0) return civ_control_set_nr(g_civ_control.nr_percent - 1);
    return 0;
}
int civ_control_toggle_nr(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = civ->nr_enabled ? 0 : 1;
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x40, b, 0xFD};
    init_cmd(&cmd_set_nr_enabled, "setNREnabled", packet, sizeof(packet));
    return send_cmd(&cmd_set_nr_enabled);
}
int civ_control_set_main_vfo_freq(uint32_t freq) {
    uint8_t bcd[5];
    encode_freq_data(freq, bcd);
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x25, 0x00,
                        bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
    init_cmd(&cmd_set_main_freq, "setMainFreq", packet, sizeof(packet));
    return send_cmd(&cmd_set_main_freq);
}
int civ_control_set_sub_vfo_freq(uint32_t freq) {
    uint8_t bcd[5];
    encode_freq_data(freq, bcd);
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x25, 0x01,
                        bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
    init_cmd(&cmd_set_sub_freq, "setSubFreq", packet, sizeof(packet));
    return send_cmd(&cmd_set_sub_freq);
}
int civ_control_inc_freq(void) {
    if (g_civ_control.freq == 0) { log_error("freq not yet known, ignoring"); return -1; }
    return civ_control_set_main_vfo_freq(g_civ_control.freq + g_civ_control.ts);
}
int civ_control_dec_freq(void) {
    if (g_civ_control.freq == 0) { log_error("freq not yet known, ignoring"); return -1; }
    return civ_control_set_main_vfo_freq(g_civ_control.freq - g_civ_control.ts);
}
static int civ_control_set_operating_mode_and_filter(uint8_t mode_code, uint8_t filter_code) {
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x06, mode_code, filter_code, 0xFD};
    init_cmd(&cmd_set_mode, "setMode", packet, sizeof(packet));
    return send_cmd(&cmd_set_mode);
}
int civ_control_inc_operating_mode(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->operating_mode_idx + 1;
    if (idx >= (int)CIV_OPERATING_MODES_COUNT) idx = 0;
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[idx].code, civ_filters[civ->filter_idx].code);
}
int civ_control_dec_operating_mode(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->operating_mode_idx - 1;
    if (idx < 0) idx = CIV_OPERATING_MODES_COUNT - 1;
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[idx].code, civ_filters[civ->filter_idx].code);
}
int civ_control_inc_filter(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->filter_idx + 1;
    if (idx >= (int)CIV_FILTERS_COUNT) idx = 0;
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[civ->operating_mode_idx].code, civ_filters[idx].code);
}
int civ_control_dec_filter(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->filter_idx - 1;
    if (idx < 0) idx = CIV_FILTERS_COUNT - 1;
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[civ->operating_mode_idx].code, civ_filters[idx].code);
}
int civ_control_toggle_data_mode(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = civ->data_mode ? 0 : 1;
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x1A, 0x06, b, b, 0xFD};
    init_cmd(&cmd_set_data_mode, "setDataMode", packet, sizeof(packet));
    return send_cmd(&cmd_set_data_mode);
}
int civ_control_inc_band(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->band_idx + 1;
    if (idx >= (int)CIV_BANDS_COUNT) idx = 0;
    uint32_t freq = civ_bands[idx].freq;
    if (freq == 0) freq = (civ_bands[idx].freq_from + civ_bands[idx].freq_to) / 2;
    return civ_control_set_main_vfo_freq(freq);
}
int civ_control_dec_band(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->band_idx - 1;
    if (idx < 0) idx = CIV_BANDS_COUNT - 1;
    uint32_t freq = civ_bands[idx].freq;
    if (freq == 0) freq = civ_bands[idx].freq_from;
    return civ_control_set_main_vfo_freq(freq);
}
int civ_control_toggle_preamp(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = (civ->preamp + 1) % 3;
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x02, b, 0xFD};
    init_cmd(&cmd_set_preamp, "setPreamp", packet, sizeof(packet));
    return send_cmd(&cmd_set_preamp);
}
int civ_control_toggle_agc(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = civ->agc + 1;
    if (b > 3) b = 1;
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x16, 0x12, b, 0xFD};
    init_cmd(&cmd_set_agc, "setAGC", packet, sizeof(packet));
    return send_cmd(&cmd_set_agc);
}
static int civ_control_set_ts(uint8_t ts_value) {
    uint8_t addr = civ_addr();
    uint8_t packet[] = {0xFE, 0xFE, addr, 0xE0, 0x10, ts_value, 0xFD};
    init_cmd(&cmd_set_ts, "setTS", packet, sizeof(packet));
    g_civ_control.ts_value_requested = ts_value;
    int r = send_cmd(&cmd_set_ts);
    // Query back — rig may not broadcast TS changes via transceive.
    // Response lets us detect if the rig rejected the value (NAK or no change).
    uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x10, 0xFD};
    init_cmd(&cmd_query, "queryTS", q, sizeof(q));
    send_cmd(&cmd_query);
    return r;
}

int civ_control_inc_ts(void) {
    uint8_t next = g_civ_control.ts_value + 1;
    if (next > CIV_TS_MAX) next = 0;
    return civ_control_set_ts(next);
}

int civ_control_dec_ts(void) {
    uint8_t prev = (g_civ_control.ts_value == 0) ? CIV_TS_MAX : g_civ_control.ts_value - 1;
    return civ_control_set_ts(prev);
}
int civ_control_set_vfo(uint8_t vfo) {
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x07, vfo, 0xFD};
    init_cmd(&cmd_set_vfo, "setVFO", packet, sizeof(packet));
    return send_cmd(&cmd_set_vfo);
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
        default:                   b = 0x10; break;
    }
    uint8_t packet[] = {0xFE, 0xFE, civ_addr(), 0xE0, 0x0F, b, 0xFD};
    init_cmd(&cmd_set_split, "setSplit", packet, sizeof(packet));
    return send_cmd(&cmd_set_split);
}
int civ_control_toggle_split(void) {
    civ_control_t* civ = &g_civ_control;
    int mode;
    switch (civ->split_mode) {
        case SPLIT_MODE_OFF:       mode = SPLIT_MODE_ON;        break;
        case SPLIT_MODE_ON:        mode = SPLIT_MODE_DUP_MINUS; break;
        case SPLIT_MODE_DUP_MINUS: mode = SPLIT_MODE_DUP_PLUS;  break;
        default:                   mode = SPLIT_MODE_OFF;        break;
    }
    return civ_control_set_split(mode);
}
//=============================================================================
// DECODE
//=============================================================================
bool civ_control_decode(const uint8_t* data, size_t len) {
    if (len < 6) return true;
    if (data[0] != 0xFE || data[1] != 0xFE) return true;
    if (data[len - 1] != 0xFD) return true;
    // data[2] = destination, data[3] = source (radio CI-V address)
    uint8_t src = data[3];
    civ_control_t* civ = &g_civ_control;
    // Auto-detect radio address from first packet — skip broadcast (0x00) and
    // controller address (0xE0). Only do this if user didn't explicitly set -c.
    if (civ->radio_address == 0 &&
        src != 0x00 && src != 0xE0 &&
        args_civ_address == 0x00) {
        civ->radio_address = src;
        civ->standby_wait = false;  // rig is alive, clear standby state
        log_print("CI-V: auto-detected radio address 0x%02x", src);
        // If we're in power command mode, send it now that we have the address.
        // Skip the normal query_state since we're about to disconnect anyway.
        if (civ->power_cmd != 0) {
            civ->standby_wait = false;  // clear before power_on so it takes the normal path
            if (civ->power_cmd > 0)
                civ_control_power_on();
            else
                civ_control_power_off();
            civ->power_cmd_sent = true;
            int cmd_was = civ->power_cmd;
            civ->power_cmd = 0;  // clear so subsequent packets don't re-trigger
            // For power-on, continue with normal state query so the session
            // initializes fully. For power-off we'll be disconnecting shortly.
            if (cmd_was > 0)
                civ_control_query_state();
        } else {
            civ_control_query_state();
        }
    }
    uint8_t cmd = data[4];
    const uint8_t* payload = data + 5;
    size_t payload_len = len - 6;
    pthread_mutex_lock(&civ->mutex);
    switch (cmd) {
        case 0x00:
        case 0x03:
            if (payload_len >= 5) {
                uint32_t new_freq = decode_freq_data(payload, 5);
                civ->band_idx = find_band_idx(new_freq);
                civ->last_vfo_freq_received_at = time(NULL);
                if (new_freq > 0 && new_freq != civ->freq) {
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
                if (payload_len >= 2)
                    new_filter_idx = find_filter_idx(payload[1]);
                else if (payload[1] != 0x00)
                    new_filter_idx = find_filter_idx(payload[1]);
                bool changed = (new_mode_idx != civ->operating_mode_idx ||
                                new_filter_idx != civ->filter_idx);
                civ->operating_mode_idx = new_mode_idx;
                civ->filter_idx = new_filter_idx;
                if (cmd == 0x04 || cmd == 0x06)
                    civ->waiting_for_full_state = false;
                if (cmd == 0x01)
                    if (!civ->waiting_for_full_state)
                        query_on_mode_change();
                if (changed && civ->freq > 0)
                    log_freqmode(civ);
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
                    9000, 10000, 12500, 20000, 25000, 50000, 100000,
                    // Extended steps — probed, not all rigs support these
                    200000, 500000, 1000000, 2500000, 5000000, 10000000
                };
                uint8_t new_ts_value = payload[0];
                // Rig rejected our requested value — it returned the old one.
                // Skip over it and try the next step in the same direction.
                if (civ->ts_value_requested != 0xFF &&
                    new_ts_value != civ->ts_value_requested) {
                    log_debug("civ: TS %u rejected by rig, skipping", civ->ts_value_requested);
                    uint8_t skip;
                    if (civ->ts_value_requested > new_ts_value) {
                        // Was going up — try next higher
                        skip = civ->ts_value_requested + 1;
                        if (skip > CIV_TS_MAX) skip = 0;
                    } else {
                        // Was going down — try next lower
                        skip = (civ->ts_value_requested == 0) ? CIV_TS_MAX : civ->ts_value_requested - 1;
                    }
                    civ->ts_value_requested = 0xFF;  // clear before retry
                    pthread_mutex_unlock(&civ->mutex);
                    civ_control_set_ts(skip);
                    pthread_mutex_lock(&civ->mutex);
                    break;
                }
                civ->ts_value_requested = 0xFF;  // clear — response matched
                if (new_ts_value < sizeof(ts_hz) / sizeof(ts_hz[0])) {
                    uint32_t new_ts = ts_hz[new_ts_value];
                    if (new_ts != civ->ts)
                        log_print("TS step changed from %u Hz to %u Hz", civ->ts, new_ts);
                    civ->ts = new_ts;
                }
                civ->ts_value = new_ts_value;
            }
            break;
        case 0x14:
            if (payload_len >= 3) {
                uint16_t v = ((uint16_t)payload[1] << 8) | payload[2];
                int pct = (int)((v / (double)0x0255) * 100.0);
                switch (payload[0]) {
                    case 0x02: civ->rf_gain_percent = pct; break;
                    case 0x03: civ->sql_percent     = pct; break;
                    case 0x06: civ->nr_percent      = pct; break;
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
                    case 0x02: civ->preamp     = payload[1]; break;
                    case 0x12: civ->agc        = payload[1]; break;
                    case 0x40: civ->nr_enabled = (payload[1] != 0); break;
                }
            }
            break;
        case 0x1A:
            if (payload_len >= 2 && payload[0] == 0x06) {
                int new_data_mode = payload[1] & 0x0f;
                civ->waiting_for_full_state = false;
                if (new_data_mode != civ->data_mode) {
                    civ->data_mode = new_data_mode;
                    log_freqmode(civ);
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
                        break;
                    case 0x01:
                        civ->tune = (payload[1] != 0);
                        if (!civ->tune) civ->tune_timeout_at = 0;
                        log_debug("civ: tune=%d tune_timeout_at=%ld", civ->tune, civ->tune_timeout_at);
                        break;
                }
            }
            break;
        case 0x25:
            if (payload_len >= 6) {
                uint32_t freq = decode_freq_data(payload + 1, 5);
                if (payload[0] == 0x00) {
                    bool changed = (freq != civ->freq && freq > 0);
                    civ->freq = freq;
                    civ->band_idx = find_band_idx(freq);
                    civ->last_vfo_freq_received_at = time(NULL);
                    if (changed)
                        log_freqmode(civ);
                } else if (payload[0] == 0x01) {
                    civ->sub_freq = freq;
                }
            }
            break;
        case 0xfb:
            log_debug("civ: OK ack");
            break;
        default:
            log_debug("civ: unhandled cmd=0x%02x payload_len=%zu", cmd, payload_len);
            break;
    }
    pthread_mutex_unlock(&civ->mutex);
    return true;
}
//=============================================================================
// MAIN LOOP
//=============================================================================
static void* civ_control_loop(void* arg) {
    civ_control_t* civ = (civ_control_t*)arg;
    time_t last_tune_poll = 0;
    time_t last_status_print = 0;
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
            log_debug("civ: tune timeout fired, tune=%d — forcing tune off", civ->tune);
            if (civ->tune) {
                log_print("Tune timeout, assuming done");
                civ->tune = false;
            }
        }
        // Poll tune state every 2s while tuning
        if (civ->tune && now - last_tune_poll >= 2) {
            last_tune_poll = now;
            uint8_t addr = civ->radio_address ? civ->radio_address : args_civ_address;
            uint8_t q[] = {0xFE, 0xFE, addr, 0xE0, 0x1C, 0x01, 0xFD};
            init_cmd(&cmd_query, "queryTune", q, sizeof(q));
            send_cmd(&cmd_query);
        }
        // After power-on, rig takes time to boot — retry query_state every 5s
        // until freq is known. Stops as soon as freq > 0.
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
        flush_freqmode_log(civ);

        // Periodic status print every 30s when connected and freq known
        if (!civ->standby_wait && civ->freq > 0 && now - last_status_print >= 30) {
            last_status_print = now;
            do_print_freqmode(civ);
        }
        usleep(100000);  // 100ms — needed for timely freqmode flush
    }
    return NULL;
}
//=============================================================================
// INIT / DEINIT
//=============================================================================
int civ_control_init(serial_stream_t* stream) {
    civ_control_t* civ = &g_civ_control;
    memset(civ, 0, sizeof(civ_control_t));
    civ->stream = stream;
    civ->ts = 1000;
    civ->ts_value_requested = 0xFF;
    pthread_mutex_init(&civ->mutex, NULL);
    civ->stop_requested = false;
    civ->running = true;

    // Set power command mode from args before starting
    if (args_power_on)
        civ->power_cmd = 1;
    else if (args_power_off)
        civ->power_cmd = -1;

    // If user explicitly specified a CI-V address, use it directly
    if (args_civ_address != 0x00) {
        civ->radio_address = args_civ_address;
        log_print("CI-V control initialized (radio address 0x%02x, user-specified)", civ->radio_address);
        // If power command mode and address already known, send immediately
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
        // Query / power command will be triggered when first packet arrives
    }
    if (pthread_create(&civ->thread, NULL, civ_control_loop, civ) != 0) {
        log_error("failed to create civ control thread");
        return -1;
    }
    return 0;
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
