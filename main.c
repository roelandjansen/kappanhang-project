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
#include "cw_sender.h"
#include "civ_control.h"
#include "freq_validation.h"

//
// kappanhang - ICOM RS-BA1 remote control client
//
// Main program entry point and initialization/cleanup orchestration.
//
// Architecture:
// - Control stream: RS-BA1 protocol, CI-V commands, keepalive (pkt0/pkt7)
// - Audio stream: UDP audio RX (stereo optional)
// - Serial stream: Virtual serial port for CAT control
// - Rigctld server: Hamlib-compatible TCP interface
// - Keyboard input: Raw mode, hotkey dispatcher
// - Status logging: Real-time status bar updates
//
// Connection flow:
// 1. Parse arguments (--address required)
// 2. Initialize logging and keyboard
// 3. Connect control stream (auth, device info, ping/pong)
// 4. Initialize audio stream (with optional stereo)
// 5. Initialize serial stream (if enabled)
// 6. Start rigctld server
// 7. Start status logging
// 8. Main loop: monitor for errors, handle reconnection
// 9. Cleanup on exit or signal
//
// Error handling:
// - report_error() from any thread signals main loop
// - Automatic reconnection with increasing waits
// - Clean shutdown on SIGINT/SIGTERM
//
// Power management (--power-on / --power-off):
// - Connect, send power command, wait 300ms, exit
// - No audio/serial/keyboard initialization
//
// Retry logic:
// - RETRY_COUNT (5) attempts on connection failure
// - WAIT_BETWEEN_RETRIES (1s) between attempts
// - WAIT_ON_RETRY_FAILURE (65s) after exhausting retries
//
// After a connection that worked was lost:
// - RECONNECT_COUNT (10) attempts, waiting 2, 4, 8, 16, 30, 30, ... seconds
// - TX is released, on the old connection and again on the new one
// - No reconnect when another client took the session over (two clients would
//   keep taking it from each other), the login was refused, or the user
//   switched the rig off
//

//
// Retry and timing constants
//

#define WAIT_BETWEEN_RETRIES  1   // Seconds between connection retries
#define RETRY_COUNT           5   // Number of retry attempts
#define RECONNECT_COUNT       10  // Attempts after a lost connection (about 4 minutes)
#define RECONNECT_WAIT_MAX    30  // Seconds; the wait doubles from 2 up to this
#define WAIT_ON_RETRY_FAILURE 65  // Seconds to wait after all retries fail
#define POWER_CMD_FLUSH_MS    300 // Wait after power command before exit

//
// Control stream result
//

typedef struct {
	bool connected;    // Was the session complete (serial and audio open)?
	bool should_exit;  // Exit program?
	bool require_wait; // Wait before retry?
	int  exit_code;    // Exit code (0 = success)
} control_stream_result_t;

//
// Global signal and error state (accessed from signal handler and threads)
//

static volatile sig_atomic_t got_signal    	= 0;  // SIGINT/SIGTERM received?
static volatile sig_atomic_t got_error     	= 0;  // Error reported?
static volatile sig_atomic_t require_wait  	= 0;  // Wait before retry?
volatile sig_atomic_t        g_quit_requested 	= 0;  // Quit requested (hotkey or signal)?

static pthread_mutex_t error_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  error_cond  = PTHREAD_COND_INITIALIZER;

//
// Global control stream (accessed from civ_control for device_name)
//

control_stream_t g_control_stream;

//
// Forward declarations
//

const char* get_about_str(void);
static void signal_handler(int signum);
static bool wait_with_signal_check(int seconds);
void report_error(const char* error_msg, bool need_wait);
static control_stream_result_t run_control_stream(void);
static void do_cleanup(void);

//
// About string
//

const char* get_about_str(void) {
	return "kappanhang in C - ICOM RS-BA1 remote control client\n"
	       "Based on kappanhang (go version) by Norbert Varga HA2NON and Akos Marton ES1AKOS https://github.com/nonoo/kappanhang\n"
	       "The ideas, analyzing ICOM protocols: Elliott H. Liggett, W6EL and Phil E. Taylor, M0VSE.\n"
	       "Converted to C by uncle Claude (Anthropic) and Roeland Jansen, PA3MET\n"
	       "\n"
	       "Additional features added by above as well, not in the original code.";
}

//
// Signal handler (SIGINT, SIGTERM)
//
// CRITICAL: Only async-signal-safe operations allowed here.
// Do NOT call pthread_cond_signal() - it's not async-signal-safe and can deadlock.
// Main loop wakes on 1s timedwait timeout instead.
//

static void signal_handler(int signum) {
	(void)signum;
	got_signal        = 1;
	g_quit_requested  = 1;

	// Do NOT call pthread_cond_signal here — it is not async-signal-safe
	// and can deadlock if the signal arrives while error_mutex is held.
	// The main loop wakes on its 1s timedwait timeout instead.
}

//
// Wait with signal checking (polls every 100ms)
//
// Returns true if signal/quit received, false if timeout.
//

static bool wait_with_signal_check(int seconds) {
	for (int i = 0; i < seconds * 10; i++) {
		if (got_signal || g_quit_requested) return true;
		usleep(100000);  // 100ms
	}
	return false;
}

//
// Report error from any thread
//
// Signals main loop to handle reconnection or exit.
//

void report_error(const char* error_msg, bool need_wait) {
	pthread_mutex_lock(&error_mutex);
	if (!got_error) {
		log_error("%s", error_msg);
		got_error    = 1;
		require_wait = need_wait ? 1 : 0;
		pthread_cond_signal(&error_cond);
	}
	pthread_mutex_unlock(&error_mutex);
}

//
// Run one-shot command sequence: freq → tune → cw
//
// Called after connect (and optional power-on) when the radio is ready.
// Returns 0 on success, -1 on error (caller should set g_quit_requested).
//

#define ONESHOT_RETRY_COUNT   5
#define ONESHOT_RETRY_BASE_MS 150

static int run_oneshot_commands(void) {
	//
	// Step 1: Set frequency (if requested)
	//

	if (args_freq > 0) {
		// Validate against radio model
		if (freq_validate((uint64_t)args_freq,
		                  (radio_model_t)g_civ_control.radio_model) != 0) {
			log_error("frequency %u Hz out of range for this radio", args_freq);
			return -1;
		}

		int rc = -1;
		for (int attempt = 0; attempt < ONESHOT_RETRY_COUNT && rc != 0; attempt++) {
			rc = civ_control_set_main_vfo_freq(args_freq);
			if (rc != 0) usleep(ONESHOT_RETRY_BASE_MS * (uint32_t)(attempt + 1) * 1000);
		}
		if (rc != 0) {
			log_error("failed to set frequency %u Hz", args_freq);
			return -1;
		}
		log_print("frequency set to %u Hz", args_freq);
		usleep(300000);  // Let freq change settle
	}

	//
	// Step 2: Tune (if requested, requires freq to have been set)
	//

	if (args_tune) {
		log_print("starting antenna tuner cycle...");
		int rc = -1;
		for (int attempt = 0; attempt < ONESHOT_RETRY_COUNT && rc != 0; attempt++) {
			rc = civ_control_start_tune_cycle();
			if (rc != 0) usleep(ONESHOT_RETRY_BASE_MS * (uint32_t)(attempt + 1) * 1000);
		}
		if (rc != 0) {
			log_error("failed to start antenna tuner");
			return -1;
		}

		// Wait for tune cycle to finish (up to 30 seconds)
		// Note: g_civ_control.tune stays true when the tuner is enabled
		// (normal after a successful tune). Only tune_cycling and
		// tune_cycle_pending indicate an active tuning process.
		// The tune cycle is two-step: enable → schedule cycle packet →
		// cycle running → cycle complete. We must wait for all stages.
		log_print("waiting for tuner to complete...");
		usleep(500000);  // 500ms — let the cycle packet get scheduled
		for (int i = 0; i < 300 && !g_quit_requested; i++) {
			usleep(100000);  // 100ms
			if (!g_civ_control.tune_cycling && !g_civ_control.tune_cycle_pending)
				break;
		}
		if (g_civ_control.tune_cycling || g_civ_control.tune_cycle_pending) {
			log_print("tuner still running after 30s, proceeding anyway");
		} else {
			log_print("tuner complete");
		}
		usleep(2000000);  // 2s settle — radio needs time after tuner releases TX
	}

	//
	// Step 3: CW (if requested)
	//

	if (args_cw_message) {
		if (args_cw_beacon_interval > 0) {
			cw_run_beacon();
		} else {
			int rc = cw_run_oneshot();
			if (rc != 0) return rc;
		}
	}

	return 0;
}

static bool g_release_ptt = false;  // TX was on when the last connection was lost

static control_stream_result_t run_control_stream(void) {
	control_stream_result_t result = {false, false, false, 0};

	pthread_mutex_lock(&error_mutex);
	got_error    = 0;
	require_wait = 0;
	pthread_mutex_unlock(&error_mutex);

	memset(&g_control_stream, 0, sizeof(g_control_stream));
	int init_err = control_stream_init(&g_control_stream);
	if (init_err != 0) {
		// The threads may be running already, and the next attempt clears
		// the struct they use
		control_stream_deinit(&g_control_stream);

		if (init_err == ERR_AUTH_FAILED) {
			log_error("authentication failed - check username/password (-u/-p)");
			result.should_exit = true;
		} else if (init_err == ERR_DNS) {
			result.should_exit = true;
			result.exit_code   = ERR_DNS;
		} else {
			log_error("control stream init failed");
			result.require_wait = false;
		}
		return result;
	}

	result.exit_code = ERR_OK;

	pthread_mutex_lock(&error_mutex);
	while (!got_error && !got_signal && !g_quit_requested) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec += 1;
		pthread_cond_timedwait(&error_cond, &error_mutex, &ts);

		if (g_control_stream.serial_and_audio_stream_opened)
			result.connected = true;

		// The rig can still be transmitting since the last connection
		if (g_release_ptt && g_civ_control.radio_address != 0 &&
		    civ_control_set_ptt(false) == 0) {
			log_feedback("TX released after reconnect");
			g_release_ptt = false;
		}

		if (g_civ_control.power_cmd_sent) {
			// One-shot commands after power-on
			if (args_freq > 0 || args_cw_message) {
				pthread_mutex_unlock(&error_mutex);
				log_print("power command sent, preparing commands...");
				usleep(3000000);  // 3s for radio to fully wake up

				if (run_oneshot_commands() != 0)
					log_error("one-shot command sequence failed");

				g_quit_requested = 1;
				goto done;
			}
			if (args_exit) {
				pthread_mutex_unlock(&error_mutex);
				log_print("power command sent, disconnecting...");
				usleep(POWER_CMD_FLUSH_MS * 1000);
				g_quit_requested = 1;
				goto done;
			}
			// No --exit: stay connected after power command.
			// --power-off: audio timeout will detect standby and print
			// the "press P to power on, q to quit" hint.
			// --power-on: normal operation continues.
			g_civ_control.power_cmd_sent = false;
			// Once only: not again after a reconnect
			args_power_on  = false;
			args_power_off = false;
		}

		// One-shot commands without power command: once connected and freq known
		if ((args_freq > 0 || args_cw_message) &&
		    !g_civ_control.power_on_pending &&
		    g_civ_control.freq > 0 && !g_cw_sender.active) {
			pthread_mutex_unlock(&error_mutex);
			log_print("connected, running commands...");
			usleep(500000);  // 0.5s settle

			if (run_oneshot_commands() != 0)
				log_error("one-shot command sequence failed");

			g_quit_requested = 1;
			goto done;
		}
	}

	if (require_wait)        result.require_wait = true;
	if (got_signal || g_quit_requested) result.should_exit = true;
	pthread_mutex_unlock(&error_mutex);

done:
	if (got_signal || g_quit_requested ||
	    g_control_stream.session_ended || g_civ_control.powered_off)
		result.should_exit = true;

	if (g_civ_control.ptt || g_civ_control.ptt_timeout_at > 0) {
		// Never leave the rig transmitting. The link may be gone already,
		// so it is repeated on the next connection.
		g_release_ptt = true;
		civ_control_set_ptt(false);
	}

	if (result.should_exit)
		// Restore MOD source before tearing down CI-V control
		civ_control_restore_mod_source();
	else
		audio_stream_keep_monitor_state();
	usleep(200000);  // Let CI-V command complete

	control_stream_deinit(&g_control_stream);
	return result;
}

static void do_cleanup(void) {
	log_feedback("exit");
	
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

	// Print about string (always, bypasses -q flag)
	fprintf(stderr, "%s\n\n", get_about_str());

	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = signal_handler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;  			// No SA_RESTART — let blocking calls get EINTR
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT,  &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	status_log_init();
	keyboard_init();

	int  retry_count    = 0;
	int  retry_max      = RETRY_COUNT;
	bool ever_connected = false;

	while (!got_signal && !g_quit_requested) {
		log_feedback("connecting to %s (attempt %d/%d)...",
		          args_connect_address ? args_connect_address : "unknown",
		          retry_count + 1, retry_max);

		control_stream_result_t result = run_control_stream();

		if (result.exit_code == ERR_DNS) {
			// Without a network the name cannot be resolved either
			if (!ever_connected) {
				exit_code = 1;
				break;
			}
			result.should_exit = false;
		}
		if (result.connected) {
			ever_connected = true;
			retry_count    = -1;  // This one was lost: count from the start
			retry_max      = RECONNECT_COUNT;
		}

		if (got_signal || g_quit_requested || result.should_exit) {
			exit_code = result.exit_code > 0 ? result.exit_code : 0;
			break;
		}

		retry_count++;
		if (retry_count >= retry_max) {
			log_error("max retries reached, giving up");
			if (result.require_wait && ever_connected) {
				log_print("waiting %d seconds before exit...", WAIT_ON_RETRY_FAILURE);
				wait_with_signal_check(WAIT_ON_RETRY_FAILURE);
			}
			exit_code = 1;
			break;
		}

		if (result.require_wait || ever_connected) {
			int wait_sec = WAIT_BETWEEN_RETRIES;

			if (ever_connected) {
				wait_sec = retry_count < 4 ? 2 << retry_count : RECONNECT_WAIT_MAX;
				log_feedback("connection lost, reconnecting in %d seconds (q to quit)", wait_sec);
			} else {
				log_print("waiting %d seconds before retry...", wait_sec);
			}
			if (wait_with_signal_check(wait_sec))
				break;
		}
	}

	do_cleanup();
	return exit_code;
}
