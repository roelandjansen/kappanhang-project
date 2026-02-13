#ifndef KAPPANHANG_LOG_H
#define KAPPANHANG_LOG_H

#include <stdbool.h>

// Log levels
typedef enum {
    LOG_LEVEL_DEBUG,
    LOG_LEVEL_INFO,
    LOG_LEVEL_ERROR,
    LOG_LEVEL_FATAL
} log_level_t;

// Initialize the logging system
void log_init(void);

// Set log level (for verbose/quiet modes)
void log_set_level(log_level_t level);

// Get current log level
log_level_t log_get_level(void);

// Core logging functions with automatic file:line tracking
void log_print_impl(const char* file, int line, const char* fmt, ...);
void log_debug_impl(const char* file, int line, const char* fmt, ...);
void log_error_impl(const char* file, int line, const char* fmt, ...);
void log_fatal_impl(const char* file, int line, const char* fmt, ...);

// Macros to automatically capture __FILE__ and __LINE__
#define log_print(...) log_print_impl(__FILE__, __LINE__, __VA_ARGS__)
#define log_debug(...) log_debug_impl(__FILE__, __LINE__, __VA_ARGS__)
#define log_error(...) log_error_impl(__FILE__, __LINE__, __VA_ARGS__)
#define log_fatal(...) log_fatal_impl(__FILE__, __LINE__, __VA_ARGS__)

// Get trimmed filename (removes path prefix)
const char* log_get_trimmed_filename(const char* filepath);

#endif // KAPPANHANG_LOG_H
