#ifndef KAPPANHANG_KEYBOARD_H
#define KAPPANHANG_KEYBOARD_H

#include <stdbool.h>

// Check if keyboard is initialized
bool keyboard_is_initialized(void);

// Initialize keyboard (sets terminal to raw mode)
void keyboard_init(void);

// Deinitialize keyboard (restores terminal)
void keyboard_deinit(void);

#endif // KAPPANHANG_KEYBOARD_H
