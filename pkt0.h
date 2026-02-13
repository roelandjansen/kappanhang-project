#ifndef KAPPANHANG_PKT0_H
#define KAPPANHANG_PKT0_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

// Forward declaration
typedef struct stream_common stream_common_t;

// Timing constants
#define PKT0_DEFAULT_SEND_INTERVAL_MS 100
#define PKT0_IDLE_AFTER_MS 1000
#define PKT0_IDLE_SEND_INTERVAL_MS 1000

// TX sequence buffer (stores sent packets for retransmission)
typedef struct {
    uint8_t** packets;
    size_t* packet_lens;
    uint16_t* seq_nums;
    time_t* added_at;  // Timestamps for purging old entries
    size_t capacity;
    size_t count;
    pthread_mutex_t mutex;
} tx_seq_buf_t;

// pkt0 handler structure
typedef struct pkt0 {
    uint16_t send_seq;
    pthread_mutex_t mutex;
    
    // Periodic sending
    pthread_t thread;
    bool thread_running;
    bool stop_requested;
    bool interval_reset_requested;
    pthread_cond_t cond;
    
    time_t last_tracked_sent_at;
    
    // TX buffer for retransmission
    tx_seq_buf_t tx_seq_buf;
    
} pkt0_t;

// Initialize pkt0
void pkt0_init(pkt0_t* pkt, stream_common_t* sc);

// Check if packet is pkt0
bool pkt0_is_pkt0(const uint8_t* data, size_t len);

// Check if packet is idle pkt0
bool pkt0_is_idle_pkt0(const uint8_t* data, size_t len);

// Handle received pkt0
int pkt0_handle(pkt0_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len);

// Send tracked packet (adds to retransmit buffer)
int pkt0_send_tracked_packet(pkt0_t* pkt, stream_common_t* sc, uint8_t* data, size_t len);

// Send idle packet
int pkt0_send_idle(pkt0_t* pkt, stream_common_t* sc, bool tracked, uint16_t seq_if_untracked);

// Start/stop periodic sending
void pkt0_start_periodic_send(pkt0_t* pkt, stream_common_t* sc);
void pkt0_stop_periodic_send(pkt0_t* pkt);
void pkt0_deinit(pkt0_t* pkt);

// Retransmit range
int pkt0_retransmit_range(pkt0_t* pkt, stream_common_t* sc, uint16_t start, uint16_t end);

// TX sequence buffer functions
void tx_seq_buf_init(tx_seq_buf_t* buf, size_t capacity);
void tx_seq_buf_deinit(tx_seq_buf_t* buf);
void tx_seq_buf_add(tx_seq_buf_t* buf, uint16_t seq_num, const uint8_t* data, size_t len);
uint8_t* tx_seq_buf_get(tx_seq_buf_t* buf, uint16_t seq_num, size_t* out_len);

#endif // KAPPANHANG_PKT0_H
