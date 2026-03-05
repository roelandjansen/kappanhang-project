#ifndef KAPPANHANG_CIV_CONTROL_H
#define KAPPANHANG_CIV_CONTROL_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

typedef struct serial_stream serial_stream_t;

#define COMMAND_RETRY_TIMEOUT_MS   500
#define PTT_TIMEOUT_SEC            (3 * 60)
#define TUNE_TIMEOUT_SEC           30

typedef struct {
    const char* name;
    uint8_t     code;
} civ_operating_mode_t;

typedef struct {
    const char* name;
    uint8_t     code;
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
    bool    pending;
    time_t  sent_at;
    char    name[32];
    uint8_t cmd[32];
    size_t  cmd_len;
} civ_cmd_t;

typedef struct civ_control {
    serial_stream_t* stream;
    pthread_t        thread;
    pthread_mutex_t  mutex;
    bool             running;
    bool             stop_requested;

    // Auto-detected or user-specified CI-V address of the radio (0x00 = not yet detected)
    uint8_t radio_address;

    civ_cmd_t* pending_cmds;
    size_t     pending_cmds_count;
    size_t     pending_cmds_capacity;

    //
    // Capability flags (set from device model on connect)
    //
    bool has_sub_rx;             // true for IC-7610, IC-7851, IC-7760

    //
    // VFO state
    //
    uint32_t     freq;
    uint32_t     sub_freq;
    int          band_idx;
    bool         vfo_b_active;
    split_mode_t split_mode;
    bool         dualwatch;
    bool         sub_active;        // true = sub receiver has focus (D1), false = main (D0)
    bool         tracking;          // true = sub follows main with fixed offset
    int32_t      tracking_offset;   // sub_freq - main_freq when tracking enabled

    //
    // Mode / filter
    //
    int  operating_mode_idx;
    int  data_mode;              // 0=off, 1=D1, 2=D2, 3=D3
    int  filter_idx;

    //
    // Sub receiver mode / filter (has_sub_rx models only)
    //
    int  sub_mode_idx;
    int  sub_data_mode;          // 0=off, 1=D1, 2=D2, 3=D3
    int  sub_filter_idx;

    //
    // Tuning step
    //
    uint8_t  ts_value;
    uint32_t ts;

    //
    // PTT / tune
    //
    bool            ptt;
    bool            tune;
    time_t          ptt_timeout_at;
    time_t          tune_timeout_at;
    bool            tune_cycling;         // tune cycle (0x02) actively running
    bool            tune_log_next_reply;  // always log state on next 0x1C 0x01 reply
    bool            tune_cycle_pending;   // fire tune-cycle packet after short delay
    struct timespec tune_cycle_after;     // monotonic time after which to fire it

    //
    // RF controls
    //
    int  pwr_percent;
    int  rf_gain_percent;
    int  sql_percent;
    int  nr_percent;
    bool nr_enabled;
    bool nb_enabled;
    int  preamp;
    int  agc;

    //
    // Receive timestamps (used by status_log)
    //
    time_t last_s_received_at;
    time_t last_ovf_received_at;
    time_t last_swr_received_at;
    time_t last_vfo_freq_received_at;

    //
    // Power command mode: set when --power-on or --power-off is used.
    // After address discovery the command is sent and the flag cleared.
    // main() checks power_cmd_sent to know when to exit cleanly.
    //
    int  power_cmd;          // 1=send power-on, -1=send power-off, 0=none
    bool power_cmd_sent;

    // Set whenever power-off/standby is sent (CLI or hotkey).
    // Used to suppress the audio timeout error that follows normally.
    bool power_off_sent;

    // Set when audio timeout fires without power_off_sent — rig is reachable
    // on the network but not powered on. Only P and q are accepted in this state.
    bool standby_wait;

    // Set by query_state() — each flag is cleared when the corresponding query
    // reply arrives.  Logging is suppressed until all three are cleared.
    bool waiting_freq;
    bool waiting_mode;
    bool waiting_data;
    bool waiting_sub_freq;
    bool waiting_sub_mode;

    // Set after power-on, cleared when freq is known (rig has finished booting)
    bool power_on_pending;

} civ_control_t;

extern civ_control_t g_civ_control;

//
// Init / deinit
//

int  civ_control_init(serial_stream_t* stream);
void civ_control_deinit(void);
bool civ_control_decode(const uint8_t* data, size_t len);
void civ_control_print_freqmode(void);

//
// Power on/off (CI-V 0x18)
//

int civ_control_power_on(void);
int civ_control_power_off(void);

//
// PTT / tune
//

int civ_control_set_ptt(bool enable);
int civ_control_toggle_tune(void);
int civ_control_start_tune_cycle(void);

//
// TX power
//

int civ_control_set_pwr(int percent);
int civ_control_inc_pwr(void);
int civ_control_dec_pwr(void);

//
// RF gain
//

int civ_control_set_rf_gain(int percent);
int civ_control_inc_rf_gain(void);
int civ_control_dec_rf_gain(void);

//
// Squelch
//

int civ_control_inc_sql(void);
int civ_control_dec_sql(void);

//
// Noise reduction
//

int civ_control_inc_nr(void);
int civ_control_dec_nr(void);
int civ_control_toggle_nr(void);
int civ_control_toggle_nb(void);

//
// Frequency
//

int civ_control_set_main_vfo_freq(uint32_t freq);
int civ_control_set_sub_vfo_freq(uint32_t freq);
int civ_control_inc_freq(void);
int civ_control_dec_freq(void);
int civ_control_inc_freq_mhz(void);
int civ_control_dec_freq_mhz(void);

//
// Tuning step
//

int civ_control_inc_ts(void);
int civ_control_dec_ts(void);

//
// Mode / filter
//

int civ_control_inc_operating_mode(void);
int civ_control_dec_operating_mode(void);
int civ_control_inc_filter(void);
int civ_control_dec_filter(void);
int civ_control_toggle_data_mode(void);

//
// Band
//

int civ_control_inc_band(void);
int civ_control_dec_band(void);

//
// Receiver
//

int civ_control_toggle_preamp(void);
int civ_control_toggle_agc(void);

//
// VFO / split
//

int civ_control_set_vfo(uint8_t vfo);
int civ_control_toggle_vfo(void);
int civ_control_set_split(int mode);
int civ_control_toggle_split(void);

//
// Sub receiver (has_sub_rx models: IC-7610, IC-7851, IC-7760)
//

int civ_control_set_sub_mode(int mode_idx);
int civ_control_inc_sub_mode(void);
int civ_control_set_sub_filter(int filter_idx);
int civ_control_inc_sub_filter(void);
int civ_control_exchange_main_sub(void);
int civ_control_toggle_dualwatch(void);

//
// Main/Sub tracking (has_sub_rx models: IC-7610, IC-7851, IC-7760)
//

int civ_control_toggle_tracking(void);
int civ_control_set_sub_equal_to_main(void);
int civ_control_equalize_main_sub(void);

//
// Band table selection (called when device model is known)
//

void civ_control_set_device_model(const char* device_name);

#endif // KAPPANHANG_CIV_CONTROL_H
