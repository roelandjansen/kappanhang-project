#ifndef KAPPANHANG_CIV_CONTROL_H
#define KAPPANHANG_CIV_CONTROL_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

//
// Forward declarations
//

typedef struct serial_stream serial_stream_t;

//
// CI-V control - ICOM transceiver control via CI-V protocol
//

//
// Timing constants
//

#define COMMAND_RETRY_TIMEOUT_MS   500          // Command retry timeout (ms)
#define PTT_TIMEOUT_SEC            (3 * 60)     // PTT timeout (3 minutes)
#define TUNE_TIMEOUT_SEC           30           // Tune timeout (30 seconds)

//
// Operating mode
//

typedef struct {
	const char* name;                       // Mode name (e.g., "LSB", "USB", "CW")
	uint8_t     code;                       // CI-V mode code
} civ_operating_mode_t;

//
// Filter
//

typedef struct {
	const char* name;                       // Filter name (e.g., "FIL1", "FIL2")
	uint8_t     code;                       // CI-V filter code
} civ_filter_t;

//
// Band
//

typedef struct {
	uint32_t freq_from;                     // Band start frequency (Hz)
	uint32_t freq_to;                       // Band end frequency (Hz)
	uint32_t freq;                          // Default frequency (Hz)
} civ_band_t;

//
// Split mode
//

typedef enum {
	SPLIT_MODE_OFF = 0,                     // Split off
	SPLIT_MODE_ON,                          // Split on
	SPLIT_MODE_DUP_MINUS,                   // Duplex minus
	SPLIT_MODE_DUP_PLUS                     // Duplex plus
} split_mode_t;

//
// CI-V command
//

typedef struct {
	char    name[32];                       // Command name (for logging)
	uint8_t cmd[64];                        // CI-V command bytes (longest: CW text, 36)
	size_t  cmd_len;                        // Command length
} civ_cmd_t;

//
// Radio model
//

typedef struct {
	const char*            name;            // Model name (e.g., "IC-7851")
	const civ_operating_mode_t* modes;      // Supported modes
	size_t                 num_modes;       // Number of modes
	const civ_filter_t*    filters;         // Supported filters
	size_t                 num_filters;     // Number of filters
	const civ_band_t*      bands;           // Band table
	size_t                 num_bands;       // Number of bands
	bool                   has_sub;         // Has sub receiver?
	bool                   has_dualwatch;   // Has dual watch?
	bool                   has_tracking;    // Has main/sub tracking?
	bool                   has_tuner;       // Has antenna tuner?
} civ_radio_model_t;

//
// CI-V control state
//

typedef struct civ_control {
	serial_stream_t* stream;                // Serial stream for CI-V commands (RENAMED from serial)
	pthread_t        thread;                // CI-V control thread
	pthread_mutex_t  mutex;                 // Mutex for thread safety
	bool             running;               // Thread running?
	bool             stop_requested;        // Stop requested?

	//
	// CI-V address
	//

	uint8_t          radio_address;         // CI-V address (0x00 = auto-detect)
	uint8_t          last_known_address;    // Last known CI-V address (for recovery)

	//
	// Recovery state
	//

	bool             recovery_pending;      // Recovery attempt in progress?
	time_t           recovery_started_at;   // When recovery attempt started
	int              recovery_attempts;     // Number of recovery attempts made

	//
	// Radio capabilities (from model)
	//

	int  radio_model;                       // Radio model number (705, 7610, 7851, 9700, etc.)
	bool has_sub_rx;                        // Has sub receiver? (IC-7610, 7851, 7760)
	bool has_wfm;                           // Has wide FM mode? (IC-705 only)
	bool has_dv;                            // Has DV mode? (IC-705, IC-9700)

	//
	// VFO state
	//

	uint32_t         freq;                  // Main VFO frequency (Hz)
	uint32_t         sub_freq;              // Sub VFO frequency (Hz)
	int              band_idx;              // Current band index
	bool             vfo_b_active;          // VFO B active?
	split_mode_t     split_mode;            // Split mode
	bool             dualwatch;             // Dual watch enabled?
	bool             sub_active;            // Sub receiver has focus? (D1=true, D0=false)
	bool             tracking;              // Sub follows main with fixed offset?
	int32_t          tracking_offset;       // sub_freq - main_freq when tracking enabled

	//
	// Main receiver mode / filter
	//

	int              operating_mode_idx;    // Operating mode index
	int              data_mode;             // Data mode (0=off, 1=D1, 2=D2, 3=D3)
	int              filter_idx;            // Filter index

	//
	// Sub receiver mode / filter (has_sub_rx models only)
	//

	int              sub_mode_idx;          // Sub receiver mode index
	int              sub_data_mode;         // Sub data mode (0=off, 1=D1, 2=D2, 3=D3)
	int              sub_filter_idx;        // Sub receiver filter index

	//
	// Tuning step
	//

	uint8_t          ts_value;              // Tuning step value
	uint32_t         ts;                    // Tuning step (Hz)

	//
	// PTT / tune
	//

	bool             ptt;                   // PTT active?
	bool             tune;                  // Tuner active?
	time_t           ptt_timeout_at;        // PTT timeout timestamp
	time_t           tune_timeout_at;       // Tuner timeout timestamp
	bool             tune_cycling;          // Tune cycle (0x02) actively running?
	bool             tune_log_next_reply;   // Always log state on next 0x1C 0x01 reply?
	bool             tune_cycle_pending;    // Fire tune-cycle packet after short delay?
	struct timespec  tune_cycle_after;      // Monotonic time after which to fire it
	bool             freq_confirm_pending;  // Fire 0x03 confirm query after rate-limit delay?
	struct timespec  freq_confirm_after;    // Monotonic time after which to fire it

	//
	// RF controls
	//

	int              pwr_percent;           // TX power (%)
	int              rf_gain_percent;       // RF gain (%)
	int              sql_percent;           // Squelch (%)
	bool             nr_enabled;            // Noise reduction enabled?
	bool             nb_enabled;            // Noise blanker enabled?
	int              notch_mode;            // Notch filter mode (0=off, 1=man, 2=auto)
	int              preamp;                // Preamp setting
	int              agc;                   // AGC setting

	//
	// MOD source (for TX audio)
	//

	int              mod_source;            // Current DATA MOD input (0=MIC,1=ACC,2=MIC+ACC,3=USB,4=LAN)
	int              mod_source_saved;      // Original MOD source (restore on exit)
	bool             mod_source_known;      // Have we queried the MOD source?
	bool             mod_source_changed;    // Did we change it? (need to restore)
	bool             mod_source_user_set;   // User explicitly set via hotkey? (skip restore)
	bool             mod_source_restoring;  // Currently restoring? (skip auto-LAN switch)

	//
	// Receive timestamps (used by status_log)
	//

	time_t           last_s_received_at;    // Last S-meter received timestamp
	time_t           last_ovf_received_at;  // Last overflow received timestamp
	time_t           last_swr_received_at;  // Last SWR received timestamp
	time_t           last_vfo_freq_received_at;  // Last VFO frequency received timestamp

	//
	// Power command mode (--power-on / --power-off)
	//

	int              power_cmd;             // 1=send power-on, -1=send power-off, 0=none
	bool             power_cmd_sent;        // Power command sent? (main() checks this to exit)

	//
	// Power-off / standby tracking
	//

	bool             power_off_sent;        // Set when power-off/standby sent (CLI or hotkey)
	bool             standby_wait;          // Set when audio timeout without power_off_sent
	bool             powered_off;           // User switched the rig off: silence is expected, no reconnect

	//
	// Query state tracking
	//

	bool             waiting_freq;          // Waiting for frequency query reply?
	bool             waiting_mode;          // Waiting for mode query reply?
	bool             waiting_data;          // Waiting for data mode query reply?
	bool             waiting_sub_freq;      // Waiting for sub frequency query reply?
	bool             waiting_sub_mode;      // Waiting for sub mode query reply?

	//
	// Power-on pending
	//

	bool             power_on_pending;      // Set after power-on, cleared when freq known

} civ_control_t;

//
// Global CI-V control
//

extern civ_control_t g_civ_control;

//
// Lifecycle functions
//

int  civ_control_init(serial_stream_t* stream);        // Initialize CI-V control
void civ_control_deinit(void);                         // Deinitialize CI-V control
bool civ_control_decode(const uint8_t* data, size_t len);  // Decode CI-V packet
bool civ_control_is_settled(void);                         // True when initial state is fully received
void civ_control_print_freqmode(void);                 // Print current frequency/mode

//
// Power control
//

int civ_control_power_on(void);                        // Send power-on command
int civ_control_power_off(void);                       // Send power-off command
int civ_control_try_recovery(void);                    // Try to recover connection

//
// MOD source (TX audio input)
//

int civ_control_query_mod_source(void);                // Query current MOD source
int civ_control_set_mod_source(int source);            // Set MOD source (0=MIC,1=ACC,2=MIC+ACC,3=USB,4=LAN)
int civ_control_set_mod_source_lan(void);              // Set MOD source to LAN, save original
int civ_control_restore_mod_source(void);              // Restore original MOD source
int civ_control_match_mod_source_prefix(const char *prefix, const char **full_name_out);  // Count mod source prefix matches
int civ_control_set_mod_source_by_name(const char *prefix);  // Set MOD source by name prefix (user-sticky)

//
// PTT / tune
//

int civ_control_set_ptt(bool enable);                  // Set PTT on/off
int civ_control_toggle_tune(void);                     // Toggle antenna tuner
int civ_control_start_tune_cycle(void);                // Start tuner cycle (full tune)

//
// TX power
//

int civ_control_set_pwr(int percent);                  // Set TX power (0-100)
int civ_control_inc_pwr(void);                         // Increment TX power
int civ_control_dec_pwr(void);                         // Decrement TX power

//
// RF gain
//

int civ_control_set_rf_gain(int percent);              // Set RF gain (0-100)
int civ_control_inc_rf_gain(void);                     // Increment RF gain
int civ_control_dec_rf_gain(void);                     // Decrement RF gain

//
// Squelch
//

int civ_control_inc_sql(void);                         // Increment squelch
int civ_control_dec_sql(void);                         // Decrement squelch

//
// Noise reduction / blanker
//

int civ_control_toggle_nr(void);                       // Toggle noise reduction
int civ_control_toggle_nb(void);                       // Toggle noise blanker
int civ_control_set_nr(bool enable);                   // Set noise reduction on/off
int civ_control_set_nb(bool enable);                   // Set noise blanker on/off

//
// Notch filter
//

int  civ_control_set_notch(int mode);                  // Set notch mode (0=off, 1=man, 2=auto)
int  civ_control_match_notch_prefix(const char *prefix, const char **full_name_out);  // Count notch prefix matches
int  civ_control_set_notch_by_name(const char *prefix);  // Set notch mode by name prefix

//
// Frequency control
//

int civ_control_set_main_vfo_freq(uint32_t freq);      // Set main VFO frequency
int civ_control_set_sub_vfo_freq(uint32_t freq);       // Set sub VFO frequency
int civ_control_inc_freq(void);                        // Increment frequency by tuning step
int civ_control_dec_freq(void);                        // Decrement frequency by tuning step
int civ_control_inc_freq_mhz(void);                    // Increment frequency by 1 MHz
int civ_control_dec_freq_mhz(void);                    // Decrement frequency by 1 MHz

//
// Tuning step
//

int civ_control_inc_ts(void);                          // Increment tuning step
int civ_control_dec_ts(void);                          // Decrement tuning step

//
// Operating mode / filter / data mode
//

int civ_control_inc_operating_mode(void);              // Increment operating mode
int civ_control_dec_operating_mode(void);              // Decrement operating mode
int civ_control_match_mode_prefix(const char *prefix, const char **full_name_out); // Count prefix matches
int civ_control_set_operating_mode_by_name(const char *prefix); // Set mode by name prefix
int civ_control_inc_filter(void);                      // Increment filter
int civ_control_dec_filter(void);                      // Decrement filter
int civ_control_toggle_data_mode(void);                // Toggle data mode

//
// Band control
//

int civ_control_inc_band(void);                        // Increment band
int civ_control_dec_band(void);                        // Decrement band

//
// Preamp / AGC
//

int civ_control_toggle_preamp(void);                   // Toggle preamp
int civ_control_toggle_agc(void);                      // Toggle AGC

//
// VFO / split
//

int civ_control_set_vfo(uint8_t vfo);                  // Set VFO (0=A, 1=B)
int civ_control_toggle_vfo(void);                      // Toggle VFO A/B
int civ_control_set_split(int mode);                   // Set split mode (0=off, 1=on)
int civ_control_toggle_split(void);                    // Toggle split

//
// Sub receiver
//

int civ_control_set_sub_mode(int mode_idx);            // Set sub receiver mode
int civ_control_inc_sub_mode(void);                    // Increment sub mode
int civ_control_set_sub_filter(int filter_idx);        // Set sub receiver filter
int civ_control_inc_sub_filter(void);                  // Increment sub filter
int civ_control_exchange_main_sub(void);               // Exchange main/sub frequencies
int civ_control_toggle_dualwatch(void);                // Toggle dual watch

//
// Main/sub tracking
//

int civ_control_toggle_tracking(void);                 // Toggle main/sub tracking
int civ_control_set_sub_equal_to_main(void);           // Set sub = main
int civ_control_equalize_main_sub(void);               // Equalize main/sub

//
// CW sending (CI-V command 0x17)
//

int civ_control_set_cw_speed(const uint8_t bcd[2]);           // Set CW keying speed (BCD)
int civ_control_send_cw_message(const uint8_t *msg, size_t len); // Send CW message (max 30 chars)
int civ_control_send_cw_stop(void);                            // Stop CW transmission (0xFF)

//
// Break-in (CI-V command 0x16 0x47)
//

int civ_control_set_breakin(int mode);                         // Set break-in (0=off, 1=semi, 2=full)

//
// CW mode helpers
//

bool civ_control_is_cw_mode(void);                             // True if current mode is CW or CW-R
int  civ_control_ensure_cw_mode(void);                         // Switch to CW if not already CW/CW-R

//
// Radio model
//

void civ_control_set_device_model(const char* device_name);  // Set device model by name

#endif // KAPPANHANG_CIV_CONTROL_H
