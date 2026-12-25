#ifndef KAPPANHANG_STREAM_COMMON_H
#define KAPPANHANG_STREAM_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include <netinet/in.h>
#include <pthread.h>
#include "common.h"

//
// Forward declarations
//

typedef struct pkt0 pkt0_t;
typedef struct pkt7 pkt7_t;

typedef void (*stream_read_callback_t)(void* user_data, const uint8_t* data, size_t len);

//
// Stream common - base UDP stream handler
//

typedef struct stream_common {
	char*              name;                // Stream name ("control", "serial", "audio")
	int                port;                // UDP port number
	int                sock_fd;             // Socket file descriptor
	struct sockaddr_in server_addr;         // Server address
	bool               connected;           // Connected?

	//
	// Session IDs
	//

	uint32_t local_sid;                     // Local session ID
	uint32_t remote_sid;                    // Remote session ID
	bool     got_remote_sid;                // Received remote session ID?

	//
	// Packet handlers
	//

	pkt0_t* pkt0;                           // Packet type 0 handler (idle/keepalive)
	pkt7_t* pkt7;                           // Packet type 7 handler (ping/pong)

	//
	// Read thread
	//

	pthread_t       read_thread;            // UDP read thread
	pthread_mutex_t read_mutex;             // Read mutex
	bool            read_thread_running;    // Thread running?
	bool            reader_close_needed;    // Close reader?

	//
	// Read queue (simple ring buffer)
	//

	uint8_t**       read_queue;             // Queue of packet data pointers
	size_t*         read_queue_lens;        // Queue of packet lengths
	size_t          read_queue_capacity;    // Queue capacity
	size_t          read_queue_head;        // Queue head index
	size_t          read_queue_tail;        // Queue tail index
	pthread_cond_t  read_queue_cond;        // Queue condition variable

	//
	// Read callback (for control_stream to handle packets)
	//

	stream_read_callback_t read_callback;    // Set with stream_common_set_read_callback()
	void* read_callback_user_data;

} stream_common_t;

//
// Stream lifecycle
//

int  stream_common_init(stream_common_t* sc, const char* name, int port);  // Initialize stream
void stream_common_set_read_callback(stream_common_t* sc,
                                      stream_read_callback_t callback, void* user_data);
void stream_common_stop_reader(stream_common_t* sc);            // Join reader, keep socket
void stream_common_deinit(stream_common_t* sc);                 // Deinitialize stream
int  stream_common_start(stream_common_t* sc);                  // Start stream (connect and read)

//
// Data transmission
//

int stream_common_send(stream_common_t* sc, const uint8_t* data, size_t len);  // Send (tracked via pkt0)
int stream_common_send_raw(stream_common_t* sc, const uint8_t* data, size_t len);  // Send raw (no tracking)

//
// Data reception
//

int stream_common_read(stream_common_t* sc, uint8_t* buf, size_t buf_size,  // Read from queue (blocking)
                       size_t* out_len, uint32_t timeout_ms);
int stream_common_read_queue_get(stream_common_t* sc, uint8_t* buffer,  // Read queue operation
                                  size_t max_len, size_t* out_len, uint32_t timeout_ms);

//
// Packet reception helpers
//

uint8_t* stream_common_try_receive_packet(stream_common_t* sc, uint32_t timeout_ms,  // Try receive specific packet
                                          size_t packet_length, size_t match_start_byte,
                                          const uint8_t* match_bytes, size_t match_len);
int      stream_common_expect(stream_common_t* sc, size_t expected_len,  // Wait for specific packet
                         const uint8_t* expected_prefix, size_t prefix_len,
                         uint8_t* out_buf, size_t out_buf_size);

//
// Protocol packets
//

int stream_common_send_pkt3(stream_common_t* sc);               // Send pkt3 (session request)
int stream_common_wait_for_pkt4_answer(stream_common_t* sc);    // Wait for pkt4 (session reply)
int stream_common_send_pkt6(stream_common_t* sc);               // Send pkt6 (disconnect request)
int stream_common_wait_for_pkt6_answer(stream_common_t* sc);    // Wait for pkt6 reply

//
// Retransmit requests
//

int stream_common_send_retransmit_request(stream_common_t* sc, uint16_t seq_num);  // Request single packet
int stream_common_send_retransmit_request_for_ranges(stream_common_t* sc,  // Request ranges
                                                     const seq_num_range_t* ranges,
                                                     size_t range_count);
int stream_common_request_retransmit(stream_common_t* sc, seq_num_range_t range);  // Request retransmit

//
// Disconnect
//

int stream_common_send_disconnect(stream_common_t* sc);         // Send disconnect

//
// Utilities
//

uint16_t seq_num_range_get_diff(seq_num_range_t range, uint16_t wrap_at);  // Get seq number diff (with wrap)

#endif // KAPPANHANG_STREAM_COMMON_H
