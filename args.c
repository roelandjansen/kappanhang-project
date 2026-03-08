#include "args.h"
#include "log.h"
#include "utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <getopt.h>
#include <errno.h>
bool args_verbose_log = false;
bool args_quiet_log = false;
char* args_connect_address = NULL;
char* args_username = NULL;
char* args_password = NULL;
uint8_t args_civ_address = 0x00;    // 0x00 = auto-detect (use -c to override)
uint16_t args_base_port = 50001;    // Control=base, Serial=base+1, Audio=base+2
uint16_t args_serial_tcp_port = 4531;
bool args_enable_serial_device = false;
uint16_t args_rigctld_port = 4532;
char* args_run_cmd = NULL;
char* args_run_cmd_on_serial_port_created = NULL;
uint32_t args_status_log_interval_ms = 100;
bool args_set_data_mode_on_tx = false;
int args_radio_model = 0;  // 0 = auto-detect from device name
bool args_power_on = false;
bool args_power_off = false;
bool args_stereo = false;
bool args_rtaudio = false;
extern const char* get_about_str(void);
void print_usage(const char* program_name) {
    printf("%s\n\n", get_about_str());
    printf("Usage: %s [OPTIONS]\n\n", program_name);
    printf("Options:\n");
    printf("  -h, --help                  Display this help message\n");
    printf("  -v, --verbose               Enable verbose (debug) logging\n");
    printf("  -q, --quiet                 Disable logging\n");
    printf("  -a, --address ADDR          Connect to address (ip/hostname)\n");
    printf("  -u, --username USER         Username (default: beer)\n");
    printf("  -p, --password PASS         Password (default: beerbeer)\n");
    printf("  -c, --civ-address ADDR      CI-V address in hex (default: auto-detect)\n");
    printf("  -P, --port PORT             Base UDP port (default: 50001)\n");
    printf("                              Control=PORT, Serial=PORT+1, Audio=PORT+2\n");
    printf("  -t, --serial-tcp-port PORT  Expose serial port on TCP (default: 4531)\n");
    printf("  -s, --enable-serial-device  Expose serial port as virtual serial device\n");
    printf("  -r, --rigctld-port PORT     TCP port for rigctld (default: 4532)\n");
    printf("  -e, --exec CMD              Execute command when connected\n");
    printf("  -o, --exec-serial CMD       Execute command when virtual serial port created\n");
    printf("                              Set to '-' to disable\n");
    printf("  -i, --log-interval MS       Status bar interval in ms (default: 100)\n");
    printf("  -d, --set-data-tx           Automatically enable data mode on TX\n");
    printf("  -m, --model MODEL           Radio model override (705, 7610, 7851, 9700)\n");
    printf("                              Used if device name doesn't contain model number\n");
    printf("      --power-on              Connect, send power-on command, then exit\n");
    printf("      --power-off             Connect, send power-off/standby command, then exit\n");
    printf("      --stereo                Request stereo audio (L=Main, R=Sub; requires Dual Watch)\n");
    printf("      --rtaudio               Use RtAudio backend (lower latency, fixes jitter)\n");
    printf("\n");
}
int parse_args(int argc, char** argv) {
    static struct option long_options[] = {
        {"help",                 no_argument,       0, 'h'},
        {"verbose",              no_argument,       0, 'v'},
        {"quiet",                no_argument,       0, 'q'},
        {"address",              required_argument, 0, 'a'},
        {"username",             required_argument, 0, 'u'},
        {"password",             required_argument, 0, 'p'},
        {"civ-address",          required_argument, 0, 'c'},
        {"port",                 required_argument, 0, 'P'},
        {"serial-tcp-port",      required_argument, 0, 't'},
        {"enable-serial-device", no_argument,       0, 's'},
        {"rigctld-port",         required_argument, 0, 'r'},
        {"exec",                 required_argument, 0, 'e'},
        {"exec-serial",          required_argument, 0, 'o'},
        {"log-interval",         required_argument, 0, 'i'},
        {"set-data-tx",          no_argument,       0, 'd'},
        {"model",                required_argument, 0, 'm'},
        {"power-on",             no_argument,       0,  1 },
        {"power-off",            no_argument,       0,  2 },
        {"stereo",               no_argument,       0,  3 },
        {"rtaudio",              no_argument,       0,  4 },
        {0, 0, 0, 0}
    };
    // Defaults
    args_username = strdup("beer");
    args_password = strdup("beerbeer");
    // args_run_cmd_on_serial_port_created: no default, built dynamically from device name
    int option_index = 0;
    int c;
    while ((c = getopt_long(argc, argv, "hvqa:u:p:c:P:t:sr:e:o:i:dm:",
                            long_options, &option_index)) != -1) {
        switch (c) {
            case 'h':
                print_usage(argv[0]);
                exit(0);
            case 'v': args_verbose_log = true; break;
            case 'q': args_quiet_log = true;   break;
            case 'a':
                free(args_connect_address);
                args_connect_address = strdup(optarg);
                break;
            case 'u':
                free(args_username);
                args_username = strdup(optarg);
                break;
            case 'p':
                free(args_password);
                args_password = strdup(optarg);
                break;
            case 'c': {
                char* s = optarg;
                if (strncmp(s, "0x", 2) == 0 || strncmp(s, "0X", 2) == 0) s += 2;
                char* endptr;
                long val = strtol(s, &endptr, 16);
                if (*endptr != '\0' || val < 0 || val > 0xFF) {
                    fprintf(stderr, "Error: invalid CI-V address: %s\n", optarg);
                    return 1;
                }
                args_civ_address = (uint8_t)val;
                break;
            }
            case 'P': {
                char* endptr;
                long val = strtol(optarg, &endptr, 10);
                if (*endptr != '\0' || val < 1 || val > 65533) {
                    fprintf(stderr, "Error: invalid base port: %s\n", optarg);
                    return 1;
                }
                args_base_port = (uint16_t)val;
                break;
            }
            case 't': {
                char* endptr;
                long val = strtol(optarg, &endptr, 10);
                if (*endptr != '\0' || val < 1 || val > 65535) {
                    fprintf(stderr, "Error: invalid serial TCP port: %s\n", optarg);
                    return 1;
                }
                args_serial_tcp_port = (uint16_t)val;
                break;
            }
            case 's': args_enable_serial_device = true; break;
            case 'r': {
                char* endptr;
                long val = strtol(optarg, &endptr, 10);
                if (*endptr != '\0' || val < 1 || val > 65535) {
                    fprintf(stderr, "Error: invalid rigctld port: %s\n", optarg);
                    return 1;
                }
                args_rigctld_port = (uint16_t)val;
                break;
            }
            case 'e':
                free(args_run_cmd);
                args_run_cmd = strdup(optarg);
                break;
            case 'o':
                free(args_run_cmd_on_serial_port_created);
                if (strcmp(optarg, "-") == 0)
                    args_run_cmd_on_serial_port_created = NULL;
                else
                    args_run_cmd_on_serial_port_created = strdup(optarg);
                break;
            case 'i': {
                char* endptr;
                long val = strtol(optarg, &endptr, 10);
                if (*endptr != '\0' || val < 1) {
                    fprintf(stderr, "Error: invalid log interval: %s\n", optarg);
                    return 1;
                }
                args_status_log_interval_ms = (uint32_t)val;
                break;
            }
            case 'd': args_set_data_mode_on_tx = true; break;
            case 'm': {
                char* endptr;
                long val = strtol(optarg, &endptr, 10);
                if (*endptr != '\0' || val < 1 || val > 9999) {
                    fprintf(stderr, "Error: invalid radio model: %s (use 705, 7610, 7851, 9700, etc.)\n", optarg);
                    return 1;
                }
                args_radio_model = (int)val;
                break;
            }
            case  1 : args_power_on  = true; break;
            case  2 : args_power_off = true; break;
            case  3 : args_stereo    = true; break;
            case  4 : args_rtaudio   = true; break;
            case '?': return 1;
            default:
                print_usage(argv[0]);
                return 1;
        }
    }
    if (!args_connect_address) {
        fprintf(stderr, "Error: --address is required\n\n");
        return 1;
    }
    if (args_quiet_log && args_verbose_log) {
        fprintf(stderr, "Error: cannot use both --quiet and --verbose\n");
        return 1;
    }
    if (args_power_on && args_power_off) {
        fprintf(stderr, "Error: cannot use both --power-on and --power-off\n");
        return 1;
    }
    if (args_verbose_log)
        log_set_level(LOG_LEVEL_DEBUG);
    else if (args_quiet_log)
        log_set_level(LOG_LEVEL_FATAL);
    else
        log_set_level(LOG_LEVEL_INFO);
    return 0;
}
void args_cleanup(void) {
    free(args_connect_address); args_connect_address = NULL;
    zeroize_string(args_username); free(args_username); args_username = NULL;
    zeroize_string(args_password); free(args_password); args_password = NULL;
    free(args_run_cmd);         args_run_cmd = NULL;
    free(args_run_cmd_on_serial_port_created);
    args_run_cmd_on_serial_port_created = NULL;
}
