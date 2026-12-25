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

//
// Logging system - thread-safe colored logging with automatic source location
//
// Features:
// - Thread-safe with mutex protection
// - ANSI color-coded log levels (DEBUG=gray, INFO=cyan, ERROR/FATAL=red)
// - Automatic file/line tracking via macros
// - ISO8601 timestamps
// - Filename trimming (removes project path prefix, shows only basename)
// - Integration with status_log (clears/restores status bar during log output)
// - Four log levels: DEBUG, INFO, ERROR, FATAL
//
// Usage:
//   log_print("connected to %s", hostname);   // INFO level
//   log_debug("packet length: %zu", len);     // DEBUG level
//   log_error("connection failed: %s", err);  // ERROR level
//   log_fatal("out of memory");               // FATAL level (exits)
//

//
// ANSI color codes for terminal output
//

#define COLOR_RESET   "\033[0m"   // Reset to default
#define COLOR_RED     "\033[31m"  // Errors and fatal
#define COLOR_YELLOW  "\033[33m"  // Feedback (operational events)
#define COLOR_CYAN    "\033[36m"  // Info messages
#define COLOR_GRAY    "\033[90m"  // Debug messages

//
// Global logging state
//

static log_level_t      current_log_level = LOG_LEVEL_INFO;     // Current log level filter
static pthread_mutex_t  log_mutex = PTHREAD_MUTEX_INITIALIZER;  // Thread safety
static char             base_path[256] = {0};                   // Project base path (for trimming)
static size_t           base_path_len = 0;                      // Length of base path

//
// Initialize logging system
//
// Captures current working directory to enable filename trimming.
// Call once at program startup.
//

void log_init(void) {
	pthread_mutex_lock(&log_mutex);

	// Get the base path for trimming filenames (assumes CWD is project root)
	char* cwd = getcwd(NULL, 0);
	if (cwd) {
		snprintf(base_path, sizeof(base_path), "%s/", cwd);
		base_path_len = strlen(base_path);
		free(cwd);
	}

	pthread_mutex_unlock(&log_mutex);
}

//
// Set log level filter
//
// Only messages at or above this level will be printed.
// Levels: DEBUG < INFO < ERROR < FATAL
//

void log_set_level(log_level_t level) {
	pthread_mutex_lock(&log_mutex);
	current_log_level = level;
	pthread_mutex_unlock(&log_mutex);
}

//
// Get current log level
//

log_level_t log_get_level(void) {
	return current_log_level;
}

//
// Get trimmed filename (removes project base path)
//
// Examples:
//   /home/user/kappanhang/main.c  →  main.c
//   /tmp/foo/bar.c                →  bar
//
// Thread-safe via thread-local storage.
//

const char* log_get_trimmed_filename(const char* filepath) {
	if (!filepath) {
		return "unknown";
	}

	// If we have a base path, try to trim it
	if (base_path_len > 0 && strncmp(filepath, base_path, base_path_len) == 0) {
		return filepath + base_path_len;
	}

	// Otherwise just return the basename
	// Make a copy since basename() may modify the string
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

//
// Get current timestamp in ISO8601 format (YYYY-MM-DDTHH:MM:SS)
//

static void get_timestamp(char* buffer, size_t size) {
	time_t now = time(NULL);
	struct tm tm_info;   // localtime() shares one buffer between all threads

	localtime_r(&now, &tm_info);
	strftime(buffer, size, "%Y-%m-%dT%H:%M:%S", &tm_info);
}

//
// Generic log implementation
//
// Handles:
// - Log level filtering
// - Thread-safe output with mutex
// - Status bar clearing/restoration (if realtime status enabled)
// - Colored output with timestamp and source location
// - Variadic argument formatting
//

static void log_impl(log_level_t level, const char* file, int line,
                     const char* color, const char* level_str,
                     const char* fmt, va_list args) {
	// Filter out messages below current log level
	if (level < current_log_level) {
		return;
	}

	// Get timestamp
	char timestamp[32];
	get_timestamp(timestamp, sizeof(timestamp));

	// Get trimmed filename
	const char* trimmed_file = log_get_trimmed_filename(file);

	pthread_mutex_lock(&log_mutex);

	// Check realtime mode once and save result
	bool is_realtime = status_log_is_realtime();

	// If status log is in realtime mode, clear it first to avoid overlap
	if (is_realtime) {
		status_log_lock();
		status_log_clear_internal();
	}

	// Print log message with color: TIMESTAMP LEVEL
	fprintf(stderr, "%s%s %s", color, timestamp, level_str);

	// Print source location (filename and line for DEBUG/ERROR/FATAL)
	if (level == LOG_LEVEL_DEBUG || level == LOG_LEVEL_ERROR || level == LOG_LEVEL_FATAL) {
		fprintf(stderr, " %s@%d: ", trimmed_file, line);
	} else {
		fprintf(stderr, " %s: ", trimmed_file);
	}

	// Print the actual message
	vfprintf(stderr, fmt, args);
	fprintf(stderr, "%s\n", COLOR_RESET);
	fflush(stderr);

	// If status log is in realtime mode, restore it after our message
	if (is_realtime) {
		status_log_unlock();
		status_log_print();
	}

	pthread_mutex_unlock(&log_mutex);
}

//
// Log level implementations
//
// These are called via macros (log_print, log_debug, log_error, log_fatal)
// which automatically capture __FILE__ and __LINE__.
//

void log_print_impl(const char* file, int line, const char* fmt, ...) {
	va_list args;
	va_start(args, fmt);
	log_impl(LOG_LEVEL_INFO, file, line, COLOR_CYAN, "INFO", fmt, args);
	va_end(args);
}

void log_feedback_impl(const char* file, int line, const char* fmt, ...) {
	(void)file;
	(void)line;

	if (LOG_LEVEL_FEEDBACK < current_log_level)
		return;

	va_list args;
	va_start(args, fmt);

	pthread_mutex_lock(&log_mutex);

	bool is_realtime = status_log_is_realtime();
	if (is_realtime) {
		status_log_lock();
		status_log_clear_internal();
	}

	fprintf(stderr, "%s", COLOR_YELLOW);
	vfprintf(stderr, fmt, args);
	fprintf(stderr, "%s\n", COLOR_RESET);
	fflush(stderr);

	if (is_realtime) {
		status_log_unlock();
		status_log_print();
	}

	pthread_mutex_unlock(&log_mutex);

	va_end(args);
}

void log_debug_impl(const char* file, int line, const char* fmt, ...) {
	va_list args;
	va_start(args, fmt);
	log_impl(LOG_LEVEL_DEBUG, file, line, COLOR_GRAY, "DEBUG", fmt, args);
	va_end(args);
}

void log_error_impl(const char* file, int line, const char* fmt, ...) {
	va_list args;
	va_start(args, fmt);
	log_impl(LOG_LEVEL_ERROR, file, line, COLOR_RED, "ERROR", fmt, args);
	va_end(args);
}

void log_fatal_impl(const char* file, int line, const char* fmt, ...) {
	va_list args;
	va_start(args, fmt);
	log_impl(LOG_LEVEL_FATAL, file, line, COLOR_RED, "FATAL", fmt, args);
	va_end(args);
	exit(1);  // FATAL logs always terminate the program
}
