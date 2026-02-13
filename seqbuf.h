#ifndef KAPPANHANG_SEQBUF_H
#define KAPPANHANG_SEQBUF_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>
#include "common.h"





// Sequence buffer entry
typedef struct {
    seq_num_t seq;
    uint8_t* data;
    size_t len;
} seq_buf_entry_t;

// Callback for retransmit requests
typedef int (*request_retransmit_callback_t)(seq_num_range_t range, void* user_data);

// Compare result
typedef enum {
    SEQ_LARGER,
    SEQ_SMALLER,
    SEQ_EQUAL
} seq_compare_result_t;

// Sequence buffer structure
typedef struct seq_buf {
    uint32_t length_ms;              // Buffer length in milliseconds
    seq_num_t max_seq_num;           // Maximum sequence number
    seq_num_t max_seq_num_diff;      // Maximum allowed sequence difference
    
    // Callback for requesting retransmission
    request_retransmit_callback_t retransmit_callback;
    void* retransmit_callback_user_data;
    
    // Delivery callback
    void (*deliver_callback)(void* user_data, seq_buf_entry_t* entry);
    void* deliver_callback_user_data;
    
    // Lock state
    bool locked_by_invalid_seq;
    time_t locked_at;
    
    // Tracking
    bool already_returned_first_seq;
    seq_num_t last_returned_seq;
    
    // Retransmit state
    bool requested_retransmit;
    seq_num_range_t last_requested_retransmit_range;
    
    // Ignore missing packets until we get to this seq
    bool ignore_missing_pkts_until_enabled;
    seq_num_t ignore_missing_pkts_until_seq;
    
    // Entries (sorted by sequence number, most recent first)
    seq_buf_entry_t* entries;
    size_t entries_count;
    size_t entries_capacity;
    
    // Threading
    pthread_t watcher_thread;
    bool watcher_running;
    bool watcher_stop_requested;
    pthread_mutex_t mutex;
    pthread_cond_t entry_added_cond;
    
} seq_buf_t;

// Sequence number operations
seq_num_t seq_num_inc(seq_num_t seq, seq_num_t max_seq_num);
seq_num_t seq_num_dec(seq_num_t seq, seq_num_t max_seq_num);

// Sequence comparison
seq_compare_result_t seq_buf_compare_seq(seq_buf_t* buf, seq_num_t a, seq_num_t b);

// Sequence range operations

// Create/destroy sequence buffer
seq_buf_t* seq_buf_create(uint32_t length_ms, seq_num_t max_seq_num, 
                          seq_num_t max_seq_num_diff);
void seq_buf_destroy(seq_buf_t* buf);

// Set callbacks
void seq_buf_set_retransmit_callback(seq_buf_t* buf, 
                                     request_retransmit_callback_t callback,
                                     void* user_data);
void seq_buf_set_deliver_callback(seq_buf_t* buf,
                                  void (*callback)(void*, seq_buf_entry_t*),
                                  void* user_data);

// Add entry to buffer (reorders packets)
int seq_buf_add(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len);

// Get next in-order entry (internal)
int seq_buf_get(seq_buf_t* buf, seq_buf_entry_t* entry, uint32_t* retry_in_ms);

#endif // KAPPANHANG_SEQBUF_H
