#ifndef KAPPANHANG_ARGS_H
#define KAPPANHANG_ARGS_H

#include <stdint.h>
#include <stdbool.h>

// Global argument variables (extern declarations)
extern bool args_verbose_log;
extern bool args_quiet_log;
extern char* args_connect_address;
extern char* args_username;
extern char* args_password;
extern uint8_t args_civ_address;
extern uint16_t args_serial_tcp_port;
extern bool args_enable_serial_device;
extern uint16_t args_rigctld_port;
extern char* args_run_cmd;
extern char* args_run_cmd_on_serial_port_created;
extern uint32_t args_status_log_interval_ms;
extern bool args_set_data_mode_on_tx;

// Parse command-line arguments
// Returns 0 on success, non-zero on error
int parse_args(int argc, char** argv);

// Print usage/help
void print_usage(const char* program_name);

// Cleanup allocated argument strings
void args_cleanup(void);

#endif // KAPPANHANG_ARGS_H
