#include <stdio.h>
#define _DEFAULT_SOURCE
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
#include "serial_support.h"
#include "audio_stream.h"
#include "status_log.h"
#include "keyboard.h"
#include "args.h"
#include "netstat.h"

// Constants
#define WAIT_BETWEEN_RETRIES 1      // seconds
#define RETRY_COUNT 5
#define WAIT_ON_RETRY_FAILURE 65    // seconds

// Global state for signal handling and error reporting
static volatile sig_atomic_t got_signal = 0;
static volatile sig_atomic_t got_error = 0;
static volatile sig_atomic_t require_wait = 0;
volatile sig_atomic_t g_quit_requested = 0;  // Global quit flag
static pthread_mutex_t error_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t error_cond = PTHREAD_COND_INITIALIZER;

// Function to get version/about string
const char* get_about_str(void) {
    // In C, we'll use a static string or read from a VERSION file
    // For now, using a compile-time constant
    return "kappanhang (C version) by Norbert Varga HA2NON and Akos Marton ES1AKOS https://github.com/nonoo/kappanhang";
}

// Signal handler for SIGTERM and SIGINT
void signal_handler(int signum) {
    if (signum == SIGTERM || signum == SIGINT) {
        got_signal = 1;
    }
}

// Wait function with signal checking
// Returns true if should exit
bool wait_with_signal_check(int seconds) {
    for (int sec = seconds; sec > 0; sec--) {
        log_print("waiting %d seconds...", sec);
        
        // Check for signals during sleep
        for (int i = 0; i < 10; i++) {  // Check 10 times per second
            usleep(100000);  // 100ms
            if (got_signal || got_error) {
                if (got_signal) {
                    log_print("signal received");
                }
                return true;
            }
        }
    }
    return false;
}

// Report error from other threads
void report_error(const char* error_msg, bool need_wait) {
    if (error_msg && !strstr(error_msg, "use of closed network connection")) {
        log_error("%s", error_msg);
    }
    
    pthread_mutex_lock(&error_mutex);
    got_error = 1;
    require_wait = need_wait ? 1 : 0;
    
    // Check for specific error conditions
    if (error_msg && strstr(error_msg, "got radio disconnected")) {
        require_wait = 0;
    }
    
    pthread_cond_signal(&error_cond);
    pthread_mutex_unlock(&error_mutex);
}

// Structure to hold control stream result
typedef struct {
    bool require_wait;
    bool should_exit;
    int exit_code;
} control_stream_result_t;

// Run control stream
control_stream_result_t run_control_stream(void) {
    control_stream_result_t result = {false, false, 0};
    
    // Reset error state
    pthread_mutex_lock(&error_mutex);
    got_error = 0;
    require_wait = 0;
    pthread_mutex_unlock(&error_mutex);
    
    // Initialize control stream
    control_stream_t* ctrl = control_stream_create();
    if (!ctrl) {
        log_error("failed to create control stream");
        result.require_wait = true;
        return result;
    }
    
    int err = control_stream_init(ctrl);
    if (err != 0) {
        log_error("control stream init failed");
        control_stream_destroy(ctrl);
        
        // Check for auth failure
        if (err == -2) {  // Invalid username/password
            result.should_exit = true;
            result.exit_code = 1;
            return result;
        }
        
        result.require_wait = true;
        return result;
    }
    
    // Wait for either error or signal
    pthread_mutex_lock(&error_mutex);
    while (!got_error && !got_signal) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 1;  // Check every second
        pthread_cond_timedwait(&error_cond, &error_mutex, &ts);
        
        if (got_signal) {
            log_print("signal received");
            control_stream_deinit(ctrl);
            control_stream_destroy(ctrl);
            result.should_exit = true;
            result.exit_code = 0;
            pthread_mutex_unlock(&error_mutex);
            return result;
        }
    }
    
    result.require_wait = require_wait;
    pthread_mutex_unlock(&error_mutex);
    
    control_stream_deinit(ctrl);
    control_stream_destroy(ctrl);
    return result;
}

int main(int argc, char** argv) {
    // Parse command line arguments
    if (parse_args(argc, argv) != 0) {
        return 1;
    }
    
    // Initialize logging
    log_init();
    log_print("%s", get_about_str());
    
    // Set up signal handlers
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        log_error("failed to set SIGINT handler");
        return 1;
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        log_error("failed to set SIGTERM handler");
        return 1;
    }
    
    int retries = 0;
    int exit_code = 0;
    bool should_exit = false;
    
    // Main control loop
    while (!should_exit) {
        control_stream_result_t result = run_control_stream();
        
        if (result.should_exit) {
            exit_code = result.exit_code;
            break;
        }
        
        if (got_signal) {
            log_print("signal received");
            break;
        }
        
        // Handle retry logic
        if (result.require_wait) {
            if (retries < RETRY_COUNT) {
                retries++;
                should_exit = wait_with_signal_check(WAIT_BETWEEN_RETRIES);
            } else {
                retries = 0;
                should_exit = wait_with_signal_check(WAIT_ON_RETRY_FAILURE);
            }
        } else {
            retries = 0;
            should_exit = wait_with_signal_check(1);
        }
        
        if (should_exit) {
            break;
        }
        
        log_print("restarting control stream...");
    }
    
    // Cleanup all subsystems
    log_print("cleaning up...");
    rigctld_deinit();
    serial_tcp_server_deinit();
    run_cmd_runner_stop();
    serial_cmd_runner_stop();
    audio_deinit();
    serial_port_deinit();
    
    if (status_log_is_realtime_internal()) {
        keyboard_deinit();
    }
    
    args_cleanup();
    
    log_print("exiting");
    
    return exit_code;
}
