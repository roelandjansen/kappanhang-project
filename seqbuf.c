#include "seqbuf.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

// Global control stream latency (used for lock timeout)
extern uint32_t g_control_stream_latency_ms;

// Sequence number operations
seq_num_t seq_num_inc(seq_num_t seq, seq_num_t max_seq_num) {
    if (seq == max_seq_num) {
        return 0;
    }
    return seq + 1;
}

seq_num_t seq_num_dec(seq_num_t seq, seq_num_t max_seq_num) {
    if (seq == 0) {
        return max_seq_num;
    }
    return seq - 1;
}


// Get difference between two sequence numbers (handles wraparound)
static seq_num_t seq_buf_get_diff(seq_buf_t* buf, seq_num_t seq1, seq_num_t seq2) {
    if (seq1 >= seq2) {
        return seq1 - seq2;
    }
    seq_num_t seq2_overflowed = buf->max_seq_num + 1 - seq2;
    return seq2_overflowed + seq1;
}

// Compare two sequence numbers (handles wraparound)
seq_compare_result_t seq_buf_compare_seq(seq_buf_t* buf, seq_num_t seq, seq_num_t to_seq) {
    seq_num_t diff1 = seq_buf_get_diff(buf, seq, to_seq);
    seq_num_t diff2 = seq_buf_get_diff(buf, to_seq, seq);
    
    if (diff1 == diff2) {
        return SEQ_EQUAL;
    }
    
    if (diff1 > diff2) {
        // Check max diff limit
        if (buf->max_seq_num_diff > 0 && diff2 > buf->max_seq_num_diff) {
            return SEQ_LARGER;
        }
        return SEQ_SMALLER;
    }
    
    return SEQ_LARGER;
}

// Add entry to front of list
static void seq_buf_add_to_front(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len) {
    // Ensure capacity
    if (buf->entries_count >= buf->entries_capacity) {
        buf->entries_capacity = buf->entries_capacity ? buf->entries_capacity * 2 : 16;
        buf->entries = realloc(buf->entries, buf->entries_capacity * sizeof(seq_buf_entry_t));
    }
    
    // Shift everything down
    memmove(&buf->entries[1], &buf->entries[0], buf->entries_count * sizeof(seq_buf_entry_t));
    
    // Add new entry at front
    buf->entries[0].seq = seq;
    buf->entries[0].data = malloc(len);
    memcpy(buf->entries[0].data, data, len);
    buf->entries[0].len = len;
    buf->entries_count++;
    
    pthread_cond_signal(&buf->entry_added_cond);
}

// Add entry to back of list
static void seq_buf_add_to_back(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len) {
    // Ensure capacity
    if (buf->entries_count >= buf->entries_capacity) {
        buf->entries_capacity = buf->entries_capacity ? buf->entries_capacity * 2 : 16;
        buf->entries = realloc(buf->entries, buf->entries_capacity * sizeof(seq_buf_entry_t));
    }
    
    // Add at end
    size_t idx = buf->entries_count;
    buf->entries[idx].seq = seq;
    buf->entries[idx].data = malloc(len);
    memcpy(buf->entries[idx].data, data, len);
    buf->entries[idx].len = len;
    buf->entries_count++;
    
    pthread_cond_signal(&buf->entry_added_cond);
}

// Insert entry at position
static void seq_buf_insert(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len, size_t pos) {
    if (pos == 0) {
        seq_buf_add_to_front(buf, seq, data, len);
        return;
    }
    
    if (pos >= buf->entries_count) {
        seq_buf_add_to_back(buf, seq, data, len);
        return;
    }
    
    // Ensure capacity
    if (buf->entries_count >= buf->entries_capacity) {
        buf->entries_capacity = buf->entries_capacity ? buf->entries_capacity * 2 : 16;
        buf->entries = realloc(buf->entries, buf->entries_capacity * sizeof(seq_buf_entry_t));
    }
    
    // Shift entries after position
    memmove(&buf->entries[pos + 1], &buf->entries[pos], 
            (buf->entries_count - pos) * sizeof(seq_buf_entry_t));
    
    // Insert new entry
    buf->entries[pos].seq = seq;
    buf->entries[pos].data = malloc(len);
    memcpy(buf->entries[pos].data, data, len);
    buf->entries[pos].len = len;
    buf->entries_count++;
    
    pthread_cond_signal(&buf->entry_added_cond);
}

// Add entry to buffer (reorders packets)
int seq_buf_add(seq_buf_t* buf, seq_num_t seq, const uint8_t* data, size_t len) {
    pthread_mutex_lock(&buf->mutex);
    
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
    
    // Check for duplicate
    if (buf->entries[0].seq == seq) {
        pthread_mutex_unlock(&buf->mutex);
        return 0;  // Drop duplicate
    }
    
    // Check if larger than first entry
    if (seq_buf_compare_seq(buf, seq, buf->entries[0].seq) == SEQ_LARGER) {
        seq_buf_add_to_front(buf, seq, data, len);
        pthread_mutex_unlock(&buf->mutex);
        return 0;
    }
    
    // Find insertion point
    for (size_t i = 1; i < buf->entries_count; i++) {
        // Check for duplicate
        if (buf->entries[i].seq == seq) {
            pthread_mutex_unlock(&buf->mutex);
            return 0;
        }
        
        // Found insertion point
        if (seq_buf_compare_seq(buf, seq, buf->entries[i].seq) == SEQ_LARGER) {
            seq_buf_insert(buf, seq, data, len, i);
            pthread_mutex_unlock(&buf->mutex);
            return 0;
        }
    }
    
    // Add to back
    seq_buf_add_to_back(buf, seq, data, len);
    pthread_mutex_unlock(&buf->mutex);
    return 0;
}

// Check if we got all entries in retransmit range
static bool seq_buf_got_retransmit_range(seq_buf_t* buf) {
    int entry_idx = buf->entries_count;
    seq_num_t range_seq = buf->last_requested_retransmit_range.start;
    
    while (1) {
        entry_idx--;
        if (entry_idx < 0) {
            return false;
        }
        
        if (buf->entries[entry_idx].seq != range_seq) {
            return false;
        }
        
        if (range_seq == buf->last_requested_retransmit_range.end) {
            return true;
        }
        
        range_seq = seq_num_inc(range_seq, buf->max_seq_num);
    }
}

// Check lock timeout
static bool seq_buf_check_lock_timeout(seq_buf_t* buf, uint32_t* retry_in_ms) {
    time_t now = time(NULL);
    time_t time_since_lock = now - buf->locked_at;
    
    uint32_t lock_duration = buf->length_ms;
    uint32_t latency_x2 = g_control_stream_latency_ms * 2;
    if (lock_duration < latency_x2) {
        lock_duration = latency_x2;
    }
    
    if ((time_since_lock * 1000) < lock_duration) {
        *retry_in_ms = lock_duration - (time_since_lock * 1000);
        return false;
    }
    
    buf->locked_by_invalid_seq = false;
    
    if (buf->requested_retransmit) {
        buf->ignore_missing_pkts_until_seq = buf->last_requested_retransmit_range.end;
        buf->ignore_missing_pkts_until_enabled = true;
    }
    
    return true;
}

// Get next in-order entry
int seq_buf_get(seq_buf_t* buf, seq_buf_entry_t* entry, uint32_t* retry_in_ms) {
    pthread_mutex_lock(&buf->mutex);
    
    *retry_in_ms = 0;
    
    if (buf->entries_count == 0) {
        pthread_mutex_unlock(&buf->mutex);
        return -1;
    }
    
    // Get last entry (oldest)
    size_t last_idx = buf->entries_count - 1;
    seq_buf_entry_t* e = &buf->entries[last_idx];
    
    if (buf->already_returned_first_seq) {
        if (buf->locked_by_invalid_seq) {
            if (buf->requested_retransmit && seq_buf_got_retransmit_range(buf)) {
                buf->locked_by_invalid_seq = false;
            } else {
                if (!seq_buf_check_lock_timeout(buf, retry_in_ms)) {
                    pthread_mutex_unlock(&buf->mutex);
                    return -2;  // Locked, retry later
                }
            }
        } else {
            // Check if out of order
            if (seq_buf_compare_seq(buf, e->seq, buf->last_returned_seq) != SEQ_LARGER) {
                // Out of order - drop it
                free(e->data);
                buf->entries_count--;
                pthread_mutex_unlock(&buf->mutex);
                return -3;  // Out of order
            }
            
            // Check if we should ignore missing packets
            if (buf->ignore_missing_pkts_until_enabled) {
                if (seq_buf_compare_seq(buf, e->seq, buf->ignore_missing_pkts_until_seq) == SEQ_LARGER) {
                    buf->ignore_missing_pkts_until_enabled = false;
                }
            } else {
                // Check for missing packets
                seq_num_t expected_next_seq = seq_num_inc(buf->last_returned_seq, buf->max_seq_num);
                
                if (e->seq != expected_next_seq) {
                    // Missing packets - lock and request retransmit
                    buf->locked_by_invalid_seq = true;
                    buf->locked_at = time(NULL);
                    buf->requested_retransmit = false;
                    buf->ignore_missing_pkts_until_enabled = false;
                    *retry_in_ms = buf->length_ms;
                    
                    if (buf->retransmit_callback) {
                        buf->last_requested_retransmit_range.start = expected_next_seq;
                        buf->last_requested_retransmit_range.end = seq_num_dec(e->seq, buf->max_seq_num);
                        
                        if (buf->retransmit_callback(buf->last_requested_retransmit_range, buf->retransmit_callback_user_data) == 0) {
                            buf->requested_retransmit = true;
                        }
                    }
                    
                    pthread_mutex_unlock(&buf->mutex);
                    return -2;  // Locked, retry later
                }
            }
        }
    }
    
    // Return this entry
    *entry = *e;
    buf->last_returned_seq = e->seq;
    buf->already_returned_first_seq = true;
    buf->entries_count--;
    
    pthread_mutex_unlock(&buf->mutex);
    return 0;
}

// Watcher thread
static void* seq_buf_watcher(void* arg) {
    seq_buf_t* buf = (seq_buf_t*)arg;
    
    while (!buf->watcher_stop_requested) {
        pthread_mutex_lock(&buf->mutex);
        
        // Try to get entries
        bool retry = true;
        while (retry && !buf->watcher_stop_requested) {
            retry = false;
            
            seq_buf_entry_t entry;
            uint32_t retry_in_ms = 0;
            int result = seq_buf_get(buf, &entry, &retry_in_ms);
            
            pthread_mutex_unlock(&buf->mutex);
            
            if (result == 0) {
                // Got entry - deliver it
                if (buf->deliver_callback) {
                    buf->deliver_callback(buf->deliver_callback_user_data, &entry);
                }
                // Note: callback is responsible for freeing entry.data
                retry = true;
            } else if (result == -3) {
                // Out of order - retry
                retry = true;
            } else if (result == -2 && retry_in_ms > 0) {
                // Locked - wait
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += retry_in_ms / 1000;
                ts.tv_nsec += (retry_in_ms % 1000) * 1000000;
                if (ts.tv_nsec >= 1000000000) {
                    ts.tv_sec++;
                    ts.tv_nsec -= 1000000000;
                }
                
                pthread_mutex_lock(&buf->mutex);
                pthread_cond_timedwait(&buf->entry_added_cond, &buf->mutex, &ts);
                retry = true;
                continue;
            }
            
            pthread_mutex_lock(&buf->mutex);
        }
        
        // Wait for entry added signal
        if (!buf->watcher_stop_requested) {
            pthread_cond_wait(&buf->entry_added_cond, &buf->mutex);
        }
        
        pthread_mutex_unlock(&buf->mutex);
    }
    
    return NULL;
}

// Create sequence buffer
seq_buf_t* seq_buf_create(uint32_t length_ms, seq_num_t max_seq_num, seq_num_t max_seq_num_diff) {
    seq_buf_t* buf = calloc(1, sizeof(seq_buf_t));
    if (!buf) return NULL;
    
    buf->length_ms = length_ms;
    buf->max_seq_num = max_seq_num;
    buf->max_seq_num_diff = max_seq_num_diff;
    
    if (buf->max_seq_num_diff == 0) {
        buf->max_seq_num_diff = buf->max_seq_num / 2;
    }
    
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

// Set retransmit callback
void seq_buf_set_retransmit_callback(seq_buf_t* buf, 
                                     request_retransmit_callback_t callback,
                                     void* user_data) {
    buf->retransmit_callback = callback;
    buf->retransmit_callback_user_data = user_data;
}

// Set deliver callback
void seq_buf_set_deliver_callback(seq_buf_t* buf,
                                  void (*callback)(void*, seq_buf_entry_t*),
                                  void* user_data) {
    buf->deliver_callback = callback;
    buf->deliver_callback_user_data = user_data;
}

// Destroy sequence buffer
void seq_buf_destroy(seq_buf_t* buf) {
    if (!buf) return;
    
    // Stop watcher thread
    if (buf->watcher_running) {
        buf->watcher_stop_requested = true;
        pthread_cond_signal(&buf->entry_added_cond);
        pthread_join(buf->watcher_thread, NULL);
    }
    
    // Free entries
    for (size_t i = 0; i < buf->entries_count; i++) {
        if (buf->entries[i].data) {
            free(buf->entries[i].data);
        }
    }
    free(buf->entries);
    
    pthread_mutex_destroy(&buf->mutex);
    pthread_cond_destroy(&buf->entry_added_cond);
    
    free(buf);
}
