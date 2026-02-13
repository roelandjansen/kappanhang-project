#include "log.h"
#include "status_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <libgen.h>
#include <unistd.h>

// ANSI color codes
#define COLOR_RESET   "\033[0m"
#define COLOR_RED     "\033[31m"
#define COLOR_GREEN   "\033[32m"
#define COLOR_YELLOW  "\033[33m"
#define COLOR_BLUE    "\033[34m"
#define COLOR_MAGENTA "\033[35m"
#define COLOR_CYAN    "\033[36m"
#define COLOR_GRAY    "\033[90m"

// Global state
static log_level_t current_log_level = LOG_LEVEL_INFO;
static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
static char base_path[256] = {0};
static size_t base_path_len = 0;

// Initialize logging
void log_init(void) {
    pthread_mutex_lock(&log_mutex);
    
    // Get the base path for trimming filenames
    // We'll assume we're in the project directory
    char* cwd = getcwd(NULL, 0);
    if (cwd) {
        snprintf(base_path, sizeof(base_path), "%s/", cwd);
        base_path_len = strlen(base_path);
        free(cwd);
    }
    
    pthread_mutex_unlock(&log_mutex);
}

// Set log level
void log_set_level(log_level_t level) {
    pthread_mutex_lock(&log_mutex);
    current_log_level = level;
    pthread_mutex_unlock(&log_mutex);
}

// Get log level
log_level_t log_get_level(void) {
    return current_log_level;
}

// Get trimmed filename (removes base path)
const char* log_get_trimmed_filename(const char* filepath) {
    if (!filepath) {
        return "unknown";
    }
    
    // If we have a base path, try to trim it
    if (base_path_len > 0 && strncmp(filepath, base_path, base_path_len) == 0) {
        return filepath + base_path_len;
    }
    
    // Otherwise just return the basename
    // Make a copy since basename may modify the string
    static __thread char path_copy[256];
    strncpy(path_copy, filepath, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';
    
    char* base = basename(path_copy);
    
    // Remove .c extension if present
    char* dot = strrchr(base, '.');
    if (dot && strcmp(dot, ".c") == 0) {
        *dot = '\0';
    }
    
    return base;
}

// Get current timestamp in ISO8601 format
static void get_timestamp(char* buffer, size_t size) {
    time_t now = time(NULL);
    struct tm* tm_info = localtime(&now);
    strftime(buffer, size, "%Y-%m-%dT%H:%M:%S", tm_info);
}

// Generic log function
static void log_impl(log_level_t level, const char* file, int line, 
                     const char* color, const char* level_str, 
                     const char* fmt, va_list args) {
    // Check if we should log this level
    if (level < current_log_level) {
        return;
    }
    
    // Get timestamp
    char timestamp[32];
    get_timestamp(timestamp, sizeof(timestamp));
    
    // Get trimmed filename
    const char* trimmed_file = log_get_trimmed_filename(file);
    
    pthread_mutex_lock(&log_mutex);
    
    // If status log is in realtime mode, clear it first
    if (status_log_is_realtime()) {
        status_log_lock();
        status_log_clear_internal();
    }
    
    // Print log message with color
    fprintf(stderr, "%s%s %s", color, timestamp, level_str);
    
    // Print filename (and line for debug/error)
    if (level == LOG_LEVEL_DEBUG || level == LOG_LEVEL_ERROR || level == LOG_LEVEL_FATAL) {
        fprintf(stderr, " %s@%d: ", trimmed_file, line);
    } else {
        fprintf(stderr, " %s: ", trimmed_file);
    }
    
    // Print the actual message
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "%s\n", COLOR_RESET);
    fflush(stderr);
    
    // If status log is in realtime mode, restore it
    if (status_log_is_realtime()) {
        status_log_unlock();
        status_log_print();
    }
    
    pthread_mutex_unlock(&log_mutex);
}

// Info level logging
void log_print_impl(const char* file, int line, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_impl(LOG_LEVEL_INFO, file, line, COLOR_CYAN, "INFO", fmt, args);
    va_end(args);
}

// Debug level logging
void log_debug_impl(const char* file, int line, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_impl(LOG_LEVEL_DEBUG, file, line, COLOR_GRAY, "DEBUG", fmt, args);
    va_end(args);
}

// Error level logging
void log_error_impl(const char* file, int line, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_impl(LOG_LEVEL_ERROR, file, line, COLOR_RED, "ERROR", fmt, args);
    va_end(args);
}

// Fatal level logging (exits program)
void log_fatal_impl(const char* file, int line, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_impl(LOG_LEVEL_FATAL, file, line, COLOR_RED, "FATAL", fmt, args);
    va_end(args);
    exit(1);
}
