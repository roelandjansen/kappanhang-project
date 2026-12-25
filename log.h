#ifndef KAPPANHANG_LOG_H
#define KAPPANHANG_LOG_H

#include <stdbool.h>

//
// Log levels
//

typedef enum {
	LOG_LEVEL_DEBUG,
	LOG_LEVEL_INFO,
	LOG_LEVEL_FEEDBACK,   // Operational events only (freq/mode/connect); survives --quiet
	LOG_LEVEL_ERROR,
	LOG_LEVEL_FATAL
} log_level_t;

//
// Logging system
//

void        log_init(void);                             // Initialize logging system
void        log_set_level(log_level_t level);           // Set log level (verbose/quiet)
log_level_t log_get_level(void);                        // Get current log level

//
// Core logging functions (use macros below, not these directly)
//

#define LOG_PRINTF __attribute__((format(printf, 3, 4)))   // compiler checks the arguments

void log_print_impl(const char* file, int line, const char* fmt, ...) LOG_PRINTF;
void log_feedback_impl(const char* file, int line, const char* fmt, ...) LOG_PRINTF;
void log_debug_impl(const char* file, int line, const char* fmt, ...) LOG_PRINTF;
void log_error_impl(const char* file, int line, const char* fmt, ...) LOG_PRINTF;
void log_fatal_impl(const char* file, int line, const char* fmt, ...) LOG_PRINTF;

//
// Logging macros (automatically capture __FILE__ and __LINE__)
//

#define log_print(...)    log_print_impl(__FILE__, __LINE__, __VA_ARGS__)
#define log_feedback(...) log_feedback_impl(__FILE__, __LINE__, __VA_ARGS__)
#define log_debug(...)    log_debug_impl(__FILE__, __LINE__, __VA_ARGS__)
#define log_error(...)    log_error_impl(__FILE__, __LINE__, __VA_ARGS__)
#define log_fatal(...)    log_fatal_impl(__FILE__, __LINE__, __VA_ARGS__)

//
// Utilities
//

const char* log_get_trimmed_filename(const char* filepath);  // Remove path prefix from filename

#endif // KAPPANHANG_LOG_H
