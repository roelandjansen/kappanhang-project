#ifndef KAPPANHANG_SERIAL_STREAM_H
#define KAPPANHANG_SERIAL_STREAM_H

#include "stream_common.h"
#include <stdint.h>
#include <stdbool.h>
#include <time.h>

//
// Serial stream - CI-V over UDP (port 50002)
//

#define MAX_SERIAL_FRAME_LENGTH 80              // Maximum CI-V frame length

//
// Serial stream context
//

typedef struct serial_stream {
	stream_common_t common;                 // Base stream (UDP socket, threads, etc.)
	uint16_t        send_seq;               // TX sequence number

	//
	// Frame assembly from serial port / TCP
	//

	struct {
		uint8_t buffer[MAX_SERIAL_FRAME_LENGTH];  // Frame buffer
		size_t  buffer_len;             // Current buffer length
		bool    frame_started;          // Frame in progress?
		time_t  frame_timeout;          // Frame timeout
	} read_from_serial_port;

	//
	// Thread control
	//

	pthread_t thread;                       // Serial read thread
	bool      running;                      // Thread running?
	bool      stop_requested;               // Stop requested?
	bool      ready;                        // Thread ready (first iteration complete)

} serial_stream_t;

//
// Global serial stream
//

extern serial_stream_t g_serial_stream;

//
// Serial stream functions
//

int  serial_stream_init(const char* dev_name);                  // Initialize serial stream
void serial_stream_deinit(void);                                // Deinitialize serial stream
int  serial_stream_send(serial_stream_t* s, const uint8_t* data, size_t len);  // Send CI-V data

#endif // KAPPANHANG_SERIAL_STREAM_H
