#ifndef KAPPANHANG_CONTROL_STREAM_H
#define KAPPANHANG_CONTROL_STREAM_H

#include "common.h"
#include "stream_common.h"
#include "serial_stream.h"
#include "audio_stream.h"
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

//
// Control stream - RS-BA1 control protocol (port 50001)
//

//
// Timing constants
//

#define REAUTH_INTERVAL_SEC 60                  // Reauth interval (1 minute)
#define REAUTH_TIMEOUT_SEC  3                   // Reauth timeout (3 seconds)

//
// Control stream context
//

typedef struct control_stream {
	stream_common_t common;                 // Base stream (UDP socket, threads, etc.)
	bool session_ended;                     // Taken over by another client or login refused: do not reconnect
	serial_stream_t* serial;                // Serial stream pointer
	audio_stream_t*  audio;                 // Audio stream pointer

	//
	// Threading
	//

	pthread_t       loop_thread;            // Control loop thread
	pthread_mutex_t mutex;                  // Mutex
	bool            deinit_needed;          // Deinitialize requested?
	bool            deinitializing;         // Currently deinitializing?

	//
	// Authentication state
	//

	uint16_t auth_inner_send_seq;           // Auth inner sequence number
	uint8_t  auth_id[6];                    // Auth ID
	bool     got_auth_id;                   // Received auth ID?
	bool     auth_ok;                       // Authentication OK?

	uint8_t  a8_reply_id[16];               // A8 reply ID
	bool     got_a8_reply_id;               // Received A8 reply ID?

	bool     serial_and_audio_stream_opened;  // Streams opened?

	//
	// Radio info
	//

	char     device_name[32];               // Radio model name (e.g., "IC-7851")

	//
	// Timers
	//

	time_t   request_serial_audio_timeout;  // Serial/audio request timeout
	time_t   reauth_timeout;                // Reauth timeout

} control_stream_t;

//
// Control stream functions
//

control_stream_t* control_stream_create(void);                  // Create control stream
void              control_stream_destroy(control_stream_t* s);  // Destroy control stream
int               control_stream_init(control_stream_t* s);     // Initialize control stream
void              control_stream_deinit(control_stream_t* s);   // Deinitialize control stream

//
// Packet functions
//

int control_stream_send_pkt_login(control_stream_t* s);         // Send login packet
int control_stream_send_pkt_auth(control_stream_t* s, uint8_t magic);  // Send auth packet
int control_stream_send_request_serial_and_audio(control_stream_t* s);  // Request serial/audio streams
int control_stream_handle_read(control_stream_t* s, const uint8_t* data, size_t len);  // Handle received packet

#endif // KAPPANHANG_CONTROL_STREAM_H
