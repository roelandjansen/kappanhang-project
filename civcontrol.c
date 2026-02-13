#include "civcontrol.h"
#include "serial_stream.h"
#include "status_log.h"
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
    {"LSB", 0x00},
    {"USB", 0x01},
    {"AM", 0x02},
    {"CW", 0x03},
    {"RTTY", 0x04},
    {"FM", 0x05},
    {"WFM", 0x06},
    {"CW-R", 0x07},
    {"RTTY-R", 0x08},
    {"DV", 0x17}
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
    {1800000, 1999999, 0},
    {3400000, 4099999, 0},
    {6900000, 7499999, 0},
    {9900000, 10499999, 0},
    {13900000, 14499999, 0},
    {17900000, 18499999, 0},
    {20900000, 21499999, 0},
    {24400000, 25099999, 0},
    {28000000, 29999999, 0},
    {50000000, 54000000, 0},
    {74800000, 107999999, 0},
    {108000000, 136999999, 0},
    {144000000, 148000000, 0},
    {420000000, 450000000, 0},
    {0, 0, 0}
};
#define CIV_BANDS_COUNT (sizeof(civ_bands) / sizeof(civ_bands[0]))

// Command storage (static to avoid stack issues)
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

// Forward declarations
static int send_cmd(civ_cmd_t* cmd);
static void init_cmd(civ_cmd_t* cmd, const char* name, const uint8_t* data, size_t len);

// Get a single digit from a number at position
static uint8_t get_digit(uint32_t value, int position) {
    for (int i = 0; i < position; i++) {
        value /= 10;
    }
    return value % 10;
}

// Encode frequency to BCD format
static void encode_freq_data(uint32_t freq, uint8_t output[5]) {
    for (int i = 0; i < 5; i++) {
        uint8_t d0 = get_digit(freq, i * 2);
        uint8_t d1 = get_digit(freq, i * 2 + 1);
        output[i] = (d1 << 4) | d0;
    }
}

// Decode frequency from BCD format
static uint32_t __attribute__((unused)) decode_freq_data(const uint8_t* data, size_t len) {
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

// Initialize a command
static void init_cmd(civ_cmd_t* cmd, const char* name, const uint8_t* data, size_t len) {
    memset(cmd, 0, sizeof(civ_cmd_t));
    strncpy(cmd->name, name, sizeof(cmd->name) - 1);
    if (len > sizeof(cmd->cmd)) {
        len = sizeof(cmd->cmd);
    }
    memcpy(cmd->cmd, data, len);
    cmd->cmd_len = len;
}

// Send a command
static int send_cmd(civ_cmd_t* cmd) {
    civ_control_t* civ = &g_civ_control;
    
    if (!civ->stream) {
        return -1;
    }
    
    cmd->pending = true;
    cmd->sent_at = time(NULL);
    
    return serial_stream_send(civ->stream, cmd->cmd, cmd->cmd_len);
}

//=============================================================================
// CONTROL FUNCTIONS
//=============================================================================

int civ_control_set_ptt(bool enable) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = enable ? 1 : 0;
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x1C, 0x00, b, 0xFD};
    init_cmd(&cmd_set_ptt, "setPTT", packet, sizeof(packet));
    
    if (enable) {
        civ->ptt_timeout_at = time(NULL) + PTT_TIMEOUT_SEC;
    }
    
    return send_cmd(&cmd_set_ptt);
}

int civ_control_toggle_tune(void) {
    civ_control_t* civ = &g_civ_control;
    
    if (civ->ptt) {
        return 0;  // Can't tune while PTT is on
    }
    
    uint8_t b = civ->tune ? 1 : 2;
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x1C, 0x01, b, 0xFD};
    init_cmd(&cmd_set_tune, "setTune", packet, sizeof(packet));
    
    if (!civ->tune) {
        civ->tune_timeout_at = time(NULL) + TUNE_TIMEOUT_SEC;
    }
    
    return send_cmd(&cmd_set_tune);
}

int civ_control_set_pwr(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x14, 0x0A, 
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_pwr, "setPwr", packet, sizeof(packet));
    return send_cmd(&cmd_set_pwr);
}

int civ_control_inc_pwr(void) {
    if (g_civ_control.pwr_percent < 100) {
        return civ_control_set_pwr(g_civ_control.pwr_percent + 1);
    }
    return 0;
}

int civ_control_dec_pwr(void) {
    if (g_civ_control.pwr_percent > 0) {
        return civ_control_set_pwr(g_civ_control.pwr_percent - 1);
    }
    return 0;
}

int civ_control_set_rf_gain(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x14, 0x02,
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_rf_gain, "setRFGain", packet, sizeof(packet));
    return send_cmd(&cmd_set_rf_gain);
}

int civ_control_inc_rf_gain(void) {
    if (g_civ_control.rf_gain_percent < 100) {
        return civ_control_set_rf_gain(g_civ_control.rf_gain_percent + 1);
    }
    return 0;
}

int civ_control_dec_rf_gain(void) {
    if (g_civ_control.rf_gain_percent > 0) {
        return civ_control_set_rf_gain(g_civ_control.rf_gain_percent - 1);
    }
    return 0;
}

static int civ_control_set_sql(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x14, 0x03,
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_sql, "setSQL", packet, sizeof(packet));
    return send_cmd(&cmd_set_sql);
}

int civ_control_inc_sql(void) {
    if (g_civ_control.sql_percent < 100) {
        return civ_control_set_sql(g_civ_control.sql_percent + 1);
    }
    return 0;
}

int civ_control_dec_sql(void) {
    if (g_civ_control.sql_percent > 0) {
        return civ_control_set_sql(g_civ_control.sql_percent - 1);
    }
    return 0;
}

static int civ_control_set_nr(int percent) {
    civ_control_t* civ = &g_civ_control;
    
    if (!civ->nr_enabled) {
        civ_control_toggle_nr();
    }
    
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x14, 0x06,
                        (uint8_t)(v >> 8), (uint8_t)(v & 0xFF), 0xFD};
    init_cmd(&cmd_set_nr, "setNR", packet, sizeof(packet));
    return send_cmd(&cmd_set_nr);
}

int civ_control_inc_nr(void) {
    if (g_civ_control.nr_percent < 100) {
        return civ_control_set_nr(g_civ_control.nr_percent + 1);
    }
    return 0;
}

int civ_control_dec_nr(void) {
    if (g_civ_control.nr_percent > 0) {
        return civ_control_set_nr(g_civ_control.nr_percent - 1);
    }
    return 0;
}

int civ_control_toggle_nr(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = civ->nr_enabled ? 0 : 1;
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x16, 0x40, b, 0xFD};
    init_cmd(&cmd_set_nr_enabled, "setNREnabled", packet, sizeof(packet));
    return send_cmd(&cmd_set_nr_enabled);
}

int civ_control_set_main_vfo_freq(uint32_t freq) {
    uint8_t bcd[5];
    encode_freq_data(freq, bcd);
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x25, 0x00,
                        bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
    init_cmd(&cmd_set_main_freq, "setMainFreq", packet, sizeof(packet));
    return send_cmd(&cmd_set_main_freq);
}

int civ_control_set_sub_vfo_freq(uint32_t freq) {
    uint8_t bcd[5];
    encode_freq_data(freq, bcd);
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x25, 0x01,
                        bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
    init_cmd(&cmd_set_sub_freq, "setSubFreq", packet, sizeof(packet));
    return send_cmd(&cmd_set_sub_freq);
}

int civ_control_inc_freq(void) {
    return civ_control_set_main_vfo_freq(g_civ_control.freq + g_civ_control.ts);
}

int civ_control_dec_freq(void) {
    return civ_control_set_main_vfo_freq(g_civ_control.freq - g_civ_control.ts);
}

static int civ_control_set_operating_mode_and_filter(uint8_t mode_code, uint8_t filter_code) {
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x06, mode_code, filter_code, 0xFD};
    init_cmd(&cmd_set_mode, "setMode", packet, sizeof(packet));
    return send_cmd(&cmd_set_mode);
}

int civ_control_inc_operating_mode(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->operating_mode_idx + 1;
    if (idx >= (int)CIV_OPERATING_MODES_COUNT) {
        idx = 0;
    }
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[idx].code,
        civ_filters[civ->filter_idx].code);
}

int civ_control_dec_operating_mode(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->operating_mode_idx - 1;
    if (idx < 0) {
        idx = CIV_OPERATING_MODES_COUNT - 1;
    }
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[idx].code,
        civ_filters[civ->filter_idx].code);
}

int civ_control_inc_filter(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->filter_idx + 1;
    if (idx >= (int)CIV_FILTERS_COUNT) {
        idx = 0;
    }
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[civ->operating_mode_idx].code,
        civ_filters[idx].code);
}

int civ_control_dec_filter(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->filter_idx - 1;
    if (idx < 0) {
        idx = CIV_FILTERS_COUNT - 1;
    }
    return civ_control_set_operating_mode_and_filter(
        civ_operating_modes[civ->operating_mode_idx].code,
        civ_filters[idx].code);
}

int civ_control_toggle_data_mode(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = civ->data_mode ? 0 : 1;
    uint8_t f = b;
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x1A, 0x06, b, f, 0xFD};
    init_cmd(&cmd_set_data_mode, "setDataMode", packet, sizeof(packet));
    return send_cmd(&cmd_set_data_mode);
}

int civ_control_inc_band(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->band_idx + 1;
    if (idx >= (int)CIV_BANDS_COUNT) {
        idx = 0;
    }
    
    uint32_t freq = civ_bands[idx].freq;
    if (freq == 0) {
        freq = (civ_bands[idx].freq_from + civ_bands[idx].freq_to) / 2;
    }
    return civ_control_set_main_vfo_freq(freq);
}

int civ_control_dec_band(void) {
    civ_control_t* civ = &g_civ_control;
    int idx = civ->band_idx - 1;
    if (idx < 0) {
        idx = CIV_BANDS_COUNT - 1;
    }
    
    uint32_t freq = civ_bands[idx].freq;
    if (freq == 0) {
        freq = civ_bands[idx].freq_from;
    }
    return civ_control_set_main_vfo_freq(freq);
}

int civ_control_toggle_preamp(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = (civ->preamp + 1) % 3;
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x16, 0x02, b, 0xFD};
    init_cmd(&cmd_set_preamp, "setPreamp", packet, sizeof(packet));
    return send_cmd(&cmd_set_preamp);
}

int civ_control_toggle_agc(void) {
    civ_control_t* civ = &g_civ_control;
    uint8_t b = civ->agc + 1;
    if (b > 3) {
        b = 1;
    }
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x16, 0x12, b, 0xFD};
    init_cmd(&cmd_set_agc, "setAGC", packet, sizeof(packet));
    return send_cmd(&cmd_set_agc);
}

static int civ_control_set_ts(uint8_t ts_value) {
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x10, ts_value, 0xFD};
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
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x07, vfo, 0xFD};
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
        case SPLIT_MODE_ON: b = 0x01; break;
        case SPLIT_MODE_DUP_MINUS: b = 0x11; break;
        case SPLIT_MODE_DUP_PLUS: b = 0x12; break;
        default: b = 0x10; break;
    }
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0, 0x0F, b, 0xFD};
    init_cmd(&cmd_set_split, "setSplit", packet, sizeof(packet));
    return send_cmd(&cmd_set_split);
}

int civ_control_toggle_split(void) {
    civ_control_t* civ = &g_civ_control;
    int mode;
    
    switch (civ->split_mode) {
        case SPLIT_MODE_OFF: mode = SPLIT_MODE_ON; break;
        case SPLIT_MODE_ON: mode = SPLIT_MODE_DUP_MINUS; break;
        case SPLIT_MODE_DUP_MINUS: mode = SPLIT_MODE_DUP_PLUS; break;
        default: mode = SPLIT_MODE_OFF; break;
    }
    
    return civ_control_set_split(mode);
}

//=============================================================================
// DECODE FUNCTIONS
//=============================================================================

bool civ_control_decode(const uint8_t* data, size_t len) {
    if (len < 6 || data[0] != 0xFE || data[1] != 0xFE || data[len-1] != 0xFD) {
        return true;
    }
    
    civ_control_t* civ = &g_civ_control;
    const uint8_t* payload = data + 5;
    size_t payload_len = len - 6;
    
    pthread_mutex_lock(&civ->mutex);
    
    // For now, just accept all packets and update basic state
    // Full decode implementation would go here following the patterns
    // shown in the implementation guide
    
    (void)payload;
    (void)payload_len;
    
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
        
        // Check PTT timeout
        if (civ->ptt && civ->ptt_timeout_at > 0 && now >= civ->ptt_timeout_at) {
            log_print("PTT timeout, releasing");
            civ_control_set_ptt(false);
        }
        
        // Check tune timeout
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
    civ->ts = 1000;  // Default 1kHz
    
    pthread_mutex_init(&civ->mutex, NULL);
    
    civ->stop_requested = false;
    civ->running = true;
    
    if (pthread_create(&civ->thread, NULL, civ_control_loop, civ) != 0) {
        log_error("failed to create civ control thread");
        return -1;
    }
    
    log_print("CI-V control initialized");
    
    return 0;
}

void civ_control_deinit(void) {
    civ_control_t* civ = &g_civ_control;
    
    if (!civ->running) {
        return;
    }
    
    civ->stop_requested = true;
    pthread_join(civ->thread, NULL);
    
    pthread_mutex_destroy(&civ->mutex);
    
    civ->running = false;
    
    log_print("CI-V control deinitialized");
}
