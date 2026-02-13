#ifndef KAPPANHANG_CMDRUNNER_H
#define KAPPANHANG_CMDRUNNER_H

#include <stdbool.h>
#include <sys/types.h>

// Command runner structure
typedef struct cmdrunner {
    char* cmdline;
    pid_t pid;
    bool running;
    bool stop_requested;
    pthread_t thread;
    pthread_mutex_t mutex;
} cmdrunner_t;

// Global command runners
extern cmdrunner_t g_run_cmd_runner;
extern cmdrunner_t g_serial_cmd_runner;

// Start command if needed (non-blocking)
void cmdrunner_start_if_needed(cmdrunner_t* runner, const char* cmdline);

// Stop command runner
void cmdrunner_stop(cmdrunner_t* runner);

// Restart command (kill and restart)
void cmdrunner_restart(cmdrunner_t* runner);

// Initialize/deinitialize
void cmdrunner_init(cmdrunner_t* runner);
void cmdrunner_deinit(cmdrunner_t* runner);

// Convenience functions for global runners
void run_cmd_runner_start_if_needed(const char* cmdline);
void run_cmd_runner_stop(void);
void serial_cmd_runner_start_if_needed(const char* cmdline);
void serial_cmd_runner_stop(void);

#endif // KAPPANHANG_CMDRUNNER_H
