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
    if (pid <= 0) {
        return;
    }
    
    // Try graceful termination first
    if (kill(pid, SIGTERM) == 0) {
        // Wait up to 1 second for graceful exit
        for (int i = 0; i < 10; i++) {
            int status;
            if (waitpid(pid, &status, WNOHANG) == pid) {
                return;  // Process exited
            }
            usleep(100000);  // 100ms
        }
    }
    
    // Force kill
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

// Parse command line into argv array
static char** parse_cmdline(const char* cmdline, int* argc) {
    // Simple space-separated parsing
    // Note: Doesn't handle quotes properly, but good enough for simple commands
    
    char* copy = strdup(cmdline);
    if (!copy) {
        return NULL;
    }
    
    // Count arguments
    *argc = 0;
    char* token = strtok(copy, " ");
    while (token) {
        (*argc)++;
        token = strtok(NULL, " ");
    }
    
    // Allocate argv (need argc + 1 for NULL terminator)
    char** argv = calloc(*argc + 1, sizeof(char*));
    if (!argv) {
        free(copy);
        return NULL;
    }
    
    // Parse again to fill argv
    strcpy(copy, cmdline);  // strtok modified it
    int i = 0;
    token = strtok(copy, " ");
    while (token && i < *argc) {
        argv[i] = strdup(token);
        i++;
        token = strtok(NULL, " ");
    }
    argv[*argc] = NULL;  // NULL terminator
    
    free(copy);
    return argv;
}

// Free argv array
static void free_argv(char** argv, int argc) {
    if (!argv) {
        return;
    }
    
    for (int i = 0; i < argc; i++) {
        free(argv[i]);
    }
    free(argv);
}

// Run command loop
static void* cmdrunner_loop(void* arg) {
    cmdrunner_t* runner = (cmdrunner_t*)arg;
    
    while (!runner->stop_requested) {
        // Wait before starting
        sleep(START_CMD_DELAY_SEC);
        
        if (runner->stop_requested) {
            break;
        }
        
        // Parse command line
        int argc;
        char** argv = parse_cmdline(runner->cmdline, &argc);
        if (!argv || argc == 0) {
            log_error("failed to parse command: %s", runner->cmdline);
            break;
        }
        
        // Fork and exec
        pid_t pid = fork();
        
        if (pid < 0) {
            // Fork failed
            log_error("failed to fork for command: %s", runner->cmdline);
            free_argv(argv, argc);
            break;
            
        } else if (pid == 0) {
            // Child process
            execvp(argv[0], argv);
            
            // If exec fails
            fprintf(stderr, "failed to exec: %s\n", argv[0]);
            exit(1);
            
        } else {
            // Parent process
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
                    // Process exited
                    if (WIFEXITED(status)) {
                        int exit_code = WEXITSTATUS(status);
                        if (exit_code != 0) {
                            log_error("command exited with code %d: %s", 
                                     exit_code, runner->cmdline);
                        }
                    } else if (WIFSIGNALED(status)) {
                        int sig = WTERMSIG(status);
                        log_error("command killed by signal %d: %s", 
                                 sig, runner->cmdline);
                    }
                    
                    pthread_mutex_lock(&runner->mutex);
                    runner->pid = 0;
                    runner->running = false;
                    pthread_mutex_unlock(&runner->mutex);
                    
                    break;  // Exit inner loop, will restart after delay
                    
                } else if (result < 0) {
                    // Error
                    log_error("waitpid error for: %s", runner->cmdline);
                    break;
                }
                
                // Still running, sleep a bit
                usleep(100000);  // 100ms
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
        
        free_argv(argv, argc);
    }
    
    return NULL;
}

// Start command if needed
void cmdrunner_start_if_needed(cmdrunner_t* runner, const char* cmdline) {
    if (!runner || !cmdline || cmdline[0] == '\0' || strcmp(cmdline, "-") == 0) {
        return;
    }
    
    pthread_mutex_lock(&runner->mutex);
    
    // Already running?
    if (runner->running || runner->thread != 0) {
        pthread_mutex_unlock(&runner->mutex);
        return;
    }
    
    // Store command line
    runner->cmdline = strdup(cmdline);
    runner->stop_requested = false;
    
    // Start thread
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
    if (!runner) {
        return;
    }
    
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
    
    // Wait for thread
    pthread_join(thread, NULL);
}

// Restart command
void cmdrunner_restart(cmdrunner_t* runner) {
    if (!runner) {
        return;
    }
    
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
    if (!runner) {
        return;
    }
    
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
