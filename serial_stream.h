#ifndef KAPPANHANG_SERIAL_STREAM_H
#define KAPPANHANG_SERIAL_STREAM_H

#include "stream_common.h"
#include "seqbuf.h"
#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#define MAX_SERIAL_FRAME_LENGTH 80
#define SERIAL_STREAM_PORT 50002
#define SERIAL_RX_SEQ_BUF_LENGTH_MS 100

// Serial stream structure
typedef struct serial_stream {
    stream_common_t common;
    
    uint16_t send_seq;
    
    // RX sequence buffer
    seq_buf_t* rx_seq_buf;
    
    // Received data tracking
    bool received_serial_data;
    uint16_t last_received_seq;
    
    // Frame assembly from serial port
    struct {
        uint8_t buffer[MAX_SERIAL_FRAME_LENGTH];
        size_t buffer_len;
        bool frame_started;
        time_t frame_timeout;
    } read_from_serial_port;
    
    // Thread control
    pthread_t thread;
    bool running;
    bool stop_requested;
    
} serial_stream_t;

// Global serial stream
extern serial_stream_t g_serial_stream;

// Initialize serial stream
int serial_stream_init(const char* dev_name);

// Deinitialize serial stream
void serial_stream_deinit(void);

// Send data to radio
int serial_stream_send(serial_stream_t* s, const uint8_t* data, size_t len);

#endif // KAPPANHANG_SERIAL_STREAM_H
