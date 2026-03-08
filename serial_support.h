#ifndef KAPPANHANG_SERIAL_SUPPORT_H
#define KAPPANHANG_SERIAL_SUPPORT_H

//
// Serial support - cleanup functions for various serial components
//

//
// Serial TCP server
//

void serial_tcp_srv_deinit(void);                   // Deinitialize serial TCP server

//
// Serial port
//

void serial_port_deinit(void);                      // Deinitialize serial port

//
// Command runners
//

void run_cmd_runner_stop(void);                     // Stop run command runner
void serial_cmd_runner_stop(void);                  // Stop serial command runner
void run_cmd_runner_start_if_needed(const char* cmd);  // Start run command if needed
void serial_cmd_runner_start_if_needed(const char* cmd);  // Start serial command if needed

//
// Keyboard input
//

void keyboard_deinit(void);                         // Deinitialize keyboard

#endif // KAPPANHANG_SERIAL_SUPPORT_H
