#ifndef KAPPANHANG_SERIAL_PORT_H
#define KAPPANHANG_SERIAL_PORT_H

#include <stdbool.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

// Use the definition from serial_stream.h if it exists, otherwise define our own
#ifndef MAX_SERIAL_FRAME_LENGTH
#define MAX_SERIAL_FRAME_LENGTH 1024
#endif

// Serial port structure (PTY-based virtual serial port)
typedef struct serial_port {
    int master_fd;
    int slave_fd;
    char* pts_name;
    char* symlink;
    
    // Threads
    pthread_t read_thread;
    pthread_t write_thread;
    bool running;
    bool stop_requested;
    
    // Mutexes and conditions
    pthread_mutex_t read_mutex;
    pthread_cond_t read_cond;
    pthread_mutex_t write_mutex;
    pthread_cond_t write_cond;
    
    // Buffers
    uint8_t* read_buffer;
    size_t read_buffer_size;
    size_t read_buffer_len;
    
    uint8_t* write_buffer;
    size_t write_buffer_size;
    size_t write_buffer_len;
    
} serial_port_t;

// Global serial port
extern serial_port_t g_serial_port;

// Initialize serial port (creates PTY)
int serial_port_init_if_needed(const char* dev_name);

// Deinitialize serial port
void serial_port_deinit(void);

// Write data to serial port (non-blocking)
int serial_port_write(const uint8_t* data, size_t len);

// Read data from serial port (blocking with timeout)
int serial_port_read(uint8_t* data, size_t max_len, uint32_t timeout_ms);

#endif // KAPPANHANG_SERIAL_PORT_H
