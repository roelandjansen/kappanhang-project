#ifndef KAPPANHANG_SEQBUF_H
#define KAPPANHANG_SEQBUF_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>
#include "common.h"

//
// Sequence buffer - reorders out-of-order packets
//

//
// Sequence buffer entry
//

typedef struct {
	seq_num_t seq;                          // Sequence number
	uint8_t*  data;                         // Packet data
	size_t    len;                          // Data length
} seq_buf_entry_t;

//
// Callbacks
//

typedef int (*request_retransmit_callback_t)(seq_num_range_t range, void* user_data);

//
// Sequence comparison result
//

typedef enum {
	SEQ_LARGER,                             // a > b
	SEQ_SMALLER,                            // a < b
	SEQ_EQUAL                               // a == b
} seq_compare_result_t;

//
// Sequence buffer structure
//

typedef struct seq_buf {
	uint32_t  length_ms;                    // Buffer length (milliseconds)
	seq_num_t max_seq_num;                  // Maximum sequence number
	seq_num_t max_seq_num_diff;             // Maximum allowed sequence difference

	//
	// Callbacks
	//

	request_retransmit_callback_t retransmit_callback;  // Retransmit request callback
	void*     retransmit_callback_user_data;

	void      (*deliver_callback)(void* user_data, seq_buf_entry_t* entry);  // Delivery callback
	void*     deliver_callback_user_data;

	//
	// Lock state
	//

	bool      locked_by_invalid_seq;        // Locked due to invalid sequence?
	time_t    locked_at;                    // Lock timestamp

	//
	// Tracking
	//

	bool      already_returned_first_seq;   // Returned first sequence?
	seq_num_t last_returned_seq;            // Last returned sequence number

	//
	// Retransmit state
	//

	bool            requested_retransmit;   // Retransmit requested?
	seq_num_range_t last_requested_retransmit_range;  // Last requested range
	uint8_t         retransmit_retry_count; // Retry count for current range

	//
	// Ignore missing packets mode
	//

	bool      ignore_missing_pkts_until_enabled;  // Ignore mode enabled?
	seq_num_t ignore_missing_pkts_until_seq;      // Ignore until this sequence

	//
	// Entries (sorted by sequence number, most recent first)
	//

	seq_buf_entry_t* entries;               // Entry array
	size_t           entries_count;         // Current entry count
	size_t           entries_capacity;      // Entry capacity

	//
	// Threading
	//

	pthread_t       watcher_thread;         // Watcher thread
	bool            watcher_running;        // Watcher running?
	bool            watcher_stop_requested; // Stop requested?
	pthread_mutex_t mutex;                  // Mutex
	pthread_cond_t  entry_added_cond;       // Entry added condition

} seq_buf_t;

//
// Sequence number operations
//

seq_num_t seq_num_inc(seq_num_t seq, seq_num_t max_seq_num);   // Increment with wraparound
seq_num_t seq_num_dec(seq_num_t seq, seq_num_t max_seq_num);   // Decrement with wraparound

//
// Sequence comparison
//

seq_compare_result_t seq_buf_compare_seq(seq_buf_t* buf, seq_num_t a, seq_num_t b);  // Compare sequences

//
// Sequence buffer lifecycle
//

seq_buf_t* seq_buf_create(uint32_t length_ms, seq_num_t max_seq_num,  // Create buffer
                          seq_num_t max_seq_num_diff);
void       seq_buf_destroy(seq_buf_t* buf);                     // Destroy buffer

//
// Set callbacks
//

void seq_buf_set_retransmit_callback(seq_buf_t* buf,            // Set retransmit callback
                                     request_retransmit_callback_t callback,
                                     void* user_data);
void seq_buf_set_deliver_callback(seq_buf_t* buf,               // Set delivery callback
                                  void (*callback)(void*, seq_buf_entry_t*),
                                  void* user_data);

//
// Buffer operations
//

int seq_buf_add(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len);  // Add entry (reorders)
int seq_buf_get(seq_buf_t* buf, seq_buf_entry_t* entry, uint32_t* retry_in_ms);   // Get next in-order entry

#endif // KAPPANHANG_SEQBUF_H
