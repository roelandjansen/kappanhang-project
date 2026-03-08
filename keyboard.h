#ifndef KAPPANHANG_KEYBOARD_H
#define KAPPANHANG_KEYBOARD_H

#include <stdbool.h>

//
// Keyboard interface - raw terminal input
//

bool keyboard_is_initialized(void);             // Check if keyboard is initialized
void keyboard_init(void);                       // Initialize (sets terminal to raw mode)
void keyboard_deinit(void);                     // Deinitialize (restores terminal)

#endif // KAPPANHANG_KEYBOARD_H
