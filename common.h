#ifndef KAPPANHANG_COMMON_H
#define KAPPANHANG_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <signal.h>

//
// Common types
//

typedef uint16_t seq_num_t;                     // Sequence number type

typedef struct {
	seq_num_t start;                        // Range start
	seq_num_t end;                          // Range end
} seq_num_range_t;

//
// Error codes
//

#define ERR_OK              0                   // Success
#define ERR_GENERIC        -1                   // Generic error
#define ERR_AUTH_FAILED    -2                   // Authentication failed
#define ERR_NETWORK        -3                   // Network error
#define ERR_TIMEOUT        -4                   // Timeout
#define ERR_INVALID_PARAM  -5                   // Invalid parameter
#define ERR_DNS            -6                   // DNS resolution failed

//
// Forward declarations
//

typedef struct control_stream control_stream_t;

//
// Global functions (from main.c)
//

const char* get_about_str(void);                // Get version/about string
void        report_error(const char* error_msg, bool need_wait);  // Report error and exit

//
// Global quit flag
//

extern volatile sig_atomic_t g_quit_requested;  // Quit requested by signal handler

#endif // KAPPANHANG_COMMON_H
