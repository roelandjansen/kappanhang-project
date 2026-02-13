#include "args.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <getopt.h>
#include <errno.h>

// Global variables (definitions)
bool args_verbose_log = false;
bool args_quiet_log = false;
char* args_connect_address = NULL;
char* args_username = NULL;
char* args_password = NULL;
uint8_t args_civ_address = 0xa4;  // Default for IC-705
uint16_t args_serial_tcp_port = 4531;
bool args_enable_serial_device = false;
uint16_t args_rigctld_port = 4532;
char* args_run_cmd = NULL;
char* args_run_cmd_on_serial_port_created = NULL;
uint32_t args_status_log_interval_ms = 100;
bool args_set_data_mode_on_tx = false;

// Forward declaration
extern const char* get_about_str(void);

void print_usage(const char* program_name) {
    printf("%s\n\n", get_about_str());
    printf("Usage: %s [OPTIONS]\n\n", program_name);
    printf("Options:\n");
    printf("  -h, --help                  Display this help message\n");
    printf("  -v, --verbose               Enable verbose (debug) logging\n");
    printf("  -q, --quiet                 Disable logging\n");
    printf("  -a, --address ADDR          Connect to address (required, e.g., IC-705)\n");
    printf("  -u, --username USER         Username (default: beer)\n");
    printf("  -p, --password PASS         Password (default: beerbeer)\n");
    printf("  -c, --civ-address ADDR      CI-V address in hex (default: 0xa4)\n");
    printf("  -t, --serial-tcp-port PORT  Expose radio's serial port on TCP (default: 4531)\n");
    printf("  -s, --enable-serial-device  Expose radio's serial port as virtual serial port\n");
    printf("  -r, --rigctld-port PORT     TCP port for internal rigctld (default: 4532)\n");
    printf("  -e, --exec CMD              Execute command when connected\n");
    printf("  -o, --exec-serial CMD       Execute command when virtual serial port created\n");
    printf("                              (default: socat /tmp/kappanhang-IC-705.pty /tmp/vmware.pty)\n");
    printf("                              Set to '-' to disable\n");
    printf("  -i, --log-interval MS       Status bar/log interval in milliseconds (default: 100)\n");
    printf("  -d, --set-data-tx           Automatically enable data mode on TX\n");
    printf("\n");
}

int parse_args(int argc, char** argv) {
    // Define long options
    static struct option long_options[] = {
        {"help",                  no_argument,       0, 'h'},
        {"verbose",               no_argument,       0, 'v'},
        {"quiet",                 no_argument,       0, 'q'},
        {"address",               required_argument, 0, 'a'},
        {"username",              required_argument, 0, 'u'},
        {"password",              required_argument, 0, 'p'},
        {"civ-address",           required_argument, 0, 'c'},
        {"serial-tcp-port",       required_argument, 0, 't'},
        {"enable-serial-device",  no_argument,       0, 's'},
        {"rigctld-port",          required_argument, 0, 'r'},
        {"exec",                  required_argument, 0, 'e'},
        {"exec-serial",           required_argument, 0, 'o'},
        {"log-interval",          required_argument, 0, 'i'},
        {"set-data-tx",           no_argument,       0, 'd'},
        {0, 0, 0, 0}
    };
    
    // Set defaults
    args_username = strdup("beer");
    args_password = strdup("beerbeer");
    args_run_cmd_on_serial_port_created = strdup("socat /tmp/kappanhang-IC-705.pty /tmp/vmware.pty");
    
    int option_index = 0;
    int c;
    
    // Parse options
    while ((c = getopt_long(argc, argv, "hvqa:u:p:c:t:sr:e:o:i:d", long_options, &option_index)) != -1) {
        switch (c) {
            case 'h':
                print_usage(argv[0]);
                exit(0);
                break;
                
            case 'v':
                args_verbose_log = true;
                break;
                
            case 'q':
                args_quiet_log = true;
                break;
                
            case 'a':
                if (args_connect_address) {
                    free(args_connect_address);
                }
                args_connect_address = strdup(optarg);
                break;
                
            case 'u':
                if (args_username) {
                    free(args_username);
                }
                args_username = strdup(optarg);
                break;
                
            case 'p':
                if (args_password) {
                    free(args_password);
                }
                args_password = strdup(optarg);
                break;
                
            case 'c': {
                // Parse CI-V address (hex string)
                char* civ_str = optarg;
                
                // Remove 0x or 0X prefix if present
                if (strncmp(civ_str, "0x", 2) == 0 || strncmp(civ_str, "0X", 2) == 0) {
                    civ_str += 2;
                }
                
                char* endptr;
                long val = strtol(civ_str, &endptr, 16);
                
                if (*endptr != '\0' || val < 0 || val > 0xFF) {
                    fprintf(stderr, "Error: invalid CI-V address: %s\n", optarg);
                    return 1;
                }
                
                args_civ_address = (uint8_t)val;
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
                
            case 's':
                args_enable_serial_device = true;
                break;
                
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
                if (args_run_cmd) {
                    free(args_run_cmd);
                }
                args_run_cmd = strdup(optarg);
                break;
                
            case 'o':
                if (args_run_cmd_on_serial_port_created) {
                    free(args_run_cmd_on_serial_port_created);
                }
                // Check for '-' to disable
                if (strcmp(optarg, "-") == 0) {
                    args_run_cmd_on_serial_port_created = NULL;
                } else {
                    args_run_cmd_on_serial_port_created = strdup(optarg);
                }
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
                
            case 'd':
                args_set_data_mode_on_tx = true;
                break;
                
            case '?':
                // getopt_long already printed an error message
                return 1;
                
            default:
                print_usage(argv[0]);
                return 1;
        }
    }
    
    // Validate required arguments
    if (!args_connect_address) {
        fprintf(stderr, "Error: --address is required\n\n");
        print_usage(argv[0]);
        return 1;
    }
    
    // Check for conflicting options
    if (args_quiet_log && args_verbose_log) {
        fprintf(stderr, "Error: cannot use both --quiet and --verbose\n");
        return 1;
    }
    
    // Set log level based on arguments
    if (args_verbose_log) {
        log_set_level(LOG_LEVEL_DEBUG);
    } else if (args_quiet_log) {
        log_set_level(LOG_LEVEL_FATAL);
    } else {
        log_set_level(LOG_LEVEL_INFO);
    }
    
    return 0;
}

// Cleanup allocated strings
void args_cleanup(void) {
    if (args_connect_address) {
        free(args_connect_address);
        args_connect_address = NULL;
    }
    if (args_username) {
        free(args_username);
        args_username = NULL;
    }
    if (args_password) {
        free(args_password);
        args_password = NULL;
    }
    if (args_run_cmd) {
        free(args_run_cmd);
        args_run_cmd = NULL;
    }
    if (args_run_cmd_on_serial_port_created) {
        free(args_run_cmd_on_serial_port_created);
        args_run_cmd_on_serial_port_created = NULL;
    }
}
