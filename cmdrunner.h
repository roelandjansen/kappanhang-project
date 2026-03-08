#ifndef KAPPANHANG_CMDRUNNER_H
#define KAPPANHANG_CMDRUNNER_H

#include <stdbool.h>
#include <sys/types.h>

//
// Command runner structure
//

typedef struct cmdrunner {
	char*           cmdline;                // Command line to execute
	pid_t           pid;                    // Process ID of running command
	bool            running;                // Is command currently running?
	bool            stop_requested;         // Stop requested flag
	pthread_t       thread;                 // Background thread
	pthread_mutex_t mutex;                  // Mutex for thread safety
} cmdrunner_t;

//
// Global command runners
//

extern cmdrunner_t g_run_cmd_runner;            // For -e/--exec command
extern cmdrunner_t g_serial_cmd_runner;         // For -o/--exec-serial command

//
// Command runner functions
//

void cmdrunner_init(cmdrunner_t* runner);                       // Initialize runner
void cmdrunner_deinit(cmdrunner_t* runner);                     // Deinitialize runner
void cmdrunner_start_if_needed(cmdrunner_t* runner, const char* cmdline);  // Start if not running
void cmdrunner_stop(cmdrunner_t* runner);                       // Stop running command
void cmdrunner_restart(cmdrunner_t* runner);                    // Kill and restart

//
// Convenience functions for global runners
//

void run_cmd_runner_start_if_needed(const char* cmdline);       // Start -e command
void run_cmd_runner_stop(void);                                 // Stop -e command
void serial_cmd_runner_start_if_needed(const char* cmdline);    // Start -o command
void serial_cmd_runner_stop(void);                              // Stop -o command

#endif // KAPPANHANG_CMDRUNNER_H
