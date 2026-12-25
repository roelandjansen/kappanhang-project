#include "keyboard.h"
#include "hotkeys.h"
#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <termios.h>
#include <pthread.h>
#include <stdbool.h>

//
// Keyboard input handler - captures single keypresses in raw mode
//
// This module puts the terminal into raw mode (no line buffering, no echo)
// to capture individual keypresses and dispatch them to the hotkey handler.
// Thread-safe cleanup ensures the terminal is always restored on exit.
//

//
// Global keyboard state
//

static struct {
	bool            initialized;    // Keyboard system initialized?
	bool            stop_requested; // Stop requested?
	pthread_t       thread;         // Keyboard input thread
	struct termios  orig_termios;   // Original terminal settings (for restore)
} g_keyboard = {0};

//
// Restore terminal to original settings
//

static void keyboard_restore_terminal(void) {
	tcsetattr(STDIN_FILENO, TCSANOW, &g_keyboard.orig_termios);
}

//
// Set terminal to raw mode (no line buffering, no echo)
//
// Raw mode allows us to read individual keypresses without waiting for Enter.
// We keep ISIG enabled so Ctrl-C/Ctrl-Z still work for emergency exit.
//

static int keyboard_set_raw_mode(void) {
	struct termios raw;

	// Save original terminal settings
	if (tcgetattr(STDIN_FILENO, &g_keyboard.orig_termios) == -1) {
		log_error("can't get terminal attributes");
		return -1;
	}

	raw = g_keyboard.orig_termios;

	// Disable canonical mode (line buffering) and echo
	// Keep ISIG so Ctrl-C/Ctrl-Z still work
	raw.c_lflag &= ~(ICANON | ECHO);

	// Read returns after 1 byte or 100ms timeout
	raw.c_cc[VMIN]  = 1;  // Minimum bytes to read
	raw.c_cc[VTIME] = 1;  // Timeout in deciseconds (0.1s)

	if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == -1) {
		log_error("can't set terminal to raw mode");
		return -1;
	}

	return 0;
}

//
// Keyboard input loop (runs in background thread)
//
// Continuously reads from stdin and dispatches keypresses to the hotkey handler.
// Uses pthread_cancel() for clean shutdown since read() may block indefinitely.
//

static void* keyboard_loop(void* arg) {
	(void)arg;

	// pthread_cancel() interrupts the read() call, which is a cancellation
	// point. Not asynchronous: that could kill the thread inside malloc() or
	// while it holds a lock, and the program would hang on exit.
	pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, NULL);

	char buf[1];

	while (!g_keyboard.stop_requested) {
		ssize_t n = read(STDIN_FILENO, buf, 1);

		if (n > 0) {
			// Dispatch keypress to hotkey handler; let it finish
			int state;
			pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &state);
			handle_hotkey(buf[0]);
			pthread_setcancelstate(state, NULL);
		} else if (n < 0) {
			if (!g_keyboard.stop_requested)
				perror("keyboard read error");
			break;
		} else {
			break;  // End of file: the terminal is gone
		}
	}

	return NULL;
}

//
// Check if keyboard is initialized
//

bool keyboard_is_initialized(void) {
	return g_keyboard.initialized;
}

//
// Initialize keyboard input (sets terminal to raw mode, starts input thread)
//

void keyboard_init(void) {
	if (g_keyboard.initialized) return;

	// Verify stdin is a TTY (not a pipe or file)
	if (!isatty(STDIN_FILENO)) {
		log_error("stdin is not a TTY, keyboard input disabled");
		return;
	}

	// Set terminal to raw mode
	if (keyboard_set_raw_mode() != 0) return;

	// Register cleanup handler (ensures terminal is restored on exit)
	atexit(keyboard_restore_terminal);

	g_keyboard.initialized    = true;
	g_keyboard.stop_requested = false;

	// Start keyboard input thread
	if (pthread_create(&g_keyboard.thread, NULL, keyboard_loop, NULL) != 0) {
		log_error("can't create keyboard thread");
		keyboard_restore_terminal();
		g_keyboard.initialized = false;
		return;
	}

	log_debug("keyboard initialized");
}

//
// Deinitialize keyboard (restores terminal, stops input thread)
//

void keyboard_deinit(void) {
	if (!g_keyboard.initialized) return;

	g_keyboard.stop_requested = true;

	// Cancel the thread — it may be blocked indefinitely on read()
	pthread_cancel(g_keyboard.thread);
	pthread_join(g_keyboard.thread, NULL);

	// Restore terminal to original settings
	keyboard_restore_terminal();

	g_keyboard.initialized = false;
	log_debug("keyboard deinitialized");
}
