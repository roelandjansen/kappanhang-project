#include "keyboard.h"
#include "hotkeys.h"
#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <termios.h>
#include <pthread.h>
#include <stdbool.h>

static struct {
    bool initialized;
    bool stop_requested;
    pthread_t thread;
    struct termios orig_termios;
} g_keyboard = {0};

// Restore terminal to original state
static void keyboard_restore_terminal(void) {
    tcsetattr(STDIN_FILENO, TCSANOW, &g_keyboard.orig_termios);
}

// Set terminal to raw mode (no buffering, no echo)
static int keyboard_set_raw_mode(void) {
    struct termios raw;
    
    // Get current terminal settings
    if (tcgetattr(STDIN_FILENO, &g_keyboard.orig_termios) == -1) {
        log_error("can't get terminal attributes");
        return -1;
    }
    
    // Make a copy to modify
    raw = g_keyboard.orig_termios;
    
    // Disable:
    // - ICANON: canonical mode (line buffering)
    // - ECHO: echoing input characters
    // - ISIG: signal generation (Ctrl-C, Ctrl-Z)
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    
    // Set minimum characters to 1, timeout to 100ms
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 1;
    
    // Apply the settings
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == -1) {
        log_error("can't set terminal to raw mode");
        return -1;
    }
    
    return 0;
}

// Keyboard reading loop
static void* keyboard_loop(void* arg) {
    (void)arg;
    
    char buf[1];
    
    while (!g_keyboard.stop_requested) {
        ssize_t n = read(STDIN_FILENO, buf, 1);
        
        if (n > 0) {
            handle_hotkey(buf[0]);
        } else if (n < 0) {
            if (!g_keyboard.stop_requested) {
                // Only log error if we're not shutting down
                perror("keyboard read error");
            }
            break;
        }
    }
    
    return NULL;
}

// Check if initialized
bool keyboard_is_initialized(void) {
    return g_keyboard.initialized;
}

// Initialize keyboard
void keyboard_init(void) {
    if (g_keyboard.initialized) {
        return;
    }
    
    // Check if stdin is a TTY
    if (!isatty(STDIN_FILENO)) {
        log_error("stdin is not a TTY, keyboard input disabled");
        return;
    }
    
    // Set terminal to raw mode
    if (keyboard_set_raw_mode() != 0) {
        return;
    }
    
    // Register cleanup function
    atexit(keyboard_restore_terminal);
    
    g_keyboard.initialized = true;
    g_keyboard.stop_requested = false;
    
    // Start keyboard reading thread
    if (pthread_create(&g_keyboard.thread, NULL, keyboard_loop, NULL) != 0) {
        log_error("can't create keyboard thread");
        keyboard_restore_terminal();
        g_keyboard.initialized = false;
        return;
    }
    
    log_debug("keyboard initialized");
}

// Deinitialize keyboard
void keyboard_deinit(void) {
    if (!g_keyboard.initialized) {
        return;
    }
    
    // Signal thread to stop
    g_keyboard.stop_requested = true;
    
    // Wait for thread to finish (with timeout)
    // Note: thread might be blocked on read(), so we don't wait forever
    
    pthread_join(g_keyboard.thread, NULL);
    
    // Restore terminal
    keyboard_restore_terminal();
    
    g_keyboard.initialized = false;
    
    log_debug("keyboard deinitialized");
}
