#ifndef KAPPANHANG_SERIAL_STREAM_H
#define KAPPANHANG_SERIAL_STREAM_H
#include "stream_common.h"
#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#define MAX_SERIAL_FRAME_LENGTH 80
typedef struct serial_stream {
    stream_common_t common;
    uint16_t send_seq;
    // Frame assembly from serial port / TCP
    struct {
        uint8_t buffer[MAX_SERIAL_FRAME_LENGTH];
        size_t  buffer_len;
        bool    frame_started;
        time_t  frame_timeout;
    } read_from_serial_port;
    // Thread control
    pthread_t thread;
    bool      running;
    bool      stop_requested;
    bool      ready;  // set by loop thread on first iteration, polled by init
} serial_stream_t;
extern serial_stream_t g_serial_stream;
int  serial_stream_init(const char* dev_name);
void serial_stream_deinit(void);
int  serial_stream_send(serial_stream_t* s, const uint8_t* data, size_t len);
#endif // KAPPANHANG_SERIAL_STREAM_H
