#ifndef KAPPANHANG_STATUS_LOG_H
#define KAPPANHANG_STATUS_LOG_H

#include <stdint.h>
#include <stdbool.h>

//
// Status log - real-time status display
//

//
// Lifecycle functions
//

void status_log_init(void);                                     // Initialize status log
void status_log_deinit(void);                                   // Deinitialize status log

//
// Display control
//

bool status_log_is_realtime(void);                              // Check if real-time display enabled
bool status_log_is_realtime_internal(void);                     // Internal check (no lock)
void status_log_lock(void);                                     // Lock status display
void status_log_unlock(void);                                   // Unlock status display
void status_log_clear_internal(void);                           // Clear status line (internal, no lock)
void status_log_print(void);                                    // Print status bar
void status_log_init_data(void);                                // Initialize data (no periodic thread)
void status_log_start_periodic_print(void);                     // Start periodic status updates
void status_log_stop_periodic_print(void);                      // Stop periodic status updates

//
// Status reporting - Radio state
//

void status_log_report_frequency(uint32_t freq_hz);             // Report main frequency
void status_log_report_sub_frequency(uint32_t freq_hz);         // Report sub frequency
void status_log_report_mode(const char* mode, bool data_mode, const char* filter);  // Report main mode
void status_log_report_sub_mode(const char* mode, bool data_mode, const char* filter);  // Report sub mode
void status_log_report_split(int mode, const char* split);      // Report split status
void status_log_report_ts(uint32_t ts);                         // Report tuning step

//
// Status reporting - RX parameters
//

void status_log_report_s(const char* s_value);                  // Report S-meter value
void status_log_report_preamp(int preamp);                      // Report preamp setting
void status_log_report_agc(const char* agc);                    // Report AGC setting
void status_log_report_nr_enabled(bool enabled);                // Report noise reduction status
void status_log_report_nb_enabled(bool enabled);                // Report noise blanker status
void status_log_report_notch(int mode);                         // Report notch filter mode (0=off,1=man,2=auto)
void status_log_report_ovf(bool ovf);                           // Report overflow status
void status_log_report_rf_gain(int percent);                    // Report RF gain (%)
void status_log_report_sql(int percent);                        // Report squelch (%)

//
// Status reporting - TX parameters
//

void status_log_report_ptt(bool ptt, bool tune);                // Report PTT/tune status
void status_log_report_tx_power(int percent);                   // Report TX power (%)
void status_log_report_swr(double swr);                         // Report SWR

//
// Status reporting - Audio/Network
//

void status_log_report_audio_mon(bool enabled);                 // Report audio monitor status
void status_log_report_audio_rec(bool enabled);                 // Report audio recording status
void status_log_report_rtt_latency(uint32_t ms);                // Report network RTT latency

#endif // KAPPANHANG_STATUS_LOG_H
