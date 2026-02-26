#ifndef KAPPANHANG_PKT7_H
#define KAPPANHANG_PKT7_H
#include "stream_common.h"
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

// Timing constants
#define PKT7_SEND_INTERVAL_MS 3000      // 3 seconds
#define PKT7_TIMEOUT_DURATION_MS 3000   // 3 seconds

// pkt7 handler structure
typedef struct pkt7 {
    uint16_t send_seq;
    uint16_t inner_send_seq;

    // Periodic sending
    pthread_t thread;
    bool thread_running;
    bool stop_requested;
    bool check_ping_timeout;

    // Timing
    struct timespec last_send_at;
    time_t timeout_at;
    uint32_t latency_ms;

    // /dev/urandom fd, opened once at init to avoid blocking read() under mutex
    int urandom_fd;

    pthread_mutex_t mutex;
    pthread_cond_t cond;

} pkt7_t;

// Initialize/deinitialize pkt7
void pkt7_init(pkt7_t* pkt);
void pkt7_deinit(pkt7_t* pkt);

// Check if packet is pkt7
bool pkt7_is_pkt7(const uint8_t* data, size_t len);

// Handle received pkt7
int pkt7_handle(pkt7_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len);

// Send pkt7 (request)
int pkt7_send(pkt7_t* pkt, stream_common_t* sc);

// Send pkt7 reply
int pkt7_send_reply(pkt7_t* pkt, stream_common_t* sc, const uint8_t* reply_id, uint16_t seq);

// Start/stop periodic sending
void pkt7_start_periodic_send(pkt7_t* pkt, stream_common_t* sc,
                               uint16_t first_seq_no, bool check_ping_timeout);
void pkt7_stop_periodic_send(pkt7_t* pkt);

// Exposed for global latency reporting
extern uint32_t g_control_stream_latency_ms;

#endif // KAPPANHANG_PKT7_H
