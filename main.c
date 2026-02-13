#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>

#include "log.h"
#include "control_stream.h"
#include "audio.h"
#include "rigctld.h"
#include "serial_port.h"
#include "serial_tcp_server.h"
#include "audio_stream.h"
#include "status_log.h"
#include "keyboard.h"
#include "args.h"
#include "netstat.h"
#include "cmdrunner.h"
#include "common.h"

// Constants
#define WAIT_BETWEEN_RETRIES 1      // seconds
#define RETRY_COUNT 5
#define WAIT_ON_RETRY_FAILURE 65    // seconds

// Result type for control stream
typedef struct {
    bool should_exit;
    bool require_wait;
    int exit_code;
} control_stream_result_t;

// Global state for signal handling and error reporting
static volatile sig_atomic_t got_signal = 0;
static volatile sig_atomic_t got_error = 0;
static volatile sig_atomic_t require_wait = 0;
volatile sig_atomic_t g_quit_requested = 0;  // Global quit flag
static pthread_mutex_t error_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t error_cond = PTHREAD_COND_INITIALIZER;

// Global control stream instance
static control_stream_t g_control_stream;

// Function prototypes
const char* get_about_str(void);
static void signal_handler(int signum);
static bool wait_with_signal_check(int seconds);
void report_error(const char* error_msg, bool need_wait);
static control_stream_result_t run_control_stream(void);

// Function to get version/about string
const char* get_about_str(void) {
    return "kappanhang (C version) by Norbert Varga HA2NON and Akos Marton ES1AKOS https://github.com/nonoo/kappanhang\n"
           "Converted to C by Claude (Anthropic) and Roeland";
}

// Signal handler for SIGTERM and SIGINT
void signal_handler(int signum) {
    if (signum == SIGTERM || signum == SIGINT) {
        got_signal = 1;
        g_quit_requested = 1;
    }
}

// Wait function with signal checking
// Returns true if should exit
static bool wait_with_signal_check(int seconds) {
    for (int i = 0; i < seconds * 10; i++) {
        if (got_signal || g_quit_requested) {
            return true;
        }
        usleep(100000);  // 100ms
    }
    return false;
}

// Report error to main loop
// This is called from other threads when an error occurs
void report_error(const char* error_msg, bool need_wait) {
    pthread_mutex_lock(&error_mutex);
    
    if (!got_error) {
        log_error("%s", error_msg);
        got_error = 1;
        require_wait = need_wait ? 1 : 0;
        pthread_cond_signal(&error_cond);
    }
    
    pthread_mutex_unlock(&error_mutex);
}

// Run control stream
static control_stream_result_t run_control_stream(void) {
    control_stream_result_t result = {false, false, 0};
    
    // Reset error state
    pthread_mutex_lock(&error_mutex);
    got_error = 0;
    require_wait = 0;
    pthread_mutex_unlock(&error_mutex);
    
    // Initialize control stream
    memset(&g_control_stream, 0, sizeof(g_control_stream));
    if (control_stream_init(&g_control_stream) != 0) {
        log_error("control stream init failed");
        result.require_wait = true;
        return result;
    }
    
    // Wait for error or signal
    pthread_mutex_lock(&error_mutex);
    while (!got_error && !got_signal && !g_quit_requested) {
        // Wait with timeout so we can check signals
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 1;  // 1 second timeout
        pthread_cond_timedwait(&error_cond, &error_mutex, &ts);
    }
    
    if (require_wait) {
        result.require_wait = true;
    }
    
    if (got_signal || g_quit_requested) {
        result.should_exit = true;
    }
    
    pthread_mutex_unlock(&error_mutex);
    
    // Cleanup
    control_stream_deinit(&g_control_stream);
    
    return result;
}

int main(int argc, char* argv[]) {
    int exit_code = 0;
    
    // Parse arguments (print_usage will show the about string if needed)
    if (parse_args(argc, argv) != 0) {
        print_usage(argv[0]);
        return 1;
    }
    
    // Check if help was requested (look for -h or --help)
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }
    
    // Initialize logging
    log_init();
    
    // Set up signal handlers
    signal(SIGTERM, signal_handler);
    signal(SIGINT, signal_handler);
    
    // Initialize subsystems
    status_log_init();
    keyboard_init();
    
    // Main connection loop
    int retry_count = 0;
    bool should_exit = false;
    
    while (!should_exit && !got_signal && !g_quit_requested) {
        log_print("connecting to %s (attempt %d/%d)...", 
                 args_connect_address ? args_connect_address : "unknown", 
                 retry_count + 1, RETRY_COUNT);
        
        control_stream_result_t result = run_control_stream();
        
        if (result.should_exit) {
            should_exit = true;
            exit_code = result.exit_code;
            break;
        }
        
        if (got_signal || g_quit_requested) {
            break;
        }
        
        retry_count++;
        if (retry_count >= RETRY_COUNT) {
            log_error("max retries reached, giving up");
            if (result.require_wait) {
                log_print("waiting %d seconds before exit...", WAIT_ON_RETRY_FAILURE);
                wait_with_signal_check(WAIT_ON_RETRY_FAILURE);
            }
            exit_code = 1;
            break;
        }
        
        // Wait before retry
        if (result.require_wait) {
            log_print("waiting %d seconds before retry...", WAIT_BETWEEN_RETRIES);
            if (wait_with_signal_check(WAIT_BETWEEN_RETRIES)) {
                break;
            }
        }
    }
    
    // Cleanup
    log_print("shutting down...");
    
    keyboard_deinit();
    status_log_deinit();
    rigctld_deinit();
    serial_port_deinit();
    serial_tcp_server_deinit();
    cmdrunner_stop(&g_run_cmd_runner);
    cmdrunner_stop(&g_serial_cmd_runner);
    audio_deinit();
    args_cleanup();
    
    log_print("goodbye!");
    
    return exit_code;
}
