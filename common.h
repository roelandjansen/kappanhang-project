#ifndef KAPPANHANG_COMMON_H
#define KAPPANHANG_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <signal.h>

// Sequence number types
typedef uint16_t seq_num_t;
typedef struct {
    seq_num_t start;
    seq_num_t end;
} seq_num_range_t;

// Common error codes
#define ERR_OK              0
#define ERR_GENERIC        -1
#define ERR_AUTH_FAILED    -2
#define ERR_NETWORK        -3
#define ERR_TIMEOUT        -4
#define ERR_INVALID_PARAM  -5
#define ERR_DNS            -6   // hostname could not be resolved

// Forward declarations
typedef struct control_stream control_stream_t;

// Global functions (from main.c)
const char* get_about_str(void);
void report_error(const char* error_msg, bool need_wait);

// Global quit flag
extern volatile sig_atomic_t g_quit_requested;

#endif // KAPPANHANG_COMMON_H
