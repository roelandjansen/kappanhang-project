#ifndef KAPPANHANG_STATUS_LOG_H
#define KAPPANHANG_STATUS_LOG_H

#include <stdbool.h>
#include <stdint.h>

// Initialize status log
void status_log_init(void);

// Check if status log is in realtime mode
bool status_log_is_realtime(void);

// Check if using internal realtime mode
bool status_log_is_realtime_internal(void);

// Lock status log mutex
void status_log_lock(void);

// Unlock status log mutex
void status_log_unlock(void);

// Clear the status display
void status_log_clear_internal(void);

// Print/refresh the status display
void status_log_print(void);

// Start/stop periodic printing
void status_log_start_periodic_print(void);
void status_log_stop_periodic_print(void);

// Report functions for updating status
void status_log_report_rtt_latency(uint32_t ms);
void status_log_report_audio_mon(bool enabled);
void status_log_report_audio_rec(bool enabled);
void status_log_report_frequency(uint32_t freq_hz);
void status_log_report_sub_frequency(uint32_t freq_hz);
void status_log_report_mode(const char* mode, bool data_mode, const char* filter);
void status_log_report_sub_mode(const char* mode, bool data_mode, const char* filter);
void status_log_report_preamp(int preamp);
void status_log_report_agc(const char* agc);
void status_log_report_nr_enabled(bool enabled);
void status_log_report_vd(double voltage);
void status_log_report_s(const char* s_value);
void status_log_report_ovf(bool ovf);
void status_log_report_swr(double swr);
void status_log_report_ts(uint32_t ts);
void status_log_report_ptt(bool ptt, bool tune);
void status_log_report_tx_power(int percent);
void status_log_report_rf_gain(int percent);
void status_log_report_sql(int percent);
void status_log_report_nr(int percent);
void status_log_report_split(int mode, const char* split);

// Deinitialize status log
void status_log_deinit(void);

#endif // KAPPANHANG_STATUS_LOG_H
