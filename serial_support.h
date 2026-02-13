#ifndef KAPPANHANG_SERIAL_SUPPORT_H
#define KAPPANHANG_SERIAL_SUPPORT_H

// Serial TCP server
void serial_tcp_srv_deinit(void);

// Serial port
void serial_port_deinit(void);

// Command runners
void run_cmd_runner_stop(void);
void serial_cmd_runner_stop(void);
void run_cmd_runner_start_if_needed(const char* cmd);
void serial_cmd_runner_start_if_needed(const char* cmd);

// Keyboard input
void keyboard_deinit(void);

#endif // KAPPANHANG_SERIAL_SUPPORT_H
