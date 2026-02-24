#include "civ_control.h"
#include "serial_stream.h"
#include "status_log.h"
#include "args.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>

// Global instance
civ_control_t g_civ_control = {0};

// Operating modes table
static const civ_operating_mode_t civ_operating_modes[] = {
    {"LSB",    0x00},
    {"USB",    0x01},
    {"AM",     0x02},
    {"CW",     0x03},
    {"RTTY",   0x04},
    {"FM",     0x05},
    {"WFM",    0x06},
    {"CW-R",   0x07},
    {"RTTY-R", 0x08},
    {"DV",     0x17}
};
#define CIV_OPERATING_MODES_COUNT (sizeof(civ_operating_modes) / sizeof(civ_operating_modes[0]))

// Filters table
static const civ_filter_t civ_filters[] = {
    {"FIL1", 0x01},
    {"FIL2", 0x02},
    {"FIL3", 0x03}
};
#define CIV_FILTERS_COUNT (sizeof(civ_filters) / sizeof(civ_filters[0]))

// Bands table
static civ_band_t civ_bands[] = {
    {1800000,   1999999,   0},
    {3400000,   4099999,   0},
    {6900000,   7499999,   0},
    {9900000,   10499999,  0},
    {13900000,  14499999,  0},
    {17900000,  18499999,  0},
    {20900000,  21499999,  0},
    {24400000,  25099999,  0},
    {28000000,  29999999,  0},
    {50000000,  54000000,  0},
    {74800000,  107999999, 0},
    {108000000, 136999999, 0},
    {144000000, 148000000, 0},
    {420000000, 450000000, 0},
    {0, 0, 0}
};
#define CIV_BANDS_COUNT (sizeof(civ_bands) / sizeof(civ_bands[0]))

// Static command storage
static civ_cmd_t cmd_set_ptt;
static civ_cmd_t cmd_set_tune;
static civ_cmd_t cmd_set_pwr;
static civ_cmd_t cmd_set_rf_gain;
static civ_cmd_t cmd_set_sql;
static civ_cmd_t cmd_set_nr;
static civ_cmd_t cmd_set_main_freq;
static civ_cmd_t cmd_set_sub_freq;
static civ_cmd_t cmd_set_mode;
static civ_cmd_t cmd_set_data_mode;
static civ_cmd_t cmd_set_preamp;
static civ_cmd_t cmd_set_agc;
static civ_cmd_t cmd_set_nr_enabled;
static civ_cmd_t cmd_set_ts;
static civ_cmd_t cmd_set_vfo;
static civ_cmd_t cmd_set_split;
static civ_cmd_t cmd_query;

// Forward declarations
static int send_cmd(civ_cmd_t* cmd);
static void init_cmd(civ_cmd_t* cmd, const char* name, const uint8_t* data, size_t len);

// Get a single decimal digit from a number at position
static uint8_t get_digit(uint32_t value, int position) {
    for (int i = 0; i < position; i++) value /= 10;
    return value % 10;
}

// Encode frequency to BCD format (5 bytes, LSB first)
static void encode_freq_data(uint32_t freq, uint8_t output[5]) {
    for (int i = 0; i < 5; i++) {
        uint8_t d0 = get_digit(freq, i * 2);
        uint8_t d1 = get_digit(freq, i * 2 + 1);
        output[i] = (d1 << 4) | d0;
    }
}

// Decode frequency from BCD format (LSB first)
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

// Find operating mode index by code
static int find_mode_idx(uint8_t code) {
    for (int i = 0; i < (int)CIV_OPERATING_MODES_COUNT; i++) {
        if (civ_operating_modes[i].code == code) return i;
    }
    return 0;
}

// Find filter index by code
static int find_filter_idx(uint8_t code) {
    for (int i = 0; i < (int)CIV_FILTERS_COUNT; i++) {
        if (civ_filters[i].code == code) return i;
    }
    return 0;
}

// Find band index by frequency
static int find_band_idx(uint32_t freq) {
    for (int i = 0; i < (int)CIV_BANDS_COUNT - 1; i++) {
        if (freq >= civ_bands[i].freq_from && freq <= civ_bands[i].freq_to) return i;
    }
    return 0;
}

// Initialize a command
static void init_cmd(civ_cmd_t* cmd, const char* name, const uint8_t* data, size_t len) {
    memset(cmd, 0, sizeof(civ_cmd_t));
    strncpy(cmd->name, name, sizeof(cmd->name) - 1);
    if (len > sizeof(cmd->cmd)) len = sizeof(cmd->cmd);
    memcpy(cmd->cmd, data, len);
    cmd->cmd_len = len;
}

// Send a command
static int send_cmd(civ_cmd_t* cmd) {
    civ_control_t* civ = &g_civ_control;
    log_debug("send_cmd: %s stream=%p", cmd->name, (void*)civ->stream);
    if (!civ->stream) return -1;
    cmd->pending = true;
    cmd->sent_at = time(NULL);
    return serial_stream_send(civ->stream, cmd->cmd, cmd->cmd_len);
}

// Query current radio state
static void civ_control_query_state(void) {
    // Query main VFO frequency
    uint8_t q_freq[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x03, 0xFD};
    init_cmd(&cmd_query, "queryFreq", q_freq, sizeof(q_freq));
    send_cmd(&cmd_query);

    // Query mode and filter
    uint8_t q_mode[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x04, 0xFD};
    init_cmd(&cmd_query, "queryMode", q_mode, sizeof(q_mode));
    send_cmd(&cmd_query);

    // Query PTT state
    uint8_t q_ptt[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x1C, 0x00, 0xFD};
    init_cmd(&cmd_query, "queryPTT", q_ptt, sizeof(q_ptt));
    send_cmd(&cmd_query);
}

//=============================================================================
// CONTROL FUNCTIONS
//=============================================================================

int civ_control_set_ptt(bool enable) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = enable ? 1 : 0;
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x1C, 0x00, b, 0xFD};
    init_cmd(&cmd_set_ptt, "setPTT", packet, sizeof(packet));
    if (enable) civ->ptt_timeout_at = time(NULL) + PTT_TIMEOUT_SEC;
    return send_cmd(&cmd_set_ptt);
}

int civ_control_toggle_tune(void) {
    civ_control_t* civ = &g_civ_control;
    if (civ->ptt) return 0;
    uint8_t b = civ->tune ? 1 : 2;
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x1C, 0x01, b, 0xFD};
    init_cmd(&cmd_set_tune, "setTune", packet, sizeof(packet));
    if (!civ->tune) civ->tune_timeout_at = time(NULL) + TUNE_TIMEOUT_SEC;
    return send_cmd(&cmd_set_tune);
}

int civ_control_set_pwr(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x14, 0x0A,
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
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x14, 0x02,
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
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x14, 0x03,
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
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x14, 0x06,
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
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x16, 0x40, b, 0xFD};
    init_cmd(&cmd_set_nr_enabled, "setNREnabled", packet, sizeof(packet));
    return send_cmd(&cmd_set_nr_enabled);
}

int civ_control_set_main_vfo_freq(uint32_t freq) {
    uint8_t bcd[5];
    encode_freq_data(freq, bcd);
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x25, 0x00,
                        bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
    init_cmd(&cmd_set_main_freq, "setMainFreq", packet, sizeof(packet));
    return send_cmd(&cmd_set_main_freq);
}

int civ_control_set_sub_vfo_freq(uint32_t freq) {
    uint8_t bcd[5];
    encode_freq_data(freq, bcd);
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x25, 0x01,
                        bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
    init_cmd(&cmd_set_sub_freq, "setSubFreq", packet, sizeof(packet));
    return send_cmd(&cmd_set_sub_freq);
}

int civ_control_inc_freq(void) {
    if (g_civ_control.freq == 0) {
        log_error("freq not yet known from radio, ignoring");
        return -1;
    }
    return civ_control_set_main_vfo_freq(g_civ_control.freq + g_civ_control.ts);
}

int civ_control_dec_freq(void) {
    if (g_civ_control.freq == 0) {
        log_error("freq not yet known from radio, ignoring");
        return -1;
    }
    return civ_control_set_main_vfo_freq(g_civ_control.freq - g_civ_control.ts);
}

static int civ_control_set_operating_mode_and_filter(uint8_t mode_code, uint8_t filter_code) {
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x06, mode_code, filter_code, 0xFD};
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
    uint8_t f = b;
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x1A, 0x06, b, f, 0xFD};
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
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x16, 0x02, b, 0xFD};
    init_cmd(&cmd_set_preamp, "setPreamp", packet, sizeof(packet));
    return send_cmd(&cmd_set_preamp);
}

int civ_control_toggle_agc(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = civ->agc + 1;
    if (b > 3) b = 1;
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x16, 0x12, b, 0xFD};
    init_cmd(&cmd_set_agc, "setAGC", packet, sizeof(packet));
    return send_cmd(&cmd_set_agc);
}

static int civ_control_set_ts(uint8_t ts_value) {
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x10, ts_value, 0xFD};
    init_cmd(&cmd_set_ts, "setTS", packet, sizeof(packet));
    return send_cmd(&cmd_set_ts);
}

int civ_control_inc_ts(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t val = (civ->ts_value == 13) ? 0 : civ->ts_value + 1;
    return civ_control_set_ts(val);
}

int civ_control_dec_ts(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t val = (civ->ts_value == 0) ? 13 : civ->ts_value - 1;
    return civ_control_set_ts(val);
}

int civ_control_set_vfo(uint8_t vfo) {
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x07, vfo, 0xFD};
    init_cmd(&cmd_set_vfo, "setVFO", packet, sizeof(packet));
    return send_cmd(&cmd_set_vfo);
}

int civ_control_toggle_vfo(void) {
    uint8_t b = g_civ_control.vfo_b_active ? 0 : 1;
    return civ_control_set_vfo(b);
}

int civ_control_set_split(int mode) {
    uint8_t b;
    switch (mode) {
        case SPLIT_MODE_ON:        b = 0x01; break;
        case SPLIT_MODE_DUP_MINUS: b = 0x11; break;
        case SPLIT_MODE_DUP_PLUS:  b = 0x12; break;
        default:                   b = 0x10; break;
    }
    uint8_t packet[] = {0xFE, 0xFE, args_civ_address, 0xE0, 0x0F, b, 0xFD};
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
// DECODE FUNCTIONS
//=============================================================================

bool civ_control_decode(const uint8_t* data, size_t len) {
    // Minimum valid CI-V frame: FE FE dst src cmd FD = 6 bytes
    if (len < 6) return true;
    if (data[0] != 0xFE || data[1] != 0xFE) return true;
    if (data[len - 1] != 0xFD) return true;

    // data[2] = destination (0xE0 = controller, 0x00 = broadcast)
    // data[3] = source (radio CI-V address)
    // data[4] = command
    // data[5..len-2] = payload

    uint8_t cmd = data[4];
    const uint8_t* payload = data + 5;
    size_t payload_len = len - 6;

    civ_control_t* civ = &g_civ_control;

    pthread_mutex_lock(&civ->mutex);

    switch (cmd) {

        // 0x00 / 0x03: Main VFO frequency
        case 0x00:
        case 0x03:
            if (payload_len >= 5) {
                civ->freq = decode_freq_data(payload, 5);
                civ->band_idx = find_band_idx(civ->freq);
                civ->last_vfo_freq_received_at = time(NULL);
                log_debug("civ: freq=%u Hz", civ->freq);
            }
            break;

        // 0x04 / 0x06: Mode and filter
        case 0x04:
        case 0x06:
            if (payload_len >= 2) {
                civ->operating_mode_idx = find_mode_idx(payload[0]);
                civ->filter_idx = find_filter_idx(payload[1]);
                log_debug("civ: mode=%d filter=%d", civ->operating_mode_idx, civ->filter_idx);
            }
            break;

        // 0x0F: Duplex/split
        case 0x0F:
            if (payload_len >= 1) {
                switch (payload[0]) {
                    case 0x00: civ->split_mode = SPLIT_MODE_OFF;       break;
                    case 0x01: civ->split_mode = SPLIT_MODE_ON;        break;
                    case 0x11: civ->split_mode = SPLIT_MODE_DUP_MINUS; break;
                    case 0x12: civ->split_mode = SPLIT_MODE_DUP_PLUS;  break;
                }
                log_debug("civ: split=%d", civ->split_mode);
            }
            break;

        // 0x10: Tuning step
        case 0x10:
            if (payload_len >= 1) {
                civ->ts_value = payload[0];
                log_debug("civ: ts_value=%d", civ->ts_value);
            }
            break;

        // 0x14: Level settings
        case 0x14:
            if (payload_len >= 3) {
                uint16_t v = ((uint16_t)payload[1] << 8) | payload[2];
                int pct = (int)((v / (double)0x0255) * 100.0);
                switch (payload[0]) {
                    case 0x02: civ->rf_gain_percent = pct; log_debug("civ: rf_gain=%d%%", pct); break;
                    case 0x03: civ->sql_percent     = pct; log_debug("civ: sql=%d%%", pct);     break;
                    case 0x06: civ->nr_percent      = pct; log_debug("civ: nr=%d%%", pct);      break;
                    case 0x0A: civ->pwr_percent     = pct; log_debug("civ: pwr=%d%%", pct);     break;
                }
            }
            break;

        // 0x15: Meter readings
        case 0x15:
            if (payload_len >= 1) {
                switch (payload[0]) {
                    case 0x02: civ->last_s_received_at   = time(NULL); break;
                    case 0x12: civ->last_swr_received_at = time(NULL); break;
                    case 0x16: civ->last_ovf_received_at = time(NULL); break;
                }
            }
            break;

        // 0x16: Various settings
        case 0x16:
            if (payload_len >= 2) {
                switch (payload[0]) {
                    case 0x02: civ->preamp     = payload[1]; log_debug("civ: preamp=%d", civ->preamp); break;
                    case 0x12: civ->agc        = payload[1]; log_debug("civ: agc=%d", civ->agc);       break;
                    case 0x40: civ->nr_enabled = (payload[1] != 0);                                     break;
                }
            }
            break;

        // 0x1A: Data mode (subcommand 0x06)
        case 0x1A:
            if (payload_len >= 2 && payload[0] == 0x06) {
                civ->data_mode = (payload[1] != 0);
                log_debug("civ: data_mode=%d", civ->data_mode);
            }
            break;

        // 0x1C: PTT / tune state
        case 0x1C:
            if (payload_len >= 2) {
                switch (payload[0]) {
                    case 0x00:
                        civ->ptt = (payload[1] != 0);
                        if (!civ->ptt) civ->ptt_timeout_at = 0;
                        log_debug("civ: ptt=%d", civ->ptt);
                        break;
                    case 0x01:
                        civ->tune = (payload[1] != 0);
                        if (!civ->tune) civ->tune_timeout_at = 0;
                        log_debug("civ: tune=%d", civ->tune);
                        break;
                }
            }
            break;

        // 0x25: Selected VFO frequency (main=0x00, sub=0x01)
        case 0x25:
            if (payload_len >= 6) {
                uint32_t freq = decode_freq_data(payload + 1, 5);
                if (payload[0] == 0x00) {
                    civ->freq = freq;
                    civ->band_idx = find_band_idx(freq);
                    civ->last_vfo_freq_received_at = time(NULL);
                    log_debug("civ: main_freq=%u Hz", freq);
                } else if (payload[0] == 0x01) {
                    civ->sub_freq = freq;
                    log_debug("civ: sub_freq=%u Hz", freq);
                }
            }
            break;

	// 0xfb: all ok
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

    while (!civ->stop_requested) {
        time_t now = time(NULL);

        // PTT timeout safety
        if (civ->ptt && civ->ptt_timeout_at > 0 && now >= civ->ptt_timeout_at) {
            log_print("PTT timeout, releasing");
            civ_control_set_ptt(false);
        }

        // Tune timeout safety
        if (civ->tune && civ->tune_timeout_at > 0 && now >= civ->tune_timeout_at) {
            log_print("Tune timeout, stopping");
            civ_control_toggle_tune();
        }

        sleep(1);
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
    civ->ts = 1000;  // Default 1 kHz tuning step

    pthread_mutex_init(&civ->mutex, NULL);

    civ->stop_requested = false;
    civ->running = true;

    if (pthread_create(&civ->thread, NULL, civ_control_loop, civ) != 0) {
        log_error("failed to create civ control thread");
        return -1;
    }

    log_print("CI-V control initialized (radio address 0x%02x)", args_civ_address);

    // Query current radio state so we have valid values before any hotkey is pressed
    civ_control_query_state();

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
