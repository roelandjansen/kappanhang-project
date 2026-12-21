#ifndef KAPPANHANG_RIGCTLD_H
#define KAPPANHANG_RIGCTLD_H

#include <stdbool.h>
#include <pthread.h>

//
// Rigctld server - Hamlib-compatible TCP server
//

#define RIGCTLD_PORT 4532                       // Default rigctld TCP port

//
// Hamlib error codes
//

#define RIGCTLD_NO_ERROR         0              // Success
#define RIGCTLD_INVALID_PARAM   -1              // Invalid parameter
#define RIGCTLD_UNSUPPORTED_CMD -11             // Unsupported command

//
// Rigctld server structure
//

typedef struct rigctld_server {
	int             listen_fd;              // Listen socket
	int             client_fd;              // Client socket
	bool            client_connected;       // Client connected?
	bool            client_thread_running;  // Client thread running?
	bool            client_thread_joinable; // Client thread created, not yet joined

	pthread_t       listen_thread;          // Listen thread
	pthread_t       client_thread;          // Client handler thread
	bool            running;                // Server running?
	bool            stop_requested;         // Stop requested?

	pthread_mutex_t mutex;                  // Mutex for thread safety
} rigctld_server_t;

//
// Global rigctld server
//

extern rigctld_server_t g_rigctld_server;

//
// Rigctld functions
//

int  rigctld_init_if_needed(void);              // Initialize rigctld server
void rigctld_deinit(void);                      // Deinitialize rigctld server

#endif // KAPPANHANG_RIGCTLD_H
