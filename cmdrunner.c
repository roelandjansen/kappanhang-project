#include "cmdrunner.h"
#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <pthread.h>

#define START_CMD_DELAY_SEC 1

// Global command runners
cmdrunner_t g_run_cmd_runner = {0};
cmdrunner_t g_serial_cmd_runner = {0};

// Initialize command runner
void cmdrunner_init(cmdrunner_t* runner) {
    memset(runner, 0, sizeof(cmdrunner_t));
    pthread_mutex_init(&runner->mutex, NULL);
}

// Kill process
static void cmdrunner_kill_process(pid_t pid) {
    if (pid <= 0)
        return;

    if (kill(pid, SIGTERM) == 0) {
        for (int i = 0; i < 10; i++) {
            int status;
            if (waitpid(pid, &status, WNOHANG) == pid)
                return;
            usleep(100000);
        }
    }

    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

// Parse command line into argv array
// Note: simple space-separated parsing, does not handle quotes
static char** parse_cmdline(const char* cmdline, int* argc) {
    *argc = 0;

    char* copy = strdup(cmdline);
    if (!copy)
        return NULL;

    // Count arguments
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

    // Parse again to fill argv
    strcpy(copy, cmdline);
    int i = 0;
    token = strtok(copy, " ");
    while (token && i < *argc) {
        argv[i] = strdup(token);
        if (!argv[i]) {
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
    argv[*argc] = NULL;

    free(copy);
    return argv;
}

// Free argv array
static void free_argv(char** argv, int argc) {
    if (!argv)
        return;
    for (int i = 0; i < argc; i++)
        free(argv[i]);
    free(argv);
}

// Run command loop
static void* cmdrunner_loop(void* arg) {
    cmdrunner_t* runner = (cmdrunner_t*)arg;

    while (!runner->stop_requested) {
        sleep(START_CMD_DELAY_SEC);

        if (runner->stop_requested)
            break;

        // Parse command line — argc is set to 0 inside parse_cmdline on any error
        int argc = 0;
        char** argv = parse_cmdline(runner->cmdline, &argc);
        if (!argv || argc == 0 || !argv[0]) {
            log_error("failed to parse command: %s", runner->cmdline);
            free_argv(argv, argc);
            break;
        }

        pid_t pid = fork();

        if (pid < 0) {
            log_error("failed to fork for command: %s", runner->cmdline);
            free_argv(argv, argc);
            break;

        } else if (pid == 0) {
            // Child process
            execvp(argv[0], argv);
            // exec failed
            fprintf(stderr, "failed to exec: %s\n", argv[0]);
            free_argv(argv, argc);
            exit(1);

        } else {
            // Parent process — argv not needed after fork
            free_argv(argv, argc);
            argv = NULL;

            pthread_mutex_lock(&runner->mutex);
            runner->pid = pid;
            runner->running = true;
            pthread_mutex_unlock(&runner->mutex);

            log_print("started: %s (pid %d)", runner->cmdline, pid);

            // Wait for process to exit or stop request
            int status;
            while (!runner->stop_requested) {
                pid_t result = waitpid(pid, &status, WNOHANG);

                if (result == pid) {
                    if (WIFEXITED(status)) {
                        int exit_code = WEXITSTATUS(status);
                        if (exit_code != 0)
                            log_error("command exited with code %d: %s",
                                     exit_code, runner->cmdline);
                    } else if (WIFSIGNALED(status)) {
                        log_error("command killed by signal %d: %s",
                                 WTERMSIG(status), runner->cmdline);
                    }

                    pthread_mutex_lock(&runner->mutex);
                    runner->pid = 0;
                    runner->running = false;
                    pthread_mutex_unlock(&runner->mutex);
                    break;

                } else if (result < 0) {
                    log_error("waitpid error for: %s", runner->cmdline);
                    break;
                }

                usleep(100000);
            }

            // Clean up if still running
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

// Start command if needed
void cmdrunner_start_if_needed(cmdrunner_t* runner, const char* cmdline) {
    if (!runner || !cmdline || cmdline[0] == '\0' || strcmp(cmdline, "-") == 0)
        return;

    pthread_mutex_lock(&runner->mutex);

    if (runner->running || runner->thread != 0) {
        pthread_mutex_unlock(&runner->mutex);
        return;
    }

    runner->cmdline = strdup(cmdline);
    runner->stop_requested = false;

    if (pthread_create(&runner->thread, NULL, cmdrunner_loop, runner) != 0) {
        log_error("failed to create thread for: %s", cmdline);
        free(runner->cmdline);
        runner->cmdline = NULL;
        pthread_mutex_unlock(&runner->mutex);
        return;
    }

    pthread_mutex_unlock(&runner->mutex);
}

// Stop command runner
void cmdrunner_stop(cmdrunner_t* runner) {
    if (!runner)
        return;

    pthread_mutex_lock(&runner->mutex);

    if (runner->thread == 0) {
        pthread_mutex_unlock(&runner->mutex);
        return;
    }

    runner->stop_requested = true;

    if (runner->pid > 0) {
        cmdrunner_kill_process(runner->pid);
        runner->pid = 0;
        runner->running = false;
    }

    pthread_t thread = runner->thread;
    runner->thread = 0;

    pthread_mutex_unlock(&runner->mutex);

    pthread_join(thread, NULL);
}

// Restart command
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

// Deinitialize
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

// Convenience functions for global runners
void run_cmd_runner_start_if_needed(const char* cmdline) {
    cmdrunner_start_if_needed(&g_run_cmd_runner, cmdline);
}

void run_cmd_runner_stop(void) {
    cmdrunner_stop(&g_run_cmd_runner);
}

void serial_cmd_runner_start_if_needed(const char* cmdline) {
    cmdrunner_start_if_needed(&g_serial_cmd_runner, cmdline);
}

void serial_cmd_runner_stop(void) {
    cmdrunner_stop(&g_serial_cmd_runner);
}

