#include "utils.h"
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>

// Passcode encoding for ICOM protocol
// This encodes username/password into a 16-byte array
// Passcode encoding lookup table (from ICOM protocol)
static const uint8_t passcode_sequence[95] = {
    0x47, 0x5d, 0x4c, 0x42, 0x66, 0x20, 0x23, 0x46,  // 32-39
    0x4e, 0x57, 0x45, 0x3d, 0x67, 0x76, 0x60, 0x41,  // 40-47
    0x62, 0x39, 0x59, 0x2d, 0x68, 0x7e, 0x7c, 0x65,  // 48-55
    0x7d, 0x49, 0x29, 0x72, 0x73, 0x78, 0x21, 0x6e,  // 56-63
    0x5a, 0x5e, 0x4a, 0x3e, 0x71, 0x2c, 0x2a, 0x54,  // 64-71
    0x3c, 0x3a, 0x63, 0x4f, 0x43, 0x75, 0x27, 0x79,  // 72-79
    0x5b, 0x35, 0x70, 0x48, 0x6b, 0x56, 0x6f, 0x34,  // 80-87
    0x32, 0x6c, 0x30, 0x61, 0x6d, 0x7b, 0x2f, 0x4b,  // 88-95
    0x64, 0x38, 0x2b, 0x2e, 0x50, 0x40, 0x3f, 0x55,  // 96-103
    0x33, 0x37, 0x25, 0x77, 0x24, 0x26, 0x74, 0x6a,  // 104-111
    0x28, 0x53, 0x4d, 0x69, 0x22, 0x5c, 0x44, 0x31,  // 112-119
    0x36, 0x58, 0x3b, 0x7a, 0x51, 0x5f, 0x52         // 120-126
};

// Passcode encoding for ICOM protocol
void passcode_encode(const char* input, uint8_t output[16]) {
    // Initialize output to zeros
    memset(output, 0, 16);
    
    if (!input) {
        return;
    }
    
    size_t len = strlen(input);
    if (len > 16) {
        len = 16;
    }
    
    // Encode each character using the lookup table
    for (size_t i = 0; i < len; i++) {
        int p = (int)(uint8_t)input[i] + i;
        
        // Wraparound if needed
        if (p > 126) {
            p = 32 + (p % 127);
        }
        
        // Lookup in sequence table (index is ASCII value - 32)
        if (p >= 32 && p <= 126) {
            output[i] = passcode_sequence[p - 32];
        } else {
            output[i] = 0;
        }
    }
}

// Parse null-terminated string from buffer
char* parse_null_terminated_string(const uint8_t* buf, size_t max_len) {
    if (!buf || max_len == 0) {
        return NULL;
    }
    
    // Find the null terminator or max length
    size_t len = 0;
    while (len < max_len && buf[len] != '\0') {
        len++;
    }
    
    // Allocate and copy
    char* result = malloc(len + 1);
    if (!result) {
        return NULL;
    }
    
    memcpy(result, buf, len);
    result[len] = '\0';
    
    return result;
}

// Get random bytes using /dev/urandom
int get_random_bytes(uint8_t* buf, size_t len) {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    
    ssize_t result = read(fd, buf, len);
    close(fd);
    
    if (result != (ssize_t)len) {
        return -1;
    }
    
    return 0;
}

// Check if all bytes are zero (silence detection)
int is_all_zero(const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (data[i] != 0) {
            return 0;  // Found non-zero byte
        }
    }
    return 1;  // All zeros
}
