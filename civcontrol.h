#ifndef KAPPANHANG_CIVCONTROL_H
#define KAPPANHANG_CIVCONTROL_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

// Forward declaration
typedef struct serial_stream serial_stream_t;

#define CIV_ADDRESS 0x94  // IC-705 default address
#define STATUS_POLL_INTERVAL_SEC 1
#define COMMAND_RETRY_TIMEOUT_MS 500
#define PTT_TIMEOUT_SEC (3 * 60)
#define TUNE_TIMEOUT_SEC 30

// Operating modes
typedef struct {
    const char* name;
    uint8_t code;
} civ_operating_mode_t;

// Filters
typedef struct {
    const char* name;
    uint8_t code;
} civ_filter_t;

// Bands
typedef struct {
    uint32_t freq_from;
    uint32_t freq_to;
    uint32_t freq;  // Last used frequency in this band
} civ_band_t;

// Split mode
typedef enum {
    SPLIT_MODE_OFF = 0,
    SPLIT_MODE_ON,
    SPLIT_MODE_DUP_MINUS,
    SPLIT_MODE_DUP_PLUS
} split_mode_t;

// CI-V command
typedef struct {
    bool pending;
    time_t sent_at;
    char name[32];
    uint8_t cmd[32];
    size_t cmd_len;
} civ_cmd_t;

// CI-V control state
typedef struct civ_control {
    serial_stream_t* stream;
    
    pthread_t thread;
    pthread_mutex_t mutex;
    bool running;
    bool stop_requested;
    
    // Pending commands
    civ_cmd_t* pending_cmds;
    size_t pending_cmds_count;
    size_t pending_cmds_capacity;
    
    // State
    uint32_t freq;
    uint32_t sub_freq;
    bool ptt;
    bool tune;
    int pwr_percent;
    int rf_gain_percent;
    int sql_percent;
    int nr_percent;
    bool nr_enabled;
    int operating_mode_idx;
    bool data_mode;
    int filter_idx;
    int sub_operating_mode_idx;
    bool sub_data_mode;
    int sub_filter_idx;
    int band_idx;
    int preamp;
    int agc;
    uint8_t ts_value;
    uint32_t ts;
    bool vfo_b_active;
    split_mode_t split_mode;
    
    // Timers
    time_t last_s_received_at;
    time_t last_ovf_received_at;
    time_t last_swr_received_at;
    time_t last_vfo_freq_received_at;
    time_t ptt_timeout_at;
    time_t tune_timeout_at;
    
} civ_control_t;

// Global CIV control
extern civ_control_t g_civ_control;

// Initialize
int civ_control_init(serial_stream_t* stream);
void civ_control_deinit(void);

// Decode received CI-V data
bool civ_control_decode(const uint8_t* data, size_t len);

// Control functions (called by hotkeys)
int civ_control_set_ptt(bool enable);
int civ_control_toggle_tune(void);
int civ_control_set_pwr(int percent);
int civ_control_inc_pwr(void);
int civ_control_dec_pwr(void);
int civ_control_set_rf_gain(int percent);
int civ_control_inc_rf_gain(void);
int civ_control_dec_rf_gain(void);
int civ_control_inc_sql(void);
int civ_control_dec_sql(void);
int civ_control_inc_nr(void);
int civ_control_dec_nr(void);
int civ_control_toggle_nr(void);
int civ_control_inc_freq(void);
int civ_control_dec_freq(void);
int civ_control_inc_ts(void);
int civ_control_dec_ts(void);
int civ_control_inc_operating_mode(void);
int civ_control_dec_operating_mode(void);
int civ_control_inc_filter(void);
int civ_control_dec_filter(void);
int civ_control_toggle_data_mode(void);
int civ_control_inc_band(void);
int civ_control_dec_band(void);
int civ_control_toggle_preamp(void);
int civ_control_toggle_agc(void);
int civ_control_toggle_vfo(void);
int civ_control_toggle_split(void);
int civ_control_set_main_vfo_freq(uint32_t freq);
int civ_control_set_sub_vfo_freq(uint32_t freq);
int civ_control_set_vfo(uint8_t vfo);
int civ_control_set_split(int mode);

#endif // KAPPANHANG_CIVCONTROL_H
