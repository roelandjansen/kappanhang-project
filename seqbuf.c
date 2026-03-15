#include "seqbuf.h"
#include "log.h"
#include "netstat.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

//
// Sequence buffer - packet reordering and retransmit management
//
// Reorders out-of-order packets and manages retransmit requests for missing packets.
// Used by audio stream to handle UDP packet reordering and loss.
//
// Key features:
// - Automatic packet reordering by sequence number
// - Gap detection and retransmit requests
// - Timeout-based delivery when retransmits fail
// - Background watcher thread for automatic delivery
// - Wraparound-safe sequence number comparison
//
// Architecture:
// - Packets stored in sorted order (newest first, oldest last)
// - Delivery from oldest (back of list)
// - Lock mechanism prevents delivery during gap/retransmit
// - Watcher thread delivers packets via callback
//
// Sequence number wraparound:
// - max_seq_num: maximum sequence number (e.g., 0xFFFF for 16-bit)
// - Sequence comparison handles wraparound correctly
// - Example: 0xFFFE < 0xFFFF < 0x0000 < 0x0001
//
// Lock mechanism:
// - Locked when gap detected (missing packet)
// - Retransmit request sent via callback
// - Timeout based on length_ms or 2x RTT latency (whichever is larger)
// - Delivery resumes after timeout or retransmit arrives
//
// Ignore mechanism:
// - After timeout, ignore missing packets until specific sequence number
// - Prevents repeated retransmit requests for same gap
// - Resets when sequence number reached
//
// Watcher thread:
// - Background thread delivers packets automatically
// - Calls deliver_callback for each packet
// - Handles retry delays and lock timeouts
// - Wakes on new packet arrival or timeout
//

//
// Global control stream latency (used for lock timeout calculation)
//

extern uint32_t g_control_stream_latency_ms;

//
// Sequence number operations (wraparound-safe)
//

//
// Increment sequence number with wraparound
//

seq_num_t seq_num_inc(seq_num_t seq, seq_num_t max_seq_num) {
	if (seq == max_seq_num) return 0;  // Wraparound
	return seq + 1;
}

//
// Decrement sequence number with wraparound
//

seq_num_t seq_num_dec(seq_num_t seq, seq_num_t max_seq_num) {
	if (seq == 0) return max_seq_num;  // Wraparound
	return seq - 1;
}

//
// Get difference between two sequence numbers (handles wraparound)
//
// Example with max_seq_num=0xFFFF:
//   diff(5, 3) = 2
//   diff(1, 0xFFFF) = 2 (wraparound)
//

static seq_num_t seq_buf_get_diff(seq_buf_t* buf, seq_num_t seq1, seq_num_t seq2) {
	if (seq1 >= seq2) return seq1 - seq2;

	// Wraparound case
	seq_num_t seq2_overflowed = buf->max_seq_num + 1 - seq2;
	return seq2_overflowed + seq1;
}

//
// Compare two sequence numbers (handles wraparound)
//
// Returns:
//   SEQ_EQUAL: seq == to_seq
//   SEQ_LARGER: seq > to_seq
//   SEQ_SMALLER: seq < to_seq
//
// Uses max_seq_num_diff to handle ambiguity near wraparound.
//

seq_compare_result_t seq_buf_compare_seq(seq_buf_t* buf, seq_num_t seq, seq_num_t to_seq) {
	seq_num_t diff1 = seq_buf_get_diff(buf, seq, to_seq);
	seq_num_t diff2 = seq_buf_get_diff(buf, to_seq, seq);

	if (diff1 == diff2) return SEQ_EQUAL;

	if (diff1 > diff2) {
		// Check if diff2 exceeds max_seq_num_diff (prevents ambiguity)
		if (buf->max_seq_num_diff > 0 && diff2 > buf->max_seq_num_diff)
			return SEQ_LARGER;
		return SEQ_SMALLER;
	}

	return SEQ_LARGER;
}

//
// Add entry to front of list (newest position)
//
// Caller must hold mutex.
// Grows capacity if needed (doubles size).
//

static void seq_buf_add_to_front(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len) {
	// Grow if needed
	if (buf->entries_count >= buf->entries_capacity) {
		size_t new_cap = buf->entries_capacity ? buf->entries_capacity * 2 : 16;
		seq_buf_entry_t* tmp = realloc(buf->entries, new_cap * sizeof(seq_buf_entry_t));
		if (!tmp) return;
		buf->entries = tmp;
		buf->entries_capacity = new_cap;
	}

	// Shift all entries down
	memmove(&buf->entries[1], &buf->entries[0], buf->entries_count * sizeof(seq_buf_entry_t));

	// Insert at front
	buf->entries[0].seq = seq;
	buf->entries[0].data = malloc(len);
	memcpy(buf->entries[0].data, data, len);
	buf->entries[0].len = len;
	buf->entries_count++;

	pthread_cond_signal(&buf->entry_added_cond);  // Wake watcher
}

//
// Add entry to back of list (oldest position)
//
// Caller must hold mutex.
//

static void seq_buf_add_to_back(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len) {
	// Grow if needed
	if (buf->entries_count >= buf->entries_capacity) {
		size_t new_cap = buf->entries_capacity ? buf->entries_capacity * 2 : 16;
		seq_buf_entry_t* tmp = realloc(buf->entries, new_cap * sizeof(seq_buf_entry_t));
		if (!tmp) return;
		buf->entries = tmp;
		buf->entries_capacity = new_cap;
	}

	// Append to back
	size_t idx = buf->entries_count;
	buf->entries[idx].seq = seq;
	buf->entries[idx].data = malloc(len);
	memcpy(buf->entries[idx].data, data, len);
	buf->entries[idx].len = len;
	buf->entries_count++;

	pthread_cond_signal(&buf->entry_added_cond);  // Wake watcher
}

//
// Insert entry at specific position
//
// Caller must hold mutex.
//

static void seq_buf_insert(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len, size_t pos) {
	// Special cases
	if (pos == 0) {
		seq_buf_add_to_front(buf, seq, data, len);
		return;
	}
	if (pos >= buf->entries_count) {
		seq_buf_add_to_back(buf, seq, data, len);
		return;
	}

	// Grow if needed
	if (buf->entries_count >= buf->entries_capacity) {
		size_t new_cap = buf->entries_capacity ? buf->entries_capacity * 2 : 16;
		seq_buf_entry_t* tmp = realloc(buf->entries, new_cap * sizeof(seq_buf_entry_t));
		if (!tmp) return;
		buf->entries = tmp;
		buf->entries_capacity = new_cap;
	}

	// Shift entries after pos
	memmove(&buf->entries[pos + 1], &buf->entries[pos],
	        (buf->entries_count - pos) * sizeof(seq_buf_entry_t));

	// Insert at pos
	buf->entries[pos].seq = seq;
	buf->entries[pos].data = malloc(len);
	memcpy(buf->entries[pos].data, data, len);
	buf->entries[pos].len = len;
	buf->entries_count++;

	pthread_cond_signal(&buf->entry_added_cond);  // Wake watcher
}

//
// Add entry to buffer (maintains sorted order)
//
// Thread-safe (takes mutex internally).
// Handles duplicates (silently ignored).
// Inserts at correct position based on sequence number.
//

int seq_buf_add(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len) {
	pthread_mutex_lock(&buf->mutex);

	// Validate sequence number
	if (seq > buf->max_seq_num) {
		pthread_mutex_unlock(&buf->mutex);
		return -1;
	}

	// Empty buffer - add to front
	if (buf->entries_count == 0) {
		seq_buf_add_to_front(buf, seq, data, len);
		pthread_mutex_unlock(&buf->mutex);
		return 0;
	}

	// Check if duplicate of newest packet
	if (buf->entries[0].seq == seq) {
		pthread_mutex_unlock(&buf->mutex);
		return 0;  // Duplicate, ignore
	}

	// Newer than newest - add to front
	if (seq_buf_compare_seq(buf, seq, buf->entries[0].seq) == SEQ_LARGER) {
		seq_buf_add_to_front(buf, seq, data, len);
		pthread_mutex_unlock(&buf->mutex);
		return 0;
	}

	// Find insertion position (maintain sorted order)
	for (size_t i = 1; i < buf->entries_count; i++) {
		if (buf->entries[i].seq == seq) {
			pthread_mutex_unlock(&buf->mutex);
			return 0;  // Duplicate, ignore
		}
		if (seq_buf_compare_seq(buf, seq, buf->entries[i].seq) == SEQ_LARGER) {
			seq_buf_insert(buf, seq, data, len, i);
			pthread_mutex_unlock(&buf->mutex);
			return 0;
		}
	}

	// Older than all - add to back
	seq_buf_add_to_back(buf, seq, data, len);
	pthread_mutex_unlock(&buf->mutex);
	return 0;
}

//
// Check if we received all packets in retransmit range
//
// Caller must hold mutex.
// Verifies that requested range is contiguous at end of buffer.
//

static bool seq_buf_got_retransmit_range(seq_buf_t* buf) {
	int entry_idx = buf->entries_count;
	seq_num_t range_seq = buf->last_requested_retransmit_range.start;

	while (1) {
		entry_idx--;
		if (entry_idx < 0) return false;  // Not enough entries
		if (buf->entries[entry_idx].seq != range_seq) return false;  // Gap
		if (range_seq == buf->last_requested_retransmit_range.end) return true;  // Complete
		range_seq = seq_num_inc(range_seq, buf->max_seq_num);
	}
}

//
// Check if lock timeout has expired
//
// Caller must hold mutex.
// Timeout = max(length_ms, 2 * RTT latency)
// On timeout: retry up to MAX_RETRIES times, then give up and set ignore flag.
//

#define MAX_RETRANSMIT_RETRIES 4  // Match wfview's retry limit

static bool seq_buf_check_lock_timeout(seq_buf_t* buf, uint32_t* retry_in_ms) {
	time_t now = time(NULL);
	time_t time_since_lock = now - buf->locked_at;

	// Calculate lock duration (max of length_ms or 2x RTT)
	uint32_t lock_duration = buf->length_ms;
	uint32_t latency_x2 = g_control_stream_latency_ms * 2;
	if (lock_duration < latency_x2) lock_duration = latency_x2;

	// Still within lock duration?
	if ((time_since_lock * 1000) < lock_duration) {
		*retry_in_ms = lock_duration - (time_since_lock * 1000);
		return false;  // Still locked
	}

	// Timeout expired - check if we should retry
	if (buf->requested_retransmit && buf->retransmit_retry_count < MAX_RETRANSMIT_RETRIES) {
		// Retry retransmit request
		buf->retransmit_retry_count++;
		buf->locked_at = now;  // Reset lock timer
		*retry_in_ms = lock_duration;
		
		// Re-request retransmit via callback
		if (buf->retransmit_callback) {
			if (buf->retransmit_callback(buf->last_requested_retransmit_range,
			                              buf->retransmit_callback_user_data) == 0) {
				log_print("retransmit retry %u/%u for seq range %u-%u",
				         buf->retransmit_retry_count, MAX_RETRANSMIT_RETRIES,
				         buf->last_requested_retransmit_range.start,
				         buf->last_requested_retransmit_range.end);
				return false;  // Stay locked, retry in progress
			}
		}
	}

	// Max retries reached or no retransmit requested - give up
	if (buf->retransmit_retry_count >= MAX_RETRANSMIT_RETRIES) {
		log_print("giving up on retransmit after %u retries for seq range %u-%u",
		         buf->retransmit_retry_count,
		         buf->last_requested_retransmit_range.start,
		         buf->last_requested_retransmit_range.end);
	}

	// Unlock
	buf->locked_by_invalid_seq = false;

	// Set ignore flag to skip missing packets until retransmit range end
	if (buf->requested_retransmit) {
		buf->ignore_missing_pkts_until_seq = buf->last_requested_retransmit_range.end;
		buf->ignore_missing_pkts_until_enabled = true;

		// Count lost packets
		seq_num_t start = buf->last_requested_retransmit_range.start;
		seq_num_t end = buf->last_requested_retransmit_range.end;
		uint32_t lost_count;
		if (start <= end) {
			lost_count = end - start + 1;
		} else {
			// Wraparound
			lost_count = (buf->max_seq_num - start) + end + 2;
		}
		for (uint32_t i = 0; i < lost_count; i++) {
			netstat_add_lost_packet();
		}
	}

	return true;  // Unlocked
}

//
// Get next packet from buffer (internal implementation)
//
// Caller MUST already hold mutex.
//
// Returns:
//   0: Success (entry delivered)
//  -1: Buffer empty
//  -2: Locked (waiting for retransmit), retry in retry_in_ms
//  -3: Out of order (dropped)
//
// Delivery logic:
// - Delivers oldest packet (back of list)
// - Checks for gaps (missing packets)
// - Requests retransmit via callback on gap
// - Locks buffer until retransmit arrives or timeout
// - Drops out-of-order packets
//

static int seq_buf_get_locked(seq_buf_t* buf, seq_buf_entry_t* entry, uint32_t* retry_in_ms) {
	*retry_in_ms = 0;

	if (buf->entries_count == 0) return -1;  // Empty

	// Oldest entry is at the back
	size_t last_idx = buf->entries_count - 1;
	seq_buf_entry_t* e = &buf->entries[last_idx];

	if (buf->already_returned_first_seq) {
		// Check if locked (waiting for retransmit)
		if (buf->locked_by_invalid_seq) {
			// Check if retransmit range complete
			if (buf->requested_retransmit && seq_buf_got_retransmit_range(buf)) {
				buf->locked_by_invalid_seq = false;  // Unlock
			} else {
				// Still locked - check timeout
				if (!seq_buf_check_lock_timeout(buf, retry_in_ms)) {
					return -2;  // Still locked, retry later
				}
			}
		} else {
			// Out of order check
			if (seq_buf_compare_seq(buf, e->seq, buf->last_returned_seq) != SEQ_LARGER) {
				// Out of order - drop packet
				free(e->data);
				buf->entries_count--;
				return -3;  // Out of order, dropped
			}

			// Missing packet check
			if (buf->ignore_missing_pkts_until_enabled) {
				// Check if we've passed the ignore threshold
				if (seq_buf_compare_seq(buf, e->seq, buf->ignore_missing_pkts_until_seq) == SEQ_LARGER)
					buf->ignore_missing_pkts_until_enabled = false;
			} else {
				// Check for gap
				seq_num_t expected_next = seq_num_inc(buf->last_returned_seq, buf->max_seq_num);
				if (e->seq != expected_next) {
					// Gap detected - lock and request retransmit
					buf->locked_by_invalid_seq = true;
					buf->locked_at = time(NULL);
					buf->requested_retransmit = false;
					buf->retransmit_retry_count = 0;  // Reset retry counter for new gap
					buf->ignore_missing_pkts_until_enabled = false;
					*retry_in_ms = buf->length_ms;

					// Request retransmit via callback
					if (buf->retransmit_callback) {
						buf->last_requested_retransmit_range.start = expected_next;
						buf->last_requested_retransmit_range.end =
							seq_num_dec(e->seq, buf->max_seq_num);
						if (buf->retransmit_callback(buf->last_requested_retransmit_range,
						                              buf->retransmit_callback_user_data) == 0) {
							buf->requested_retransmit = true;
						}
					}
					return -2;  // Locked, waiting for retransmit
				}
			}
		}
	}

	// Deliver packet
	*entry = *e;
	buf->last_returned_seq = e->seq;
	buf->already_returned_first_seq = true;
	buf->entries_count--;
	return 0;  // Success
}

//
// Get next packet from buffer (public interface)
//
// Thread-safe (takes mutex internally).
//

int seq_buf_get(seq_buf_t* buf, seq_buf_entry_t* entry, uint32_t* retry_in_ms) {
	pthread_mutex_lock(&buf->mutex);
	int result = seq_buf_get_locked(buf, entry, retry_in_ms);
	pthread_mutex_unlock(&buf->mutex);
	return result;
}

//
// Watcher thread - automatic packet delivery
//
// Background thread that continuously delivers packets via callback.
// Handles retry delays, lock timeouts, and out-of-order drops.
// Wakes on new packet arrival or timeout.
//

static void* seq_buf_watcher(void* arg) {
	seq_buf_t* buf = (seq_buf_t*)arg;

	pthread_mutex_lock(&buf->mutex);

	while (!buf->watcher_stop_requested) {
		seq_buf_entry_t entry;
		uint32_t retry_in_ms = 0;

		// Try to get next packet
		int result = seq_buf_get_locked(buf, &entry, &retry_in_ms);

		if (result == 0) {
			// Packet delivered - call callback outside mutex
			pthread_mutex_unlock(&buf->mutex);
			if (buf->deliver_callback)
				buf->deliver_callback(buf->deliver_callback_user_data, &entry);
			pthread_mutex_lock(&buf->mutex);
			// Loop immediately - there may be more packets
			continue;
		}

		if (result == -3) {
			// Out of order dropped - try next immediately
			continue;
		}

		if (result == -2 && retry_in_ms > 0) {
			// Locked - wait for retry_in_ms or until new packet arrives
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec  += retry_in_ms / 1000;
			ts.tv_nsec += (retry_in_ms % 1000) * 1000000;
			if (ts.tv_nsec >= 1000000000) {
				ts.tv_sec++;
				ts.tv_nsec -= 1000000000;
			}
			pthread_cond_timedwait(&buf->entry_added_cond, &buf->mutex, &ts);
			continue;
		}

		// Buffer empty (-1) - wait for new packet
		pthread_cond_wait(&buf->entry_added_cond, &buf->mutex);
	}

	pthread_mutex_unlock(&buf->mutex);
	return NULL;
}

//
// Create sequence buffer
//
// Parameters:
//   length_ms: lock timeout (also used for retransmit delay)
//   max_seq_num: maximum sequence number (e.g., 0xFFFF for 16-bit)
//   max_seq_num_diff: threshold for sequence comparison ambiguity (0 = auto)
//

seq_buf_t* seq_buf_create(uint32_t length_ms, seq_num_t max_seq_num, seq_num_t max_seq_num_diff) {
	seq_buf_t* buf = calloc(1, sizeof(seq_buf_t));
	if (!buf) return NULL;

	buf->length_ms = length_ms;
	buf->max_seq_num = max_seq_num;
	buf->max_seq_num_diff = max_seq_num_diff;

	// Auto-calculate max_seq_num_diff if not provided
	if (buf->max_seq_num_diff == 0)
		buf->max_seq_num_diff = buf->max_seq_num / 2;

	pthread_mutex_init(&buf->mutex, NULL);
	pthread_cond_init(&buf->entry_added_cond, NULL);

	// Start watcher thread
	buf->watcher_running = true;
	if (pthread_create(&buf->watcher_thread, NULL, seq_buf_watcher, buf) != 0) {
		log_error("failed to create seqbuf watcher thread");
		buf->watcher_running = false;
	}

	return buf;
}

//
// Set retransmit callback
//
// Called when gap detected to request retransmit of missing packets.
//

void seq_buf_set_retransmit_callback(seq_buf_t* buf,
                                     request_retransmit_callback_t callback,
                                     void* user_data) {
	buf->retransmit_callback = callback;
	buf->retransmit_callback_user_data = user_data;
}

//
// Set deliver callback
//
// Called by watcher thread for each delivered packet.
//

void seq_buf_set_deliver_callback(seq_buf_t* buf,
                                  void (*callback)(void*, seq_buf_entry_t*),
                                  void* user_data) {
	buf->deliver_callback = callback;
	buf->deliver_callback_user_data = user_data;
}

//
// Destroy sequence buffer
//
// Stops watcher thread, frees all packets, destroys mutex/cond.
//

void seq_buf_destroy(seq_buf_t* buf) {
	if (!buf) return;

	// Stop watcher thread
	if (buf->watcher_running) {
		buf->watcher_stop_requested = true;
		pthread_cond_signal(&buf->entry_added_cond);
		pthread_join(buf->watcher_thread, NULL);
	}

	// Free all packets
	for (size_t i = 0; i < buf->entries_count; i++) {
		if (buf->entries[i].data) free(buf->entries[i].data);
	}
	free(buf->entries);

	pthread_mutex_destroy(&buf->mutex);
	pthread_cond_destroy(&buf->entry_added_cond);

	free(buf);
}
