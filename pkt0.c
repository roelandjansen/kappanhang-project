#include "pkt0.h"
#include "stream_common.h"
#include "log.h"
#include "netstat.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

//
// Packet type 0 (pkt0) - RS-BA1 control/keepalive protocol
//
// Pkt0 handles session keepalive and reliable delivery for RS-BA1 streams.
// These are small control packets (16 bytes for idle, up to 256 bytes max).
//
// Key responsibilities:
// - Periodic idle packet transmission (keepalive)
// - Retransmit buffer management (3-second window)
// - Retransmit request handling (single packet or range)
// - Sequence number assignment for outbound packets
// - Adaptive idle interval (100ms normal, 1000ms when idle)
//
// Packet formats:
// - Idle:   0x10 0x00 0x00 0x00 0x00 0x00 [seq] [sid] [remote_sid]
// - Single: 0x10 0x00 0x00 0x00 0x01 0x00 [seq] ...
// - Range:  0x18 0x00 0x00 0x00 0x01 0x00 ... [ranges]
//
// Retransmit buffer:
// - Circular buffer, capacity 100 packets
// - 3-second retention (auto-purge old entries)
// - Thread-safe with mutex
// - Stores full packet data for retransmission
//
// Idle intervals:
// - Default: 100ms (when actively sending data)
// - Idle: 1000ms (after 100ms of no data packets)
// - Resets to default on any tracked packet send
//
// Thread safety:
// - TX buffer: mutex protected
// - Periodic send: dedicated background thread
// - Condition variable for interval reset
//

//
// TX sequence buffer - stores sent packets for retransmission
//

//
// Initialize TX sequence buffer
//

void tx_seq_buf_init(tx_seq_buf_t* buf, size_t capacity) {
	buf->capacity = capacity;
	buf->count = 0;
	buf->packets = calloc(capacity, sizeof(uint8_t*));
	buf->packet_lens = calloc(capacity, sizeof(size_t));
	buf->seq_nums = calloc(capacity, sizeof(uint16_t));
	buf->added_at = calloc(capacity, sizeof(time_t));
	pthread_mutex_init(&buf->mutex, NULL);
}

//
// Deinitialize TX sequence buffer
//

void tx_seq_buf_deinit(tx_seq_buf_t* buf) {
	if (!buf) return;

	pthread_mutex_lock(&buf->mutex);

	// Free all buffered packets
	for (size_t i = 0; i < buf->capacity; i++) {
		if (buf->packets[i]) {
			free(buf->packets[i]);
			buf->packets[i] = NULL;
		}
	}

	free(buf->packets);
	free(buf->packet_lens);
	free(buf->seq_nums);
	free(buf->added_at);
	buf->packets = NULL;

	pthread_mutex_unlock(&buf->mutex);
	pthread_mutex_destroy(&buf->mutex);
}

//
// Add packet to TX buffer
//
// Circular buffer behavior: oldest entry overwritten when full.
// Auto-purges entries older than 3 seconds.
//

void tx_seq_buf_add(tx_seq_buf_t* buf, uint16_t seq_num, const uint8_t* data, size_t len) {
	pthread_mutex_lock(&buf->mutex);

	// Calculate slot (circular buffer)
	size_t idx = buf->count % buf->capacity;

	// Free old packet in this slot
	if (buf->packets[idx]) {
		free(buf->packets[idx]);
	}

	// Store new packet
	buf->packets[idx] = malloc(len);
	if (buf->packets[idx]) {
		memcpy(buf->packets[idx], data, len);
		buf->packet_lens[idx] = len;
		buf->seq_nums[idx] = seq_num;
		buf->added_at[idx] = time(NULL);
	}

	buf->count++;

	// Purge old entries (older than 3 seconds)
	time_t now = time(NULL);
	for (size_t i = 0; i < buf->capacity; i++) {
		if (buf->packets[i] && (now - buf->added_at[i]) > 3) {
			free(buf->packets[i]);
			buf->packets[i] = NULL;
		}
	}

	pthread_mutex_unlock(&buf->mutex);
}

//
// Get packet from TX buffer by sequence number
//
// Returns malloc'd copy of packet data, or NULL if not found.
// Caller must free returned data.
//

uint8_t* tx_seq_buf_get(tx_seq_buf_t* buf, uint16_t seq_num, size_t* out_len) {
	pthread_mutex_lock(&buf->mutex);

	uint8_t* result = NULL;

	// Search for matching sequence number
	for (size_t i = 0; i < buf->capacity; i++) {
		if (buf->packets[i] && buf->seq_nums[i] == seq_num) {
			// Found - make a copy
			result = malloc(buf->packet_lens[i]);
			if (result) {
				memcpy(result, buf->packets[i], buf->packet_lens[i]);
				*out_len = buf->packet_lens[i];
			}
			break;
		}
	}

	pthread_mutex_unlock(&buf->mutex);
	return result;
}

//
// Check if packet is idle pkt0
//
// Idle packet: 0x10 0x00 0x00 0x00 0x00 0x00 ... (16 bytes)
//

bool pkt0_is_idle_pkt0(const uint8_t* data, size_t len) {
	return len == 16 && memcmp(data, "\x10\x00\x00\x00\x00\x00", 6) == 0;
}

//
// Check if packet is any pkt0 (idle, single retransmit, or range retransmit)
//
// Reject audio packets (>256 bytes) that start with same prefix on IC-7851.
//

bool pkt0_is_pkt0(const uint8_t* data, size_t len) {
	if (len < 16) return false;

	// Reject large packets (audio on IC-7851 starts with same prefix)
	// Genuine pkt0 control packets are small (<= 256 bytes)
	if (len > 256) return false;

	// Check for known pkt0 types
	return pkt0_is_idle_pkt0(data, len) ||                   // Idle
	       memcmp(data, "\x10\x00\x00\x00\x01\x00", 6) == 0 ||  // Single retransmit
	       memcmp(data, "\x18\x00\x00\x00\x01\x00", 6) == 0;    // Range retransmit
}

//
// Retransmit a range of sequence numbers
//
// Sends each packet twice (RS-BA1 protocol requirement).
// If packet not in buffer, sends idle packet with that sequence number.
//

int pkt0_retransmit_range(pkt0_t* pkt, stream_common_t* sc, uint16_t start, uint16_t end) {
	log_debug("%s: got retransmit request for #%u-#%u", sc->name, start, end);

	// Bound the work per request: only the last tx_seq_buf.capacity packets
	// can be in the buffer, so older sequence numbers in a larger range
	// would only produce idle packets (up to 2 x 65536 per range otherwise)
	size_t count = (size_t)(uint16_t)(end - start) + 1;
	size_t cap = pkt->tx_seq_buf.capacity;
	if (cap > 0 && count > cap) {
		log_debug("%s: retransmit range of %zu packets clamped to %zu",
		          sc->name, count, cap);
		start = (uint16_t)(end - (uint16_t)(cap - 1));
	}

	for (uint16_t seq = start; ; seq++) {
		netstat_add_retransmit();

		size_t len;
		uint8_t* data = tx_seq_buf_get(&pkt->tx_seq_buf, seq, &len);

		if (data) {
			// Found in buffer - retransmit twice
			log_debug("%s: retransmitting #%u", sc->name, seq);
			stream_common_send_raw(sc, data, len);
			stream_common_send_raw(sc, data, len);
			free(data);
		} else {
			// Not in buffer - send idle with this sequence number twice
			log_debug("%s: can't retransmit #%u - not found", sc->name, seq);
			pkt0_send_idle(pkt, sc, false, seq);
			pkt0_send_idle(pkt, sc, false, seq);
		}

		if (seq == end) break;  // Inclusive range
	}

	return 0;
}

//
// Handle received pkt0
//
// Processes retransmit requests:
// - Single packet: 0x10 ... 0x01 0x00 [seq]
// - Range: 0x18 ... 0x01 0x00 ... [start] [end] ...
//

int pkt0_handle(pkt0_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len) {
	if (len < 16) return 0;

	// Single packet retransmit request
	if (memcmp(data, "\x10\x00\x00\x00\x01\x00", 6) == 0) {
		uint16_t seq = data[6] | (data[7] << 8);
		log_debug("%s: got retransmit request for #%u", sc->name, seq);

		size_t pkt_len;
		uint8_t* pkt_data = tx_seq_buf_get(&pkt->tx_seq_buf, seq, &pkt_len);

		if (pkt_data) {
			// Found - retransmit twice
			log_debug("%s: retransmitting #%u", sc->name, seq);
			netstat_add_retransmit();
			stream_common_send_raw(sc, pkt_data, pkt_len);
			stream_common_send_raw(sc, pkt_data, pkt_len);
			free(pkt_data);
		} else {
			// Not found - send idle twice
			log_debug("%s: can't retransmit #%u - not found", sc->name, seq);
			pkt0_send_idle(pkt, sc, false, seq);
			pkt0_send_idle(pkt, sc, false, seq);
		}
	}
	// Range retransmit request
	else if (memcmp(data, "\x18\x00\x00\x00\x01\x00", 6) == 0) {
		// Parse range list from packet
		const uint8_t* ranges = data + 16;
		size_t ranges_len = len - 16;

		// Bound the number of ranges handled per packet as well
		size_t max_ranges = pkt->tx_seq_buf.capacity ? pkt->tx_seq_buf.capacity : 100;

		while (ranges_len >= 4 && max_ranges-- > 0) {
			uint16_t start = ranges[0] | (ranges[1] << 8);
			uint16_t end   = ranges[2] | (ranges[3] << 8);
			pkt0_retransmit_range(pkt, sc, start, end);
			ranges += 4;
			ranges_len -= 4;
		}
	}

	return 0;
}

//
// Send tracked packet
//
// Assigns outer sequence number, stores in retransmit buffer, sends raw.
// Resets idle interval to default (100ms) for non-idle packets.
//

int pkt0_send_tracked_packet(pkt0_t* pkt, stream_common_t* sc, uint8_t* data, size_t len) {
	// Hold mutex only for seq assignment and buffering (not send)
	pthread_mutex_lock(&pkt->mutex);

	// Assign sequence number
	data[6] = pkt->send_seq & 0xff;
	data[7] = (pkt->send_seq >> 8) & 0xff;

	// Store in retransmit buffer
	tx_seq_buf_add(&pkt->tx_seq_buf, pkt->send_seq, data, len);
	pkt->send_seq++;

	// Reset idle interval for non-idle packets
	bool is_idle = pkt0_is_idle_pkt0(data, len);
	if (!is_idle) {
		pkt->last_tracked_sent_at = time(NULL);
		pkt->interval_reset_requested = true;
		pthread_cond_signal(&pkt->cond);  // Wake up periodic thread
	}

	pthread_mutex_unlock(&pkt->mutex);

	// Send (outside mutex to avoid blocking)
	return stream_common_send_raw(sc, data, len);
}

//
// Send idle packet
//
// If tracked: assigns sequence number and buffers for retransmit
// If untracked: sends directly with provided sequence number
//

int pkt0_send_idle(pkt0_t* pkt, stream_common_t* sc, bool tracked, uint16_t seq_if_untracked) {
	uint8_t data[16] = {
		0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
		seq_if_untracked & 0xff, (seq_if_untracked >> 8) & 0xff,
		(sc->local_sid >> 24) & 0xff, (sc->local_sid >> 16) & 0xff,
		(sc->local_sid >> 8) & 0xff, sc->local_sid & 0xff,
		(sc->remote_sid >> 24) & 0xff, (sc->remote_sid >> 16) & 0xff,
		(sc->remote_sid >> 8) & 0xff, sc->remote_sid & 0xff
	};

	if (tracked) {
		return pkt0_send_tracked_packet(pkt, sc, data, sizeof(data));
	} else {
		return stream_common_send_raw(sc, data, sizeof(data));
	}
}

//
// Periodic idle send loop (background thread)
//
// Keeps session alive and handles retransmit requests.
//
// Adaptive intervals:
// - Default: 100ms (when actively sending data)
// - Idle: 1000ms (after 100ms of no data packets)
//

static void* pkt0_loop(void* arg) {
	stream_common_t* sc = (stream_common_t*)arg;
	pkt0_t* pkt = sc->pkt0;

	uint32_t interval_ms = PKT0_DEFAULT_SEND_INTERVAL_MS;

	while (!pkt->stop_requested) {
		pthread_mutex_lock(&pkt->mutex);

		// Calculate timeout
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec  += interval_ms / 1000;
		ts.tv_nsec += (interval_ms % 1000) * 1000000;
		if (ts.tv_nsec >= 1000000000) {
			ts.tv_sec++;
			ts.tv_nsec -= 1000000000;
		}

		// Wait for timeout or signal
		int result = pthread_cond_timedwait(&pkt->cond, &pkt->mutex, &ts);

		if (pkt->stop_requested) {
			pthread_mutex_unlock(&pkt->mutex);
			break;
		}

		// Interval reset requested (data packet sent)
		if (pkt->interval_reset_requested) {
			pkt->interval_reset_requested = false;
			interval_ms = PKT0_DEFAULT_SEND_INTERVAL_MS;
			pthread_mutex_unlock(&pkt->mutex);
			continue;
		}

		pthread_mutex_unlock(&pkt->mutex);

		// Timeout - send idle packet
		if (result == ETIMEDOUT) {
			// Suppress error during shutdown (socket may be closed)
			if (pkt0_send_idle(pkt, sc, true, 0) != 0 && !pkt->stop_requested)
				log_debug("%s: failed to send idle", sc->name);

			// Adjust interval based on activity
			time_t now = time(NULL);
			if (difftime(now, pkt->last_tracked_sent_at) >= (PKT0_IDLE_AFTER_MS / 1000)) {
				interval_ms = PKT0_IDLE_SEND_INTERVAL_MS;  // Slow down when idle
			} else {
				interval_ms = PKT0_DEFAULT_SEND_INTERVAL_MS;  // Active
			}
		}
	}

	return NULL;
}

//
// Start periodic send thread
//

void pkt0_start_periodic_send(pkt0_t* pkt, stream_common_t* sc) {
	pkt->stop_requested = false;
	pkt->thread_running = true;

	if (pthread_create(&pkt->thread, NULL, pkt0_loop, sc) != 0) {
		log_error("failed to create pkt0 thread");
		pkt->thread_running = false;
	}
}

//
// Stop periodic send thread
//
// Signal must be sent while holding mutex to avoid race condition.
//

void pkt0_stop_periodic_send(pkt0_t* pkt) {
	if (!pkt->thread_running) return;

	pthread_mutex_lock(&pkt->mutex);
	pkt->stop_requested = true;
	pthread_cond_signal(&pkt->cond);  // Wake up thread
	pthread_mutex_unlock(&pkt->mutex);

	pthread_join(pkt->thread, NULL);
	pkt->thread_running = false;
}

//
// Initialize pkt0
//

void pkt0_init(pkt0_t* pkt, stream_common_t* sc) {
	(void)sc;
	memset(pkt, 0, sizeof(pkt0_t));
	pkt->send_seq = 1;  // Start at 1, not 0
	pkt->last_tracked_sent_at = time(NULL);
	pthread_mutex_init(&pkt->mutex, NULL);
	pthread_cond_init(&pkt->cond, NULL);
	tx_seq_buf_init(&pkt->tx_seq_buf, 100);  // 100 packet buffer
}

//
// Deinitialize pkt0
//

void pkt0_deinit(pkt0_t* pkt) {
	if (!pkt) return;

	pkt0_stop_periodic_send(pkt);
	tx_seq_buf_deinit(&pkt->tx_seq_buf);
	pthread_mutex_destroy(&pkt->mutex);
	pthread_cond_destroy(&pkt->cond);
}
