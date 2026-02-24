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

static void keyboard_restore_terminal(void) {
    tcsetattr(STDIN_FILENO, TCSANOW, &g_keyboard.orig_termios);
}

static int keyboard_set_raw_mode(void) {
    struct termios raw;

    if (tcgetattr(STDIN_FILENO, &g_keyboard.orig_termios) == -1) {
        log_error("can't get terminal attributes");
        return -1;
    }

    raw = g_keyboard.orig_termios;

    // Disable canonical mode and echo, keep ISIG so Ctrl-C/Ctrl-Z still work
    raw.c_lflag &= ~(ICANON | ECHO);

    raw.c_cc[VMIN]  = 1;
    raw.c_cc[VTIME] = 1;

    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == -1) {
        log_error("can't set terminal to raw mode");
        return -1;
    }

    return 0;
}

static void* keyboard_loop(void* arg) {
    (void)arg;

    // Allow pthread_cancel() to interrupt the read() call
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
    pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);

    char buf[1];

    while (!g_keyboard.stop_requested) {
        ssize_t n = read(STDIN_FILENO, buf, 1);

        if (n > 0) {
            handle_hotkey(buf[0]);
        } else if (n < 0) {
            if (!g_keyboard.stop_requested)
                perror("keyboard read error");
            break;
        }
    }

    return NULL;
}

bool keyboard_is_initialized(void) {
    return g_keyboard.initialized;
}

void keyboard_init(void) {
    if (g_keyboard.initialized) return;

    if (!isatty(STDIN_FILENO)) {
        log_error("stdin is not a TTY, keyboard input disabled");
        return;
    }

    if (keyboard_set_raw_mode() != 0) return;

    atexit(keyboard_restore_terminal);

    g_keyboard.initialized    = true;
    g_keyboard.stop_requested = false;

    if (pthread_create(&g_keyboard.thread, NULL, keyboard_loop, NULL) != 0) {
        log_error("can't create keyboard thread");
        keyboard_restore_terminal();
        g_keyboard.initialized = false;
        return;
    }

    log_debug("keyboard initialized");
}

void keyboard_deinit(void) {
    if (!g_keyboard.initialized) return;

    g_keyboard.stop_requested = true;

    // Cancel the thread — it may be blocked indefinitely on read()
    pthread_cancel(g_keyboard.thread);
    pthread_join(g_keyboard.thread, NULL);

    keyboard_restore_terminal();

    g_keyboard.initialized = false;
    log_debug("keyboard deinitialized");
}
