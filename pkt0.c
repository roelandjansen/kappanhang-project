#include "pkt0.h"
#include "stream_common.h"
#include "log.h"
#include "netstat.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

// TX sequence buffer functions
void tx_seq_buf_init(tx_seq_buf_t* buf, size_t capacity) {
    buf->capacity = capacity;
    buf->count = 0;
    buf->packets = calloc(capacity, sizeof(uint8_t*));
    buf->packet_lens = calloc(capacity, sizeof(size_t));
    buf->seq_nums = calloc(capacity, sizeof(uint16_t));
    buf->added_at = calloc(capacity, sizeof(time_t));
    pthread_mutex_init(&buf->mutex, NULL);
}

void tx_seq_buf_deinit(tx_seq_buf_t* buf) {
    if (!buf) return;
    
    pthread_mutex_lock(&buf->mutex);
    for (size_t i = 0; i < buf->capacity; i++) {
        if (buf->packets[i]) {
            free(buf->packets[i]);
        }
    }
    free(buf->packets);
    free(buf->packet_lens);
    free(buf->seq_nums);
    free(buf->added_at);
    pthread_mutex_unlock(&buf->mutex);
    pthread_mutex_destroy(&buf->mutex);
}

void tx_seq_buf_add(tx_seq_buf_t* buf, uint16_t seq_num, const uint8_t* data, size_t len) {
    pthread_mutex_lock(&buf->mutex);
    
    // Find slot (ring buffer, overwrite oldest)
    size_t idx = buf->count % buf->capacity;
    
    // Free old packet if exists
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
    
    // Purge old entries (keep 10x TX seq buf length = 3 seconds)
    time_t now = time(NULL);
    for (size_t i = 0; i < buf->capacity; i++) {
        if (buf->packets[i] && (now - buf->added_at[i]) > 3) {
            free(buf->packets[i]);
            buf->packets[i] = NULL;
        }
    }
    
    pthread_mutex_unlock(&buf->mutex);
}

uint8_t* tx_seq_buf_get(tx_seq_buf_t* buf, uint16_t seq_num, size_t* out_len) {
    pthread_mutex_lock(&buf->mutex);
    
    uint8_t* result = NULL;
    
    // Search for seq_num
    for (size_t i = 0; i < buf->capacity; i++) {
        if (buf->packets[i] && buf->seq_nums[i] == seq_num) {
            // Found it - make a copy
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

// Check if packet is idle pkt0
bool pkt0_is_idle_pkt0(const uint8_t* data, size_t len) {
    return len == 16 && memcmp(data, "\x10\x00\x00\x00\x00\x00", 6) == 0;
}

// Check if packet is pkt0
bool pkt0_is_pkt0(const uint8_t* data, size_t len) {
    if (len < 16) {
        return false;
    }
    
    return pkt0_is_idle_pkt0(data, len) ||
           memcmp(data, "\x10\x00\x00\x00\x01\x00", 6) == 0 ||  // Single retransmit
           memcmp(data, "\x18\x00\x00\x00\x01\x00", 6) == 0;    // Range retransmit
}

// Retransmit range
int pkt0_retransmit_range(pkt0_t* pkt, stream_common_t* sc, uint16_t start, uint16_t end) {
    log_debug("%s: got retransmit request for #%u-#%u", sc->name, start, end);
    
    for (uint16_t seq = start; ; seq++) {
        netstat_add_retransmit();
        
        size_t len;
        uint8_t* data = tx_seq_buf_get(&pkt->tx_seq_buf, seq, &len);
        
        if (data) {
            log_debug("%s: retransmitting #%u", sc->name, seq);
            stream_common_send(sc, data, len);
            stream_common_send(sc, data, len);  // Send twice
            free(data);
        } else {
            log_debug("%s: can't retransmit #%u - not found", sc->name, seq);
            // Send idle with requested seqnum
            pkt0_send_idle(pkt, sc, false, seq);
            pkt0_send_idle(pkt, sc, false, seq);
        }
        
        if (seq == end) {
            break;
        }
    }
    
    return 0;
}

// Handle received pkt0
int pkt0_handle(pkt0_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len) {
    if (len < 16) {
        return 0;
    }
    
    // Single packet retransmit request
    if (memcmp(data, "\x10\x00\x00\x00\x01\x00", 6) == 0) {
        uint16_t seq = data[6] | (data[7] << 8);
        
        log_debug("%s: got retransmit request for #%u", sc->name, seq);
        
        size_t pkt_len;
        uint8_t* pkt_data = tx_seq_buf_get(&pkt->tx_seq_buf, seq, &pkt_len);
        
        if (pkt_data) {
            log_debug("%s: retransmitting #%u", sc->name, seq);
            netstat_add_retransmit();
            stream_common_send(sc, pkt_data, pkt_len);
            stream_common_send(sc, pkt_data, pkt_len);
            free(pkt_data);
        } else {
            log_debug("%s: can't retransmit #%u - not found", sc->name, seq);
            pkt0_send_idle(pkt, sc, false, seq);
            pkt0_send_idle(pkt, sc, false, seq);
        }
    }
    // Range retransmit request
    else if (memcmp(data, "\x18\x00\x00\x00\x01\x00", 6) == 0) {
        const uint8_t* ranges = data + 16;
        size_t ranges_len = len - 16;
        
        while (ranges_len >= 4) {
            uint16_t start = ranges[0] | (ranges[1] << 8);
            uint16_t end = ranges[2] | (ranges[3] << 8);
            
            pkt0_retransmit_range(pkt, sc, start, end);
            
            ranges += 4;
            ranges_len -= 4;
        }
    }
    
    return 0;
}

// Send tracked packet
int pkt0_send_tracked_packet(pkt0_t* pkt, stream_common_t* sc, uint8_t* data, size_t len) {
    pthread_mutex_lock(&pkt->mutex);
    
    // Set sequence number in packet
    data[6] = pkt->send_seq & 0xff;
    data[7] = (pkt->send_seq >> 8) & 0xff;
    
    // Add to TX buffer
    tx_seq_buf_add(&pkt->tx_seq_buf, pkt->send_seq, data, len);
    
    // Send it
    int result = stream_common_send(sc, data, len);
    
    pkt->send_seq++;
    
    // Update last sent time if not idle
    if (!pkt0_is_idle_pkt0(data, len)) {
        pkt->last_tracked_sent_at = time(NULL);
        
        // Signal interval reset (non-blocking)
        pkt->interval_reset_requested = true;
        pthread_cond_signal(&pkt->cond);
    }
    
    pthread_mutex_unlock(&pkt->mutex);
    
    return result;
}

// Send idle packet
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
        return stream_common_send(sc, data, sizeof(data));
    }
}

// Periodic send loop
static void* pkt0_loop(void* arg) {
    stream_common_t* sc = (stream_common_t*)arg;
    pkt0_t* pkt = sc->pkt0;
    
    uint32_t interval_ms = PKT0_DEFAULT_SEND_INTERVAL_MS;
    
    while (!pkt->stop_requested) {
        pthread_mutex_lock(&pkt->mutex);
        
        // Wait for timeout or signal
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += interval_ms / 1000;
        ts.tv_nsec += (interval_ms % 1000) * 1000000;
        if (ts.tv_nsec >= 1000000000) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000;
        }
        
        int result = pthread_cond_timedwait(&pkt->cond, &pkt->mutex, &ts);
        
        if (pkt->stop_requested) {
            pthread_mutex_unlock(&pkt->mutex);
            break;
        }
        
        // Check for interval reset
        if (pkt->interval_reset_requested) {
            pkt->interval_reset_requested = false;
            interval_ms = PKT0_DEFAULT_SEND_INTERVAL_MS;
            pthread_mutex_unlock(&pkt->mutex);
            continue;
        }
        
        pthread_mutex_unlock(&pkt->mutex);
        
        // Timeout - send idle
        if (result == ETIMEDOUT) {
            if (pkt0_send_idle(pkt, sc, true, 0) != 0) {
                log_error("%s: failed to send idle", sc->name);
            }
            
            // Check if we should switch to idle interval
            time_t now = time(NULL);
            if (difftime(now, pkt->last_tracked_sent_at) >= (PKT0_IDLE_AFTER_MS / 1000)) {
                interval_ms = PKT0_IDLE_SEND_INTERVAL_MS;
            } else {
                interval_ms = PKT0_DEFAULT_SEND_INTERVAL_MS;
            }
        }
    }
    
    return NULL;
}

// Start periodic send
void pkt0_start_periodic_send(pkt0_t* pkt, stream_common_t* sc) {
    pkt->stop_requested = false;
    pkt->thread_running = true;
    
    if (pthread_create(&pkt->thread, NULL, pkt0_loop, sc) != 0) {
        log_error("failed to create pkt0 thread");
        pkt->thread_running = false;
    }
}

// Stop periodic send
void pkt0_stop_periodic_send(pkt0_t* pkt) {
    if (!pkt->thread_running) {
        return;
    }
    
    pkt->stop_requested = true;
    pthread_cond_signal(&pkt->cond);
    pthread_join(pkt->thread, NULL);
    pkt->thread_running = false;
}

// Initialize pkt0
void pkt0_init(pkt0_t* pkt, stream_common_t* sc) {
    (void)sc;  // Unused for now
    
    memset(pkt, 0, sizeof(pkt0_t));
    
    pkt->send_seq = 1;
    pkt->last_tracked_sent_at = time(NULL);
    
    pthread_mutex_init(&pkt->mutex, NULL);
    pthread_cond_init(&pkt->cond, NULL);
    
    // Initialize TX buffer (capacity: 100 packets)
    tx_seq_buf_init(&pkt->tx_seq_buf, 100);
}

// Deinitialize pkt0
void pkt0_deinit(pkt0_t* pkt) {
    if (!pkt) {
        return;
    }
    
    pkt0_stop_periodic_send(pkt);
    tx_seq_buf_deinit(&pkt->tx_seq_buf);
    pthread_mutex_destroy(&pkt->mutex);
    pthread_cond_destroy(&pkt->cond);
}
