#ifndef KAPPANHANG_UTILS_H
#define KAPPANHANG_UTILS_H

#include <stdint.h>
#include <stddef.h>

//
// Passcode encoding (username/password encoding for ICOM protocol)
//

void passcode_encode(const char* input, uint8_t output[16]);

//
// Random bytes generation
//

int get_random_bytes(uint8_t* buf, size_t len);

//
// Securely zero a string buffer before freeing (prevents password leaks in
// core dumps / /proc/<pid>/mem). Safe to call with NULL.
//

void zeroize_string(char* s);

//
// Sanitize a radio-supplied device name for safe use in shell commands.
// Keeps only alphanumeric characters, '-', and '_'.  Writes in-place.
//

void sanitize_device_name(char* name);

#endif // KAPPANHANG_UTILS_H
