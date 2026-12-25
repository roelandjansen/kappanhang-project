#ifndef KAPPANHANG_PKT7_H
#define KAPPANHANG_PKT7_H

#include "stream_common.h"
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

//
// Packet type 7 - ping/pong for latency measurement
//

//
// Timing constants
//

#define PKT7_SEND_INTERVAL_MS    3000           // Ping interval (3 seconds)
#define PKT7_TIMEOUT_DURATION_MS 15000          // Ping timeout (15 seconds, five pings)

//
// pkt7 handler structure
//

typedef struct pkt7 {
	uint16_t send_seq;                      // Outer sequence number
	uint16_t inner_send_seq;                // Inner sequence number

	//
	// Periodic sending
	//

	pthread_t thread;                       // Periodic send thread
	bool      thread_running;               // Thread running?
	bool      stop_requested;               // Stop requested?
	bool      check_ping_timeout;           // Check for ping timeout?

	//
	// Timing
	//

	struct timespec last_send_at;           // Last send timestamp
	time_t          timeout_at;             // Timeout timestamp
	uint32_t        latency_ms;             // Measured latency (ms)
	
	//
	// Latency baseline tracking (like wfview)
	//
	
	uint32_t        baseline_latency_ms;    // Learned baseline latency (exponential moving average)
	bool            baseline_valid;         // Baseline established?
	uint32_t        spike_count;            // Count of latency spikes above baseline

	//
	// Random source
	//

	int urandom_fd;                         // /dev/urandom fd (opened once at init)

	//
	// Thread synchronization
	//

	pthread_mutex_t mutex;                  // Mutex
	pthread_cond_t  cond;                   // Condition variable

} pkt7_t;

//
// pkt7 functions
//

void pkt7_init(pkt7_t* pkt);                                    // Initialize pkt7
void pkt7_deinit(pkt7_t* pkt);                                  // Deinitialize pkt7
bool pkt7_is_pkt7(const uint8_t* data, size_t len);            // Check if packet is pkt7
int  pkt7_handle(pkt7_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len);  // Handle received pkt7
int  pkt7_send(pkt7_t* pkt, stream_common_t* sc);              // Send pkt7 request
int  pkt7_send_reply(pkt7_t* pkt, stream_common_t* sc, const uint8_t* reply_id, uint16_t seq);  // Send pkt7 reply

//
// Periodic sending
//

void pkt7_start_periodic_send(pkt7_t* pkt, stream_common_t* sc,  // Start periodic ping
                               uint16_t first_seq_no, bool check_ping_timeout);
void pkt7_stop_periodic_send(pkt7_t* pkt);                      // Stop periodic ping

//
// Latency statistics
//

void pkt7_get_latency_stats(pkt7_t* pkt, uint32_t* current_ms,  // Get latency statistics
                             uint32_t* baseline_ms, uint32_t* spike_count);

//
// Global latency tracking
//

extern uint32_t g_control_stream_latency_ms;                    // Global control stream latency

#endif // KAPPANHANG_PKT7_H
