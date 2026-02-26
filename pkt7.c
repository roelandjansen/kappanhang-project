#include "pkt7.h"
#include "stream_common.h"
#include "log.h"
#include "status_log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

uint32_t g_control_stream_latency_ms = 0;

void pkt7_init(pkt7_t* pkt) {
    memset(pkt, 0, sizeof(pkt7_t));
    pthread_mutex_init(&pkt->mutex, NULL);
    pthread_cond_init(&pkt->cond, NULL);
    pkt->urandom_fd = open("/dev/urandom", O_RDONLY);
}

void pkt7_deinit(pkt7_t* pkt) {
    if (pkt->urandom_fd >= 0) {
        close(pkt->urandom_fd);
        pkt->urandom_fd = -1;
    }
    pthread_mutex_destroy(&pkt->mutex);
    pthread_cond_destroy(&pkt->cond);
}

bool pkt7_is_pkt7(const uint8_t* data, size_t len) {
    return len == 21 && memcmp(&data[1], "\x00\x00\x00\x07\x00", 5) == 0;
}

static uint32_t timespec_diff_ms(struct timespec* start, struct timespec* end) {
    uint32_t sec_diff = end->tv_sec - start->tv_sec;
    int32_t nsec_diff = end->tv_nsec - start->tv_nsec;
    return (sec_diff * 1000) + (nsec_diff / 1000000);
}

static uint8_t pkt7_get_random_byte(pkt7_t* pkt) {
    uint8_t byte;
    if (pkt->urandom_fd >= 0 && read(pkt->urandom_fd, &byte, 1) == 1)
        return byte;
    return rand() & 0xff;
}

// All pkt7 packets bypass pkt0 tracking — they manage their own seq numbers
// at [6][7] and must not go through pkt0 which would overwrite them.
static int pkt7_send_do(pkt7_t* pkt, stream_common_t* sc,
                        const uint8_t* reply_id, uint16_t seq, uint8_t rand_byte) {
    uint8_t reply_flag = 0x00;
    uint8_t reply_id_buf[4];
    if (!reply_id) {
        reply_id_buf[0] = rand_byte;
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
    return stream_common_send_raw(sc, data, sizeof(data));
}

int pkt7_send(pkt7_t* pkt, stream_common_t* sc) {
    // Generate random byte outside critical section to avoid blocking read() under mutex
    uint8_t rand_byte = pkt7_get_random_byte(pkt);

    pthread_mutex_lock(&pkt->mutex);
    clock_gettime(CLOCK_REALTIME, &pkt->last_send_at);
    int result = pkt7_send_do(pkt, sc, NULL, pkt->send_seq, rand_byte);
    pkt->send_seq++;
    pthread_mutex_unlock(&pkt->mutex);
    return result;
}

int pkt7_send_reply(pkt7_t* pkt, stream_common_t* sc,
                    const uint8_t* reply_id, uint16_t seq) {
    return pkt7_send_do(pkt, sc, reply_id, seq, 0);  // rand_byte unused when reply_id provided
}

int pkt7_handle(pkt7_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len) {
    if (len != 21) return 0;
    uint16_t got_seq = data[6] | (data[7] << 8);
    if (data[16] == 0x00) {
        // Request from radio — always reply
        pkt7_send_reply(pkt, sc, &data[17], got_seq);
    } else {
        // Reply to our request — update latency/timeout
        if (pkt->thread_running) {
            pthread_mutex_lock(&pkt->mutex);
            if (pkt->check_ping_timeout)
                pkt->timeout_at = time(NULL) + (PKT7_TIMEOUT_DURATION_MS / 1000);
            if (strcmp(sc->name, "control") == 0) {
                struct timespec now;
                clock_gettime(CLOCK_REALTIME, &now);
                uint32_t rtt_ms = timespec_diff_ms(&pkt->last_send_at, &now);
                pkt->latency_ms = (pkt->latency_ms == 0) ? rtt_ms
                                                          : (pkt->latency_ms + rtt_ms) / 2;
                g_control_stream_latency_ms = pkt->latency_ms;
                status_log_report_rtt_latency(pkt->latency_ms);
            }
            pthread_mutex_unlock(&pkt->mutex);
        }
    }
    return 0;
}

static void* pkt7_loop(void* arg) {
    stream_common_t* sc = (stream_common_t*)arg;
    pkt7_t* pkt = sc->pkt7;
    uint32_t interval_ms = PKT7_SEND_INTERVAL_MS;
    while (!pkt->stop_requested) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec  += interval_ms / 1000;
        ts.tv_nsec += (interval_ms % 1000) * 1000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_mutex_lock(&pkt->mutex);
        int result = pthread_cond_timedwait(&pkt->cond, &pkt->mutex, &ts);
        pthread_mutex_unlock(&pkt->mutex);
        if (pkt->stop_requested) break;
        if (pkt->check_ping_timeout && pkt->timeout_at != 0) {
            if (time(NULL) >= pkt->timeout_at) {
                log_error("%s: ping timeout", sc->name);
                pkt->timeout_at = 0;
            }
        }
        if (result == ETIMEDOUT) {
            if (pkt7_send(pkt, sc) != 0)
                log_error("%s: failed to send pkt7", sc->name);
        }
    }
    return NULL;
}

void pkt7_start_periodic_send(pkt7_t* pkt, stream_common_t* sc,
                               uint16_t first_seq_no, bool check_ping_timeout) {
    pthread_mutex_lock(&pkt->mutex);
    pkt->send_seq = first_seq_no;
    pkt->inner_send_seq = 0x8304;
    pkt->check_ping_timeout = check_ping_timeout;
    pkt->stop_requested = false;
    pkt->thread_running = true;
    if (check_ping_timeout)
        pkt->timeout_at = time(NULL) + (PKT7_TIMEOUT_DURATION_MS / 1000);
    pthread_mutex_unlock(&pkt->mutex);
    if (pthread_create(&pkt->thread, NULL, pkt7_loop, sc) != 0) {
        log_error("failed to create pkt7 thread");
        pkt->thread_running = false;
    }
}

// Stop periodic send — signal must be sent while holding mutex to avoid race
void pkt7_stop_periodic_send(pkt7_t* pkt) {
    if (!pkt->thread_running) return;
    pthread_mutex_lock(&pkt->mutex);
    pkt->stop_requested = true;
    pthread_cond_signal(&pkt->cond);
    pthread_mutex_unlock(&pkt->mutex);
    pthread_join(pkt->thread, NULL);
    pkt->thread_running = false;
}
