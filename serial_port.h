#ifndef KAPPANHANG_SERIAL_PORT_H
#define KAPPANHANG_SERIAL_PORT_H

#include <stdbool.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

//
// Use definition from serial_stream.h if exists, otherwise define our own
//

#ifndef MAX_SERIAL_FRAME_LENGTH
#define MAX_SERIAL_FRAME_LENGTH 1024
#endif

//
// Serial port (PTY) - creates /dev/pts/N virtual serial device
//

typedef struct serial_port {
	int master_fd;                          // Master PTY file descriptor
	int slave_fd;                           // Slave PTY file descriptor
	char* pts_name;                         // PTY name
	char* symlink;                          // Symlink path

	//
	// Threads
	//

	pthread_t read_thread;                  // Read thread
	pthread_t write_thread;                 // Write thread
	bool      running;                      // Threads running?
	bool      stop_requested;               // Stop requested?

	//
	// Mutexes and conditions
	//

	pthread_mutex_t read_mutex;             // Read mutex
	pthread_cond_t  read_cond;              // Read condition variable
	pthread_mutex_t write_mutex;            // Write mutex
	pthread_cond_t  write_cond;             // Write condition variable

	//
	// Buffers
	//

	uint8_t* read_buffer;                   // Read buffer
	size_t   read_buffer_size;              // Read buffer size
	size_t   read_buffer_len;               // Read buffer length

	uint8_t* write_buffer;                  // Write buffer
	size_t   write_buffer_size;             // Write buffer size
	size_t   write_buffer_len;              // Write buffer length

} serial_port_t;

//
// Global serial port
//

extern serial_port_t g_serial_port;

//
// Serial port functions
//

int  serial_port_init_if_needed(const char* dev_name);  // Initialize serial port (creates PTY)
void serial_port_deinit(void);                          // Deinitialize serial port
int  serial_port_write(const uint8_t* data, size_t len);  // Write data (non-blocking)
int  serial_port_read(uint8_t* data, size_t max_len, uint32_t timeout_ms);  // Read data (blocking with timeout)

#endif // KAPPANHANG_SERIAL_PORT_H
