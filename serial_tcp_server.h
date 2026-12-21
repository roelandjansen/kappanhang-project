#ifndef KAPPANHANG_SERIAL_TCP_SERVER_H
#define KAPPANHANG_SERIAL_TCP_SERVER_H

#include <stdbool.h>
#include <pthread.h>
#include <stdint.h>
#include <stddef.h>

//
// Serial TCP server - exposes serial stream on TCP port
//

#define SERIAL_TCP_PORT 4533                    // Default TCP port

//
// Serial TCP server structure
//

typedef struct serial_tcp_server {
	int             listen_fd;              // Listen socket
	int             client_fd;              // Client socket
	bool            client_connected;       // Client connected?
	bool            client_thread_running;  // Client thread running?
	bool            client_thread_joinable; // Client thread created, not yet joined

	pthread_t       listen_thread;          // Listen thread
	pthread_t       client_thread;          // Client handler thread
	bool            running;                // Server running?
	bool            stop_requested;         // Stop requested?

	pthread_mutex_t client_mutex;           // Client mutex
	pthread_cond_t  from_client_cond;       // From client condition
	pthread_cond_t  to_client_cond;         // To client condition

	uint8_t*        from_client_buffer;     // From client buffer
	size_t          from_client_len;        // From client buffer length
	size_t          from_client_size;       // From client buffer size

	uint8_t*        to_client_buffer;       // To client buffer
	size_t          to_client_len;          // To client buffer length
	size_t          to_client_size;         // To client buffer size

} serial_tcp_server_t;

//
// Global serial TCP server
//

extern serial_tcp_server_t g_serial_tcp_server;

//
// Serial TCP server functions
//

int  serial_tcp_server_init_if_needed(void);                    // Initialize if needed
void serial_tcp_server_deinit(void);                            // Deinitialize global TCP server
bool serial_tcp_server_is_client_connected(void);               // Check if client connected
int  serial_tcp_server_write_to_client(const uint8_t* data, size_t len);  // Write to client
int  serial_tcp_server_read_from_client(uint8_t* data, size_t max_len, uint32_t timeout_ms);  // Read from client

#endif // KAPPANHANG_SERIAL_TCP_SERVER_H
