#ifndef KAPPANHANG_UTILS_H
#define KAPPANHANG_UTILS_H

#include <stdint.h>
#include <stddef.h>

//
// Passcode encoding (username/password encoding for ICOM protocol)
//

void passcode_encode(const char* input, uint8_t output[16]);

//
// Parse null-terminated string from buffer
//

char* parse_null_terminated_string(const uint8_t* buf, size_t max_len);

//
// Random bytes generation
//

int get_random_bytes(uint8_t* buf, size_t len);

//
// Check if all bytes in buffer are zero (silence detection)
//

int is_all_zero(const uint8_t* data, size_t len);

#endif // KAPPANHANG_UTILS_H
