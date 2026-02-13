#include "pkt7.h"
#include "log.h"
#include "status_log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

// Global control stream latency (for status reporting)

// Global control stream latency (for status reporting and seqbuf timeout)
uint32_t g_control_stream_latency_ms = 0;


// Initialize pkt7
void pkt7_init(pkt7_t* pkt) {
    memset(pkt, 0, sizeof(pkt7_t));
    pthread_mutex_init(&pkt->mutex, NULL);
    pthread_cond_init(&pkt->cond, NULL);
}

// Check if packet is pkt7
bool pkt7_is_pkt7(const uint8_t* data, size_t len) {
    // First byte can be 0x15 or 0x00, so we check bytes 1-5
    return len == 21 && memcmp(&data[1], "\x00\x00\x00\x07\x00", 5) == 0;
}

// Get time difference in milliseconds
static uint32_t timespec_diff_ms(struct timespec* start, struct timespec* end) {
    uint32_t sec_diff = end->tv_sec - start->tv_sec;
    int32_t nsec_diff = end->tv_nsec - start->tv_nsec;
    
    return (sec_diff * 1000) + (nsec_diff / 1000000);
}

// Send pkt7 implementation
static int pkt7_send_do(pkt7_t* pkt, stream_common_t* sc, 
                       const uint8_t* reply_id, uint16_t seq) {
    uint8_t reply_flag = 0x00;
    uint8_t reply_id_buf[4];
    
    if (!reply_id) {
        // Generate new reply ID
        int fd = open("/dev/urandom", O_RDONLY);
        if (fd >= 0) {
            read(fd, &reply_id_buf[0], 1);
            close(fd);
        } else {
            reply_id_buf[0] = rand() & 0xff;
        }
        
        reply_id_buf[1] = pkt->inner_send_seq & 0xff;
        reply_id_buf[2] = (pkt->inner_send_seq >> 8) & 0xff;
        reply_id_buf[3] = 0x06;
        
        pkt->inner_send_seq++;
        reply_id = reply_id_buf;
    } else {
        reply_flag = 0x01;
    }
    
    uint8_t data[21] = {
        0x15, 0x00, 0x00, 0x00, 0x07, 0x00,
        seq & 0xff, (seq >> 8) & 0xff,
        (sc->local_sid >> 24) & 0xff, (sc->local_sid >> 16) & 0xff,
        (sc->local_sid >> 8) & 0xff, sc->local_sid & 0xff,
        (sc->remote_sid >> 24) & 0xff, (sc->remote_sid >> 16) & 0xff,
        (sc->remote_sid >> 8) & 0xff, sc->remote_sid & 0xff,
        reply_flag,
        reply_id[0], reply_id[1], reply_id[2], reply_id[3]
    };
    
    return stream_common_send(sc, data, sizeof(data));
}

// Send pkt7 request
int pkt7_send(pkt7_t* pkt, stream_common_t* sc) {
    pthread_mutex_lock(&pkt->mutex);
    
    clock_gettime(CLOCK_REALTIME, &pkt->last_send_at);
    
    int result = pkt7_send_do(pkt, sc, NULL, pkt->send_seq);
    
    pkt->send_seq++;
    
    pthread_mutex_unlock(&pkt->mutex);
    
    return result;
}

// Send pkt7 reply
int pkt7_send_reply(pkt7_t* pkt, stream_common_t* sc, 
                   const uint8_t* reply_id, uint16_t seq) {
    return pkt7_send_do(pkt, sc, reply_id, seq);
}

// Handle received pkt7
int pkt7_handle(pkt7_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len) {
    if (len != 21) {
        return 0;
    }
    
    uint16_t got_seq = data[6] | (data[7] << 8);
    
    if (data[16] == 0x00) {
        // This is a pkt7 request from the radio - send reply
        if (pkt->thread_running) {
            // Extract reply ID (bytes 17-20)
            pkt7_send_reply(pkt, sc, &data[17], got_seq);
        }
    } else {
        // This is a pkt7 reply to our request
        if (pkt->thread_running) {
            pthread_mutex_lock(&pkt->mutex);
            
            // Reset timeout
            if (pkt->check_ping_timeout) {
                pkt->timeout_at = time(NULL) + (PKT7_TIMEOUT_DURATION_MS / 1000);
            }
            
            // Measure latency (only on control stream)
            if (strcmp(sc->name, "control") == 0) {
                struct timespec now;
                clock_gettime(CLOCK_REALTIME, &now);
                
                uint32_t rtt_ms = timespec_diff_ms(&pkt->last_send_at, &now);
                
                // Simple moving average
                if (pkt->latency_ms == 0) {
                    pkt->latency_ms = rtt_ms;
                } else {
                    pkt->latency_ms = (pkt->latency_ms + rtt_ms) / 2;
                }
                
                g_control_stream_latency_ms = pkt->latency_ms;
                status_log_report_rtt_latency(pkt->latency_ms);
            }
            
            pthread_mutex_unlock(&pkt->mutex);
        }
    }
    
    return 0;
}

// Loop thread
static void* pkt7_loop(void* arg) {
    stream_common_t* sc = (stream_common_t*)arg;
    pkt7_t* pkt = sc->pkt7;
    
    uint32_t interval_ms = PKT7_SEND_INTERVAL_MS;
    
    while (!pkt->stop_requested) {
        // Wait for interval
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += interval_ms / 1000;
        ts.tv_nsec += (interval_ms % 1000) * 1000000;
        if (ts.tv_nsec >= 1000000000) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000;
        }
        
        pthread_mutex_lock(&pkt->mutex);
        int result = pthread_cond_timedwait(&pkt->cond, &pkt->mutex, &ts);
        pthread_mutex_unlock(&pkt->mutex);
        
        if (pkt->stop_requested) {
            break;
        }
        
        // Check for timeout (if enabled)
        if (pkt->check_ping_timeout && pkt->timeout_at != 0) {
            time_t now = time(NULL);
            if (now >= pkt->timeout_at) {
                log_error("%s: ping timeout", sc->name);
                // Report error (would call report_error in real implementation)
                pkt->timeout_at = 0;
            }
        }
        
        // Send on timeout
        if (result == ETIMEDOUT) {
            if (pkt7_send(pkt, sc) != 0) {
                log_error("%s: failed to send pkt7", sc->name);
            }
        }
    }
    
    return NULL;
}

// Start periodic send
void pkt7_start_periodic_send(pkt7_t* pkt, stream_common_t* sc, 
                              uint16_t first_seq_no, bool check_ping_timeout) {
    pthread_mutex_lock(&pkt->mutex);
    
    pkt->send_seq = first_seq_no;
    pkt->inner_send_seq = 0x8304;
    pkt->check_ping_timeout = check_ping_timeout;
    pkt->stop_requested = false;
    pkt->thread_running = true;
    
    if (check_ping_timeout) {
        pkt->timeout_at = time(NULL) + (PKT7_TIMEOUT_DURATION_MS / 1000);
    }
    
    pthread_mutex_unlock(&pkt->mutex);
    
    if (pthread_create(&pkt->thread, NULL, pkt7_loop, sc) != 0) {
        log_error("failed to create pkt7 thread");
        pkt->thread_running = false;
    }
}

// Stop periodic send
void pkt7_stop_periodic_send(pkt7_t* pkt) {
    if (!pkt->thread_running) {
        return;
    }
    
    pkt->stop_requested = true;
    pthread_cond_signal(&pkt->cond);
    pthread_join(pkt->thread, NULL);
    pkt->thread_running = false;
}
