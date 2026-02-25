#ifndef KAPPANHANG_RIGCTLD_H
#define KAPPANHANG_RIGCTLD_H

#include <stdbool.h>
#include <pthread.h>

#define RIGCTLD_PORT 4532

// Hamlib error codes
#define RIGCTLD_NO_ERROR       0
#define RIGCTLD_INVALID_PARAM  -1
#define RIGCTLD_UNSUPPORTED_CMD -11

// Rigctld server structure
typedef struct rigctld_server {
    int listen_fd;
    int client_fd;
    bool client_connected;
    bool client_thread_running;

    pthread_t listen_thread;
    pthread_t client_thread;
    bool running;
    bool stop_requested;

    pthread_mutex_t mutex;
} rigctld_server_t;

// Global rigctld server
extern rigctld_server_t g_rigctld_server;

// Initialize rigctld server
int rigctld_init_if_needed(void);

// Deinitialize rigctld server
void rigctld_deinit(void);

#endif // KAPPANHANG_RIGCTLD_H
