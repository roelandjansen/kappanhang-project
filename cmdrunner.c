#include "cmdrunner.h"
#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <pthread.h>

//
// Command runner - execute external commands with lifecycle management
//
// Spawns external programs via fork/exec and monitors their lifecycle.
// Used for:
// - Run commands on connect (--exec)
// - Serial port creation hooks (--exec-serial)
//
// Features:
// - Background thread monitors process
// - Graceful shutdown (SIGTERM → SIGKILL)
// - Automatic restart on crash
// - Thread-safe process tracking
// - Simple space-separated argument parsing (no quote support)
//
// Global runners:
// - g_run_cmd_runner: Command run on connect
// - g_serial_cmd_runner: Command run when serial port created
//

#define START_CMD_DELAY_SEC 1  // Delay before starting command

//
// Global command runners
//

cmdrunner_t g_run_cmd_runner = {0};     // --exec command
cmdrunner_t g_serial_cmd_runner = {0};  // --exec-serial command

//
// Initialize command runner
//

void cmdrunner_init(cmdrunner_t* runner) {
	memset(runner, 0, sizeof(cmdrunner_t));
	pthread_mutex_init(&runner->mutex, NULL);
}

//
// Kill process gracefully (SIGTERM → wait → SIGKILL)
//

static void cmdrunner_kill_process(pid_t pid) {
	if (pid <= 0)
		return;

	// Try SIGTERM first (graceful shutdown)
	if (kill(pid, SIGTERM) == 0) {
		// Wait up to 1 second for graceful exit
		for (int i = 0; i < 10; i++) {
			int status;
			if (waitpid(pid, &status, WNOHANG) == pid)
				return;  // Process exited cleanly
			usleep(100000);  // 100ms
		}
	}

	// Force kill if still running
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
}

//
// Parse command line into argv array
//
// Simple space-separated parsing (does NOT handle quotes).
// Returns argv array with argc+1 elements (NULL-terminated).
//
// Example:
//   "cat /tmp/foo.txt" → argv = ["cat", "/tmp/foo.txt", NULL], argc = 2
//

static char** parse_cmdline(const char* cmdline, int* argc) {
	*argc = 0;

	char* copy = strdup(cmdline);
	if (!copy)
		return NULL;

	// Count arguments (first pass)
	char* token = strtok(copy, " ");
	while (token) {
		(*argc)++;
		token = strtok(NULL, " ");
	}

	if (*argc == 0) {
		free(copy);
		return NULL;
	}

	// Allocate argv (argc + 1 for NULL terminator)
	char** argv = calloc(*argc + 1, sizeof(char*));
	if (!argv) {
		free(copy);
		*argc = 0;
		return NULL;
	}

	// Parse again to fill argv (second pass)
	// Safe: copy was allocated via strdup(cmdline), same size
	size_t cmdline_len = strlen(cmdline);
	memcpy(copy, cmdline, cmdline_len + 1);  // +1 for null terminator
	int i = 0;
	token = strtok(copy, " ");
	while (token && i < *argc) {
		argv[i] = strdup(token);
		if (!argv[i]) {
			// Allocation failed, clean up
			for (int j = 0; j < i; j++)
				free(argv[j]);
			free(argv);
			free(copy);
			*argc = 0;
			return NULL;
		}
		i++;
		token = strtok(NULL, " ");
	}
	argv[*argc] = NULL;  // NULL-terminate for execvp

	free(copy);
	return argv;
}

//
// Free argv array
//

static void free_argv(char** argv, int argc) {
	if (!argv)
		return;
	for (int i = 0; i < argc; i++)
		free(argv[i]);
	free(argv);
}

//
// Command runner main loop (runs in background thread)
//
// Workflow:
// 1. Wait 1 second (START_CMD_DELAY_SEC)
// 2. Parse command line into argv
// 3. fork() + execvp() to run command
// 4. Monitor child process with waitpid()
// 5. Log exit status (exit code or signal)
// 6. Clean up on stop request
//

static void* cmdrunner_loop(void* arg) {
	cmdrunner_t* runner = (cmdrunner_t*)arg;

	while (!runner->stop_requested) {
		sleep(START_CMD_DELAY_SEC);

		if (runner->stop_requested)
			break;

		// Parse command line (argc is set to 0 on any error)
		int argc = 0;
		char** argv = parse_cmdline(runner->cmdline, &argc);
		if (!argv || argc == 0 || !argv[0]) {
			log_error("failed to parse command: %s", runner->cmdline);
			free_argv(argv, argc);
			break;
		}

		pid_t pid = fork();

		if (pid < 0) {
			// Fork failed
			log_error("failed to fork for command: %s", runner->cmdline);
			free_argv(argv, argc);
			break;

		} else if (pid == 0) {
			// Child process - exec the command
			execvp(argv[0], argv);

			// exec failed (only reached if execvp returns)
			fprintf(stderr, "failed to exec: %s\n", argv[0]);
			// _exit: the atexit handlers (terminal) are the parent's
			_exit(127);

		} else {
			// Parent process - argv not needed after fork
			free_argv(argv, argc);
			argv = NULL;

			// Update runner state
			pthread_mutex_lock(&runner->mutex);
			runner->pid = pid;
			runner->running = true;
			pthread_mutex_unlock(&runner->mutex);

			log_print("started: %s (pid %d)", runner->cmdline, pid);

			// Monitor child process
			int status;
			while (!runner->stop_requested) {
				// Under the mutex: once reaped, the pid may belong to another
				// process, and stop/restart must not kill that one
				pthread_mutex_lock(&runner->mutex);
				if (runner->pid != pid) {
					// Killed and reaped by stop or restart
					pthread_mutex_unlock(&runner->mutex);
					break;
				}
				pid_t result = waitpid(pid, &status, WNOHANG);
				if (result != 0) {
					runner->pid = 0;
					runner->running = false;
				}
				pthread_mutex_unlock(&runner->mutex);

				if (result == pid) {
					// Process exited
					if (WIFEXITED(status)) {
						int exit_code = WEXITSTATUS(status);
						if (exit_code != 0)
							log_error("command exited with code %d: %s",
							         exit_code, runner->cmdline);
					} else if (WIFSIGNALED(status)) {
						log_error("command killed by signal %d: %s",
						         WTERMSIG(status), runner->cmdline);
					}
					break;

				} else if (result < 0) {
					// waitpid error
					log_error("waitpid error for: %s", runner->cmdline);
					break;
				}

				usleep(100000);  // Poll every 100ms
			}

			// Clean up if still running (stop requested)
			pthread_mutex_lock(&runner->mutex);
			if (runner->pid > 0) {
				cmdrunner_kill_process(runner->pid);
				runner->pid = 0;
				runner->running = false;
			}
			pthread_mutex_unlock(&runner->mutex);
		}
	}

	return NULL;
}

//
// Start command if not already running
//
// Spawns background thread that forks/execs the command.
// No-op if:
// - cmdline is NULL, empty, or "-" (disabled)
// - Runner already has a thread
//

void cmdrunner_start_if_needed(cmdrunner_t* runner, const char* cmdline) {
	if (!runner || !cmdline || cmdline[0] == '\0' || strcmp(cmdline, "-") == 0)
		return;

	pthread_mutex_lock(&runner->mutex);

	// Already running?
	if (runner->running || runner->thread != 0) {
		pthread_mutex_unlock(&runner->mutex);
		return;
	}

	// Save command line and start thread
	free(runner->cmdline);
	runner->cmdline = strdup(cmdline);
	if (!runner->cmdline) {
		pthread_mutex_unlock(&runner->mutex);
		return;
	}
	runner->stop_requested = false;

	if (pthread_create(&runner->thread, NULL, cmdrunner_loop, runner) != 0) {
		log_error("failed to create thread for: %s", cmdline);
		free(runner->cmdline);
		runner->cmdline = NULL;
		runner->thread = 0;
		pthread_mutex_unlock(&runner->mutex);
		return;
	}

	pthread_mutex_unlock(&runner->mutex);
}

//
// Stop command runner
//
// Kills running process and joins background thread.
//

void cmdrunner_stop(cmdrunner_t* runner) {
	if (!runner)
		return;

	pthread_mutex_lock(&runner->mutex);

	if (runner->thread == 0) {
		pthread_mutex_unlock(&runner->mutex);
		return;
	}

	// Signal stop
	runner->stop_requested = true;

	// Kill process if running
	if (runner->pid > 0) {
		cmdrunner_kill_process(runner->pid);
		runner->pid = 0;
		runner->running = false;
	}

	pthread_t thread = runner->thread;
	runner->thread = 0;

	pthread_mutex_unlock(&runner->mutex);

	// Wait for thread to exit
	pthread_join(thread, NULL);

	free(runner->cmdline);
	runner->cmdline = NULL;
}

//
// Restart command
//
// Kills current process (if running) to trigger restart.
// The background thread will automatically respawn it.
//

void cmdrunner_restart(cmdrunner_t* runner) {
	if (!runner)
		return;

	pthread_mutex_lock(&runner->mutex);

	if (runner->pid > 0) {
		log_debug("restarting: %s", runner->cmdline);
		cmdrunner_kill_process(runner->pid);
		runner->pid = 0;
		runner->running = false;
	}

	pthread_mutex_unlock(&runner->mutex);
}

//
// Deinitialize command runner
//
// Stops runner, frees resources, destroys mutex.
//

void cmdrunner_deinit(cmdrunner_t* runner) {
	if (!runner)
		return;

	cmdrunner_stop(runner);

	if (runner->cmdline) {
		free(runner->cmdline);
		runner->cmdline = NULL;
	}

	pthread_mutex_destroy(&runner->mutex);
}

//
// Convenience functions for global runners
//

//
// --exec command (run on connect)
//

void run_cmd_runner_start_if_needed(const char* cmdline) {
	cmdrunner_start_if_needed(&g_run_cmd_runner, cmdline);
}

void run_cmd_runner_stop(void) {
	cmdrunner_stop(&g_run_cmd_runner);
}

//
// --exec-serial command (run when serial port created)
//

void serial_cmd_runner_start_if_needed(const char* cmdline) {
	cmdrunner_start_if_needed(&g_serial_cmd_runner, cmdline);
}

void serial_cmd_runner_stop(void) {
	cmdrunner_stop(&g_serial_cmd_runner);
}

