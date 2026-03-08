#ifndef KAPPANHANG_PKT0_H
#define KAPPANHANG_PKT0_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

//
// Forward declaration
//

typedef struct stream_common stream_common_t;

//
// Packet type 0 - idle/keepalive packets
//

//
// Timing constants
//

#define PKT0_DEFAULT_SEND_INTERVAL_MS 100       // Normal send interval (100ms)
#define PKT0_IDLE_AFTER_MS            1000      // Go idle after 1 second of no activity
#define PKT0_IDLE_SEND_INTERVAL_MS    1000      // Idle send interval (1 second)

//
// TX sequence buffer (stores sent packets for retransmission)
//

typedef struct {
	uint8_t**       packets;                // Packet data pointers
	size_t*         packet_lens;            // Packet lengths
	uint16_t*       seq_nums;               // Sequence numbers
	time_t*         added_at;               // Timestamps (for purging old entries)
	size_t          capacity;               // Buffer capacity
	size_t          count;                  // Current count
	pthread_mutex_t mutex;                  // Mutex
} tx_seq_buf_t;

//
// pkt0 handler structure
//

typedef struct pkt0 {
	uint16_t        send_seq;               // Send sequence number
	pthread_mutex_t mutex;                  // Mutex

	//
	// Periodic sending
	//

	pthread_t       thread;                 // Periodic send thread
	bool            thread_running;         // Thread running?
	bool            stop_requested;         // Stop requested?
	bool            interval_reset_requested;  // Reset interval?
	pthread_cond_t  cond;                   // Condition variable

	time_t          last_tracked_sent_at;   // Last tracked packet timestamp

	//
	// TX buffer for retransmission
	//

	tx_seq_buf_t    tx_seq_buf;             // TX sequence buffer

} pkt0_t;

//
// pkt0 functions
//

void pkt0_init(pkt0_t* pkt, stream_common_t* sc);              // Initialize pkt0
void pkt0_deinit(pkt0_t* pkt);                                  // Deinitialize pkt0
bool pkt0_is_pkt0(const uint8_t* data, size_t len);            // Check if packet is pkt0
bool pkt0_is_idle_pkt0(const uint8_t* data, size_t len);       // Check if packet is idle pkt0
int  pkt0_handle(pkt0_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len);  // Handle received pkt0

//
// Packet sending
//

int pkt0_send_tracked_packet(pkt0_t* pkt, stream_common_t* sc, uint8_t* data, size_t len);  // Send tracked (buffered)
int pkt0_send_idle(pkt0_t* pkt, stream_common_t* sc, bool tracked, uint16_t seq_if_untracked);  // Send idle

//
// Periodic sending
//

void pkt0_start_periodic_send(pkt0_t* pkt, stream_common_t* sc);  // Start periodic sending
void pkt0_stop_periodic_send(pkt0_t* pkt);                      // Stop periodic sending

//
// Retransmission
//

int pkt0_retransmit_range(pkt0_t* pkt, stream_common_t* sc, uint16_t start, uint16_t end);  // Retransmit range

//
// TX sequence buffer functions
//

void     tx_seq_buf_init(tx_seq_buf_t* buf, size_t capacity);   // Initialize buffer
void     tx_seq_buf_deinit(tx_seq_buf_t* buf);                  // Deinitialize buffer
void     tx_seq_buf_add(tx_seq_buf_t* buf, uint16_t seq_num, const uint8_t* data, size_t len);  // Add packet
uint8_t* tx_seq_buf_get(tx_seq_buf_t* buf, uint16_t seq_num, size_t* out_len);  // Get packet for retransmit

#endif // KAPPANHANG_PKT0_H
