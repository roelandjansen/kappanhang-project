#include "pkt7.h"
#include "stream_common.h"
#include "log.h"
#include "status_log.h"
#include "civ_control.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

extern void report_error(const char* error_msg, bool need_wait);

//
// Packet type 7 (pkt7) - RS-BA1 ping/pong and latency measurement
//
// Pkt7 handles periodic ping packets and RTT (round-trip time) measurement.
// These are 21-byte packets sent every 100ms.
//
// Key responsibilities:
// - Periodic ping transmission (100ms interval)
// - Ping timeout detection (15 seconds without reply)
// - RTT latency measurement (control stream only)
// - Auto-reply to radio's ping requests
// - Independent sequence numbering (bypasses pkt0)
//
// Packet structure (21 bytes):
// [0]    = 0x15 (length)
// [1-5]  = 0x00 0x00 0x00 0x07 0x00 (type marker)
// [6-7]  = sequence number (outer, matches request/reply)
// [8-15] = local_sid + remote_sid
// [16]   = reply_flag (0x00 = request, 0x01 = reply)
// [17-20] = reply_id (random + inner_seq for request, echoed for reply)
//
// Sequence numbering:
// - Outer seq [6-7]: matches request/reply pairs
// - Inner seq [18-19]: incrementing counter in reply_id
// - Random byte [17]: entropy for reply_id
//
// Latency tracking:
// - Only for control stream (not serial/audio)
// - Running average: latency = (latency + new_rtt) / 2
// - Reported to status_log for display
//
// Timeout detection:
// - Optional (controlled by check_ping_timeout parameter)
// - 15-second timeout without reply logs error
// - Used for detecting connection loss
//
// CRITICAL: Pkt7 bypasses pkt0 tracking
// - Pkt7 manages its own sequence numbers at [6][7]
// - Must not go through pkt0_send_tracked_packet()
// - Uses stream_common_send_raw() directly
//

//
// Global control stream latency (ms)
//

uint32_t g_control_stream_latency_ms = 0;

//
// Initialize pkt7
//

void pkt7_init(pkt7_t* pkt) {
	memset(pkt, 0, sizeof(pkt7_t));
	pthread_mutex_init(&pkt->mutex, NULL);
	pthread_cond_init(&pkt->cond, NULL);
	pkt->urandom_fd = open("/dev/urandom", O_RDONLY);  // For random byte in reply_id
}

//
// Deinitialize pkt7
//

void pkt7_deinit(pkt7_t* pkt) {
	if (pkt->urandom_fd >= 0) {
		close(pkt->urandom_fd);
		pkt->urandom_fd = -1;
	}
	pthread_mutex_destroy(&pkt->mutex);
	pthread_cond_destroy(&pkt->cond);
}

//
// Check if packet is pkt7
//
// Pkt7: 21 bytes, type marker 0x00 0x00 0x00 0x07 0x00 at [1-5]
//

bool pkt7_is_pkt7(const uint8_t* data, size_t len) {
	return len == 21 && memcmp(&data[1], "\x00\x00\x00\x07\x00", 5) == 0;
}

//
// Calculate milliseconds difference between two timespecs
//

static uint32_t timespec_diff_ms(const struct timespec* start, const struct timespec* end) {
	int64_t diff_ms = ((int64_t)(end->tv_sec  - start->tv_sec)  * 1000)
	                + ((int64_t)(end->tv_nsec - start->tv_nsec) / 1000000);
	return (diff_ms > 0) ? (uint32_t)diff_ms : 0;
}

//
// Get random byte from /dev/urandom
//
// Falls back to rand() if urandom unavailable.
//

static uint8_t pkt7_get_random_byte(pkt7_t* pkt) {
	uint8_t byte;
	if (pkt->urandom_fd >= 0 && read(pkt->urandom_fd, &byte, 1) == 1)
		return byte;
	return rand() & 0xff;  // Fallback
}

//
// Send pkt7 (internal implementation)
//
// All pkt7 packets bypass pkt0 tracking — they manage their own seq numbers
// at [6][7] and must not go through pkt0 which would overwrite them.
//
// If reply_id is NULL: this is a new request
//   - Generate reply_id: [random] [inner_seq_lo] [inner_seq_hi] [0x06]
//   - reply_flag = 0x00
//   - Increment inner_send_seq
//
// If reply_id is provided: this is a reply
//   - Echo reply_id from request
//   - reply_flag = 0x01
//

static int pkt7_send_do(pkt7_t* pkt, stream_common_t* sc,
                        const uint8_t* reply_id, uint16_t seq, uint8_t rand_byte) {
	uint8_t reply_flag = 0x00;
	uint8_t reply_id_buf[4];

	if (!reply_id) {
		// New request - generate reply_id
		reply_id_buf[0] = rand_byte;
		reply_id_buf[1] = pkt->inner_send_seq & 0xff;
		reply_id_buf[2] = (pkt->inner_send_seq >> 8) & 0xff;
		reply_id_buf[3] = 0x06;
		pkt->inner_send_seq++;
		reply_id = reply_id_buf;
	} else {
		// Reply - echo reply_id from request
		reply_flag = 0x01;
	}

	// Build 21-byte pkt7
	uint8_t data[21] = {
		0x15, 0x00, 0x00, 0x00, 0x07, 0x00,  // Length + type marker
		seq & 0xff, (seq >> 8) & 0xff,        // Outer sequence number
		(sc->local_sid >> 24) & 0xff, (sc->local_sid >> 16) & 0xff,
		(sc->local_sid >> 8) & 0xff, sc->local_sid & 0xff,
		(sc->remote_sid >> 24) & 0xff, (sc->remote_sid >> 16) & 0xff,
		(sc->remote_sid >> 8) & 0xff, sc->remote_sid & 0xff,
		reply_flag,                           // 0x00 = request, 0x01 = reply
		reply_id[0], reply_id[1], reply_id[2], reply_id[3]
	};

	return stream_common_send_raw(sc, data, sizeof(data));
}

//
// Send pkt7 request (ping)
//

int pkt7_send(pkt7_t* pkt, stream_common_t* sc) {
	// Generate random byte outside critical section (read() may block)
	uint8_t rand_byte = pkt7_get_random_byte(pkt);

	pthread_mutex_lock(&pkt->mutex);
	clock_gettime(CLOCK_MONOTONIC, &pkt->last_send_at);  // For RTT calculation
	int result = pkt7_send_do(pkt, sc, NULL, pkt->send_seq, rand_byte);
	pkt->send_seq++;
	pthread_mutex_unlock(&pkt->mutex);

	return result;
}

//
// Send pkt7 reply (pong)
//
// Echoes reply_id from request and uses request's sequence number.
//

int pkt7_send_reply(pkt7_t* pkt, stream_common_t* sc,
                    const uint8_t* reply_id, uint16_t seq) {
	return pkt7_send_do(pkt, sc, reply_id, seq, 0);  // rand_byte unused for replies
}

//
// Handle received pkt7
//
// If request (reply_flag = 0x00): send reply
// If reply (reply_flag = 0x01): update latency and timeout
//

int pkt7_handle(pkt7_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len) {
	if (len != 21) return 0;

	uint16_t got_seq = data[6] | (data[7] << 8);

	if (data[16] == 0x00) {
		// Request from radio - always reply with echoed reply_id
		pkt7_send_reply(pkt, sc, &data[17], got_seq);
	} else {
		// Reply to our request - update latency/timeout
		pthread_mutex_lock(&pkt->mutex);

		// Reset timeout (if enabled)
		if (pkt->thread_running && pkt->check_ping_timeout)
			pkt->timeout_at = time(NULL) + (PKT7_TIMEOUT_DURATION_MS / 1000);

		// Calculate RTT latency (only if we have sent at least one ping)
		if (pkt->thread_running && pkt->last_send_at.tv_sec != 0) {
			struct timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);
			uint32_t rtt_ms = timespec_diff_ms(&pkt->last_send_at, &now);

			// Running average: latency = (latency + new_rtt) / 2
			pkt->latency_ms = (pkt->latency_ms == 0) ? rtt_ms
			                                          : (pkt->latency_ms + rtt_ms) / 2;

			// Baseline tracking with exponential moving average (like wfview)
			// Baseline learns the steady-state latency, excluding spikes
			#define BASELINE_MAX_DEVIATION_MS 200  // Don't learn spikes into baseline
			#define BASELINE_MAX_CLAMP_MS     2000 // Safety clamp
			
			if (!pkt->baseline_valid) {
				// First sample - initialize baseline
				pkt->baseline_latency_ms = rtt_ms;
				pkt->baseline_valid = true;
			} else {
				// Check if this sample is close to baseline (not a spike)
				int32_t deviation = (int32_t)rtt_ms - (int32_t)pkt->baseline_latency_ms;
				
				if (abs(deviation) < BASELINE_MAX_DEVIATION_MS) {
					// Normal latency - update baseline with EMA
					// EMA formula: new = (old * 31 + sample) / 32
					// This matches wfview's (baselineMs * 31 + pingLatenessMs) / 32
					pkt->baseline_latency_ms = (pkt->baseline_latency_ms * 31 + rtt_ms) / 32;
					
					// Clamp to safety limits
					if (pkt->baseline_latency_ms > BASELINE_MAX_CLAMP_MS)
						pkt->baseline_latency_ms = BASELINE_MAX_CLAMP_MS;
				} else if (deviation > 0) {
					// Spike detected (latency significantly above baseline)
					pkt->spike_count++;

					// Log first spike and every 100th thereafter
					if (pkt->spike_count == 1 || pkt->spike_count % 100 == 0) {
						log_print("ping latency spike: %u ms (baseline: %u ms, +%d ms)",
						         rtt_ms, pkt->baseline_latency_ms, deviation);
					}
				}
			}

			// Update global and status log
			g_control_stream_latency_ms = pkt->latency_ms;
			status_log_report_rtt_latency(pkt->latency_ms);
		}

		pthread_mutex_unlock(&pkt->mutex);
	}

	return 0;
}

//
// Periodic pkt7 send loop (background thread)
//
// Sends ping every 100ms.
// Checks for timeout every iteration (if enabled).
//

static void* pkt7_loop(void* arg) {
	stream_common_t* sc = (stream_common_t*)arg;
	pkt7_t* pkt = sc->pkt7;

	uint32_t interval_ms = PKT7_SEND_INTERVAL_MS;  // 100ms

	while (!pkt->stop_requested) {
		// Calculate timeout
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec  += interval_ms / 1000;
		ts.tv_nsec += (interval_ms % 1000) * 1000000;
		if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }

		// Wait for timeout or signal
		pthread_mutex_lock(&pkt->mutex);
		int result = pthread_cond_timedwait(&pkt->cond, &pkt->mutex, &ts);
		pthread_mutex_unlock(&pkt->mutex);

		if (pkt->stop_requested) break;

		// Check for ping timeout (if enabled)
		if (pkt->check_ping_timeout && pkt->timeout_at != 0) {
			if (time(NULL) >= pkt->timeout_at) {
				pkt->timeout_at = 0;  // Only report once
				if (g_civ_control.powered_off)
					log_debug("%s: ping timeout, rig is switched off", sc->name);
				else
					report_error("connection lost: no ping reply from the radio", true);
			}
		}

		// Send periodic ping
		if (result == ETIMEDOUT) {
			if (pkt7_send(pkt, sc) != 0)
				log_error("%s: failed to send pkt7", sc->name);
		}
	}

	return NULL;
}

//
// Start periodic pkt7 send
//
// Parameters:
// - first_seq_no: Initial outer sequence number
// - check_ping_timeout: Enable timeout detection (15s)
//

void pkt7_start_periodic_send(pkt7_t* pkt, stream_common_t* sc,
                               uint16_t first_seq_no, bool check_ping_timeout) {
	pthread_mutex_lock(&pkt->mutex);

	pkt->send_seq = first_seq_no;      // Outer sequence
	pkt->inner_send_seq = 0x8304;      // Inner sequence (magic start value)
	pkt->check_ping_timeout = check_ping_timeout;
	pkt->stop_requested = false;
	pkt->thread_running = true;

	// Initialize timeout (if enabled)
	if (check_ping_timeout)
		pkt->timeout_at = time(NULL) + (PKT7_TIMEOUT_DURATION_MS / 1000);

	pthread_mutex_unlock(&pkt->mutex);

	// Start background thread
	if (pthread_create(&pkt->thread, NULL, pkt7_loop, sc) != 0) {
		log_error("failed to create pkt7 thread");
		pkt->thread_running = false;
	}
}

//
// Stop periodic pkt7 send
//
// Signal must be sent while holding mutex to avoid race condition.
//

void pkt7_stop_periodic_send(pkt7_t* pkt) {
	if (!pkt->thread_running) return;

	pthread_mutex_lock(&pkt->mutex);
	pkt->stop_requested = true;
	pthread_cond_signal(&pkt->cond);  // Wake up thread
	pthread_mutex_unlock(&pkt->mutex);

	pthread_join(pkt->thread, NULL);
	pkt->thread_running = false;
}

//
// Get latency statistics
//
// Returns current RTT, baseline latency, and spike count.
// Thread-safe.
//

void pkt7_get_latency_stats(pkt7_t* pkt, uint32_t* current_ms,
                             uint32_t* baseline_ms, uint32_t* spike_count) {
	pthread_mutex_lock(&pkt->mutex);
	
	if (current_ms)
		*current_ms = pkt->latency_ms;
	if (baseline_ms)
		*baseline_ms = pkt->baseline_valid ? pkt->baseline_latency_ms : 0;
	if (spike_count)
		*spike_count = pkt->spike_count;
	
	pthread_mutex_unlock(&pkt->mutex);
}
