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
#include "civ_control.h"
// Constants
#define WAIT_BETWEEN_RETRIES 1      // seconds
#define RETRY_COUNT 5
#define WAIT_ON_RETRY_FAILURE 65    // seconds
// How long to wait after sending a power command before disconnecting (ms)
#define POWER_CMD_FLUSH_MS 300
// Result type for control stream
typedef struct {
    bool should_exit;
    bool require_wait;
    int exit_code;
} control_stream_result_t;
// Global state
static volatile sig_atomic_t got_signal = 0;
static volatile sig_atomic_t got_error = 0;
static volatile sig_atomic_t require_wait = 0;
volatile sig_atomic_t g_quit_requested = 0;
static pthread_mutex_t error_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t error_cond = PTHREAD_COND_INITIALIZER;
control_stream_t g_control_stream;
// Function prototypes
const char* get_about_str(void);
static void signal_handler(int signum);
static bool wait_with_signal_check(int seconds);
void report_error(const char* error_msg, bool need_wait);
static control_stream_result_t run_control_stream(void);
static void do_cleanup(void);
const char* get_about_str(void) {
    return "kappanhang (C version) by Norbert Varga HA2NON and Akos Marton ES1AKOS https://github.com/nonoo/kappanhang\n"
           "Converted to C by Claude (Anthropic) and Roeland";
}
static void signal_handler(int signum) {
    (void)signum;
    got_signal = 1;
    g_quit_requested = 1;
    // Wake up anything waiting on error_cond
    pthread_cond_signal(&error_cond);
}
static bool wait_with_signal_check(int seconds) {
    for (int i = 0; i < seconds * 10; i++) {
        if (got_signal || g_quit_requested) {
            return true;
        }
        usleep(100000);  // 100ms
    }
    return false;
}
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
static control_stream_result_t run_control_stream(void) {
    control_stream_result_t result = {false, false, 0};
    pthread_mutex_lock(&error_mutex);
    got_error = 0;
    require_wait = 0;
    pthread_mutex_unlock(&error_mutex);
    memset(&g_control_stream, 0, sizeof(g_control_stream));
    int init_err = control_stream_init(&g_control_stream);
    if (init_err != 0) {
        if (init_err == ERR_AUTH_FAILED) {
            log_error("authentication failed - check username/password (-u/-p)");
            result.should_exit = true;
        } else if (init_err == ERR_DNS) {
            // Hostname could not be resolved — no point retrying
            result.should_exit = true;
            result.exit_code = ERR_DNS;
        } else {
            log_error("control stream init failed");
            // require_wait is only meaningful after a successful connection —
            // if we never connected, the 65s wait serves no purpose.
            result.require_wait = false;
        }
        return result;
    }
    // Successfully connected at least once
    result.exit_code = ERR_OK;
    pthread_mutex_lock(&error_mutex);
    while (!got_error && !got_signal && !g_quit_requested) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 1;
        pthread_cond_timedwait(&error_cond, &error_mutex, &ts);

        // Power command one-shot: --power-off sends command and exits cleanly.
        // --power-on wakes the rig and then stays connected for normal operation.
        if (args_power_off && g_civ_control.power_cmd_sent) {
            pthread_mutex_unlock(&error_mutex);
            log_print("power command sent, disconnecting...");
            usleep(POWER_CMD_FLUSH_MS * 1000);
            g_quit_requested = 1;
            goto done;
        }
    }
    if (require_wait)
        result.require_wait = true;
    if (got_signal || g_quit_requested)
        result.should_exit = true;
    pthread_mutex_unlock(&error_mutex);
done:
    result.should_exit = true;
    control_stream_deinit(&g_control_stream);
    return result;
}
static void do_cleanup(void) {
    log_print("shutting down...");
    log_debug("cleanup: keyboard");
    keyboard_deinit();
    log_debug("cleanup: status_log");
    status_log_deinit();
    log_debug("cleanup: rigctld");
    rigctld_deinit();
    log_debug("cleanup: serial_port");
    serial_port_deinit();
    log_debug("cleanup: serial_tcp_server");
    serial_tcp_server_deinit();
    log_debug("cleanup: cmdrunners");
    cmdrunner_stop(&g_run_cmd_runner);
    cmdrunner_stop(&g_serial_cmd_runner);
    log_debug("cleanup: args");
    args_cleanup();
    log_print("goodbye!");
}
int main(int argc, char* argv[]) {
    int exit_code = 0;
    if (parse_args(argc, argv) != 0) {
        print_usage(argv[0]);
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }
    log_init();
    // Use sigaction for reliable signal handling
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;  // Do NOT use SA_RESTART so blocking calls get EINTR
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);
    // Ignore SIGPIPE — broken sockets should return errors, not kill us
    signal(SIGPIPE, SIG_IGN);
    status_log_init();
    keyboard_init();
    int retry_count = 0;
    bool ever_connected = false;
    while (!got_signal && !g_quit_requested) {
        log_print("connecting to %s (attempt %d/%d)...",
                 args_connect_address ? args_connect_address : "unknown",
                 retry_count + 1, RETRY_COUNT);
        control_stream_result_t result = run_control_stream();

        if (result.exit_code == ERR_DNS) {
            // DNS resolution failed — retrying is pointless
            exit_code = 1;
            break;
        }

        if (result.exit_code == ERR_OK)
            ever_connected = true;

        if (got_signal || g_quit_requested || result.should_exit) {
            exit_code = result.exit_code > 0 ? result.exit_code : 0;
            break;
        }
        retry_count++;
        if (retry_count >= RETRY_COUNT) {
            log_error("max retries reached, giving up");
            // Only wait 65s if we connected before — the rig's network stack
            // needs time to recover. If we never connected, bail immediately.
            if (result.require_wait && ever_connected) {
                log_print("waiting %d seconds before exit...", WAIT_ON_RETRY_FAILURE);
                wait_with_signal_check(WAIT_ON_RETRY_FAILURE);
            }
            exit_code = 1;
            break;
        }
        if (result.require_wait) {
            log_print("waiting %d seconds before retry...", WAIT_BETWEEN_RETRIES);
            if (wait_with_signal_check(WAIT_BETWEEN_RETRIES))
                break;
        }
    }
    do_cleanup();
    return exit_code;
}
