#ifndef KAPPANHANG_CIV_CONTROL_H
#define KAPPANHANG_CIV_CONTROL_H
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>
typedef struct serial_stream serial_stream_t;
#define STATUS_POLL_INTERVAL_SEC   1
#define COMMAND_RETRY_TIMEOUT_MS   500
#define PTT_TIMEOUT_SEC            (3 * 60)
#define TUNE_TIMEOUT_SEC           30
typedef struct {
    const char* name;
    uint8_t code;
} civ_operating_mode_t;
typedef struct {
    const char* name;
    uint8_t code;
} civ_filter_t;
typedef struct {
    uint32_t freq_from;
    uint32_t freq_to;
    uint32_t freq;
} civ_band_t;
typedef enum {
    SPLIT_MODE_OFF = 0,
    SPLIT_MODE_ON,
    SPLIT_MODE_DUP_MINUS,
    SPLIT_MODE_DUP_PLUS
} split_mode_t;
typedef struct {
    bool pending;
    time_t sent_at;
    char name[32];
    uint8_t cmd[32];
    size_t cmd_len;
} civ_cmd_t;
typedef struct civ_control {
    serial_stream_t* stream;
    pthread_t thread;
    pthread_mutex_t mutex;
    bool running;
    bool stop_requested;
    // Auto-detected or user-specified CI-V address of the radio
    // 0x00 = not yet detected
    uint8_t radio_address;
    civ_cmd_t* pending_cmds;
    size_t pending_cmds_count;
    size_t pending_cmds_capacity;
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
    int  data_mode;       // 0=off, 1=D1, 2=D2, 3=D3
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
    time_t last_s_received_at;
    time_t last_ovf_received_at;
    time_t last_swr_received_at;
    time_t last_vfo_freq_received_at;
    time_t ptt_timeout_at;
    time_t tune_timeout_at;

    // Power command mode: set when --power-on or --power-off is used.
    // After address discovery, the command is sent and the flag cleared.
    // main() checks civ_power_cmd_sent to know when to exit cleanly.
    int  power_cmd;          // 1 = send power-on, -1 = send power-off, 0 = none
    bool power_cmd_sent;     // set to true after the command has been sent

    // Set whenever power-off/standby is sent (CLI or hotkey).
    // Used to suppress the audio timeout error that follows normally.
    bool power_off_sent;

    // Set when audio timeout fires without power_off_sent — rig is reachable
    // on the network but not powered on. Only P and q are accepted in this state.
    bool standby_wait;
    // Set by query_state() — suppresses logging until both freq AND mode have
    // arrived, preventing the stutter of freq logged with stale mode.
    bool waiting_for_full_state;
    bool power_on_pending;      // set after power-on, cleared when freq known
} civ_control_t;
extern civ_control_t g_civ_control;
int civ_control_init(serial_stream_t* stream);
void civ_control_deinit(void);
bool civ_control_decode(const uint8_t* data, size_t len);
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
// Power on/off (CI-V command 0x18)
// power_on:  FE FE [addr] E0 18 01 FD
// power_off: FE FE [addr] E0 18 00 FD
int civ_control_power_on(void);
int civ_control_power_off(void);
#endif // KAPPANHANG_CIV_CONTROL_H
