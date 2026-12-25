#ifndef KAPPANHANG_ARGS_H
#define KAPPANHANG_ARGS_H

#include <stdint.h>
#include <stdbool.h>

//
// Logging
//

extern bool     args_verbose_log;                   // Enable verbose (debug) logging
extern bool     args_quiet_log;                     // Suppress all but fatal errors
extern bool     args_feedback;                      // Show operational feedback even with --quiet

//
// Connection
//

extern char*    args_connect_address;               // Radio IP address or hostname
extern char*    args_username;                      // RS-BA1 username (default: beer)
extern char*    args_password;                      // RS-BA1 password (default: beerbeer)
extern uint16_t args_base_port;                     // UDP base port (default: 50001)
                                                    // Control=base, Serial=base+1, Audio=base+2

//
// Radio control
//

extern uint8_t  args_civ_address;                   // CI-V address override (0x00 = auto-detect)
extern int      args_radio_model;                   // Radio model override (705, 7610, 7851, 9700, etc.)
extern bool     args_set_data_mode_on_tx;           // Automatically enable data mode on TX

//
// Power control (connect, send command, exit)
//

extern bool     args_power_on;                      // Send power-on command, then exit
extern bool     args_power_off;                     // Send power-off/standby command, then exit
extern bool     args_exit;                          // Exit after power command (--exit)

//
// Frequency / tune (one-shot: set freq, tune, then proceed or exit)
//

extern uint32_t args_freq;                          // Target frequency in Hz (--freq, 0=none)
extern bool     args_tune;                          // Run antenna tuner after freq set (--tune)

//
// Serial port
//

extern uint16_t args_serial_tcp_port;               // TCP port for serial stream (default: 4533)
extern bool     args_enable_serial_device;          // Expose virtual serial device (/dev/pts/N)
extern char*    args_run_cmd_on_serial_port_created; // Command to run when PTY created
extern uint16_t args_rigctld_port;                  // TCP port for rigctld (default: 4532)
extern char*    args_bind_address;                  // Listen address for TCP servers (--bind, default: 127.0.0.1)

//
// Audio
//

extern bool     args_stereo;                        // Request stereo audio (L=Main, R=Sub)
extern bool     args_rtaudio;                       // Use RtAudio backend (default: PulseAudio)
extern uint32_t args_rtaudio_buffer;                // RtAudio playback buffer in frames (--buffer)
extern bool     args_silent;                        // Start with audio monitor off (--silent)
extern bool     args_moni;                          // Keep local speaker active during TX (--moni)

//
// KiwiSDR RX audio backend
//

extern char*    args_kiwi_host;                     // Kiwi hostname (--kiwi-host, NULL=unconfigured)
extern uint16_t args_kiwi_port;                     // Kiwi TLS port (--kiwi-port, default: 443)
extern char*    args_kiwi_password;                 // Kiwi auth password (--kiwi-password, default: "")
extern char*    args_kiwi_user;                     // Kiwi ident_user (--kiwi-user, default: "roeland-k")
extern bool     args_kiwi_notls;                     // Disable TLS, plain ws:// (--kiwi-notls, default: false)

//
// CW sending (connect, send CW, optionally beacon, exit)
//

extern char*    args_cw_message;                    // CW message text (--cw "text")
extern int      args_cw_speed;                      // CW speed in WPM (--speed, default: 30)
extern uint32_t args_cw_beacon_interval;            // Beacon interval in seconds (--beacon, 0=off)

//
// Misc
//

extern char*    args_run_cmd;                       // Command to run when connected
extern uint32_t args_status_log_interval_ms;        // Status bar refresh interval (default: 100ms)

//
// Functions
//

int parse_args(int argc, char** argv);
void print_usage(const char* program_name);
void args_cleanup(void);

#endif // KAPPANHANG_ARGS_H
