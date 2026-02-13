#include "netstat.h"
#include <stdio.h>
#include <string.h>
#include <pthread.h>

// Network statistics
typedef struct {
    pthread_mutex_t mutex;
    uint64_t bytes_up;
    uint64_t bytes_down;
    uint64_t last_up;
    uint64_t last_down;
    uint64_t up_bps;
    uint64_t down_bps;
    uint32_t lost_packets;
    uint32_t retransmit_packets;
    time_t last_reset;
} netstat_t;

static netstat_t g_netstat = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .bytes_up = 0,
    .bytes_down = 0,
    .last_up = 0,
    .last_down = 0,
    .up_bps = 0,
    .down_bps = 0,
    .lost_packets = 0,
    .retransmit_packets = 0,
    .last_reset = 0
};

void netstat_reset(void) {
    pthread_mutex_lock(&g_netstat.mutex);
    g_netstat.bytes_up = 0;
    g_netstat.bytes_down = 0;
    g_netstat.last_up = 0;
    g_netstat.last_down = 0;
    g_netstat.up_bps = 0;
    g_netstat.down_bps = 0;
    g_netstat.lost_packets = 0;
    g_netstat.retransmit_packets = 0;
    g_netstat.last_reset = time(NULL);
    pthread_mutex_unlock(&g_netstat.mutex);
}

void netstat_get(uint64_t* up_bps, uint64_t* down_bps, 
                 uint32_t* lost, uint32_t* retransmits) {
    pthread_mutex_lock(&g_netstat.mutex);
    
    // Calculate bytes per second (simple moving average)
    time_t now = time(NULL);
    time_t elapsed = now - g_netstat.last_reset;
    
    if (elapsed > 0) {
        g_netstat.up_bps = (g_netstat.bytes_up - g_netstat.last_up);
        g_netstat.down_bps = (g_netstat.bytes_down - g_netstat.last_down);
        g_netstat.last_up = g_netstat.bytes_up;
        g_netstat.last_down = g_netstat.bytes_down;
    }
    
    *up_bps = g_netstat.up_bps;
    *down_bps = g_netstat.down_bps;
    *lost = g_netstat.lost_packets;
    *retransmits = g_netstat.retransmit_packets;
    
    pthread_mutex_unlock(&g_netstat.mutex);
}

const char* netstat_format_byte_count(uint64_t bytes) {
    static __thread char buf[32];
    
    if (bytes < 1024) {
        snprintf(buf, sizeof(buf), "%luB", (unsigned long)bytes);
    } else if (bytes < 1024 * 1024) {
        snprintf(buf, sizeof(buf), "%.1fKB", (double)bytes / 1024.0);
    } else if (bytes < 1024 * 1024 * 1024) {
        snprintf(buf, sizeof(buf), "%.1fMB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(buf, sizeof(buf), "%.1fGB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
    
    return buf;
}

// Functions for updating stats (to be called by network code)
void netstat_add_tx_bytes(uint64_t bytes) {
    pthread_mutex_lock(&g_netstat.mutex);
    g_netstat.bytes_up += bytes;
    pthread_mutex_unlock(&g_netstat.mutex);
}

void netstat_add_rx_bytes(uint64_t bytes) {
    pthread_mutex_lock(&g_netstat.mutex);
    g_netstat.bytes_down += bytes;
    pthread_mutex_unlock(&g_netstat.mutex);
}

void netstat_add_lost_packet(void) {
    pthread_mutex_lock(&g_netstat.mutex);
    g_netstat.lost_packets++;
    pthread_mutex_unlock(&g_netstat.mutex);
}

void netstat_add_retransmit(void) {
    pthread_mutex_lock(&g_netstat.mutex);
    g_netstat.retransmit_packets++;
    pthread_mutex_unlock(&g_netstat.mutex);
}
