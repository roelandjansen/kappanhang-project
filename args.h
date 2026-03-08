#ifndef KAPPANHANG_ARGS_H
#define KAPPANHANG_ARGS_H

#include <stdint.h>
#include <stdbool.h>


extern bool 	args_verbose_log;			// verose output
extern bool 	args_quiet_log;				
extern char* 	args_connect_address;			// the IPv4 address or hostname
extern char* 	args_username;				
extern char* 	args_password;
extern uint8_t 	args_civ_address;			// the override CI-V address
extern uint16_t args_base_port;				// the override base port, defaults to 50001
extern uint16_t args_serial_tcp_port;			// the serial port
extern bool 	args_enable_serial_device;		
extern uint16_t args_rigctld_port;			// the tcp rigctld port
extern char* 	args_run_cmd;
extern char* 	args_run_cmd_on_serial_port_created;
extern uint32_t args_status_log_interval_ms;
extern bool 	args_set_data_mode_on_tx;
extern int 	args_radio_model;  			// Radio model override: 705, 7610, 7851, 9700, etc.

// Power control: connect, send power-on or power-off command, then exit.
// Mutually exclusive. CI-V address is auto-discovered unless -c is given.
//
extern bool 	args_power_on;
extern bool 	args_power_off;

// 
//  the switch for L/R reception
//

extern bool 	args_stereo;

//
// the switch for the use of rtaudio
//

extern bool 	args_rtaudio;  				// Use RtAudio backend instead of PulseAudio

int parse_args(int argc, char** argv);
void print_usage(const char* program_name);
void args_cleanup(void);

#endif // KAPPANHANG_ARGS_H
