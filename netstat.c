#include "netstat.h"
#include <stdio.h>
#include <string.h>
#include <pthread.h>

//
// Network statistics tracker
//
// Tracks upload/download bandwidth, packet loss, and retransmits.
// Thread-safe for concurrent updates from network code.
//
// Features:
// - Real-time bandwidth calculation (bytes per second)
// - Cumulative byte counters (upload/download)
// - Packet loss tracking
// - Retransmit tracking
// - Human-readable formatting (B, KB, MB, GB)
//
// Updated by network code (stream_common, pkt0, etc.) on every packet TX/RX.
// Read by status_log for display.
//

//
// Network statistics structure
//

typedef struct {
	pthread_mutex_t mutex;              // Thread safety
	uint64_t        bytes_up;           // Total bytes transmitted
	uint64_t        bytes_down;         // Total bytes received
	uint64_t        last_up;            // Bytes at last BPS calculation
	uint64_t        last_down;          // Bytes at last BPS calculation
	uint64_t        up_bps;             // Upload rate (bytes per second)
	uint64_t        down_bps;           // Download rate (bytes per second)
	uint32_t        total_packets;      // Total packets received
	uint32_t        lost_packets;       // Lost packet count
	uint32_t        retransmit_packets; // Retransmit count
	time_t          last_reset;         // Time of last reset (for BPS calculation)
} netstat_t;

//
// Global network statistics
//

static netstat_t g_netstat = {
	.mutex = PTHREAD_MUTEX_INITIALIZER,
	.bytes_up = 0,
	.bytes_down = 0,
	.last_up = 0,
	.last_down = 0,
	.up_bps = 0,
	.down_bps = 0,
	.total_packets = 0,
	.lost_packets = 0,
	.retransmit_packets = 0,
	.last_reset = 0
};

//
// Reset all statistics to zero
//

void netstat_reset(void) {
	pthread_mutex_lock(&g_netstat.mutex);
	g_netstat.bytes_up = 0;
	g_netstat.bytes_down = 0;
	g_netstat.last_up = 0;
	g_netstat.last_down = 0;
	g_netstat.up_bps = 0;
	g_netstat.down_bps = 0;
	g_netstat.total_packets = 0;
	g_netstat.lost_packets = 0;
	g_netstat.retransmit_packets = 0;
	g_netstat.last_reset = time(NULL);
	pthread_mutex_unlock(&g_netstat.mutex);
}

//
// Get current statistics
//
// Calculates bytes-per-second rates based on delta since last call.
// Called periodically by status_log for display updates.
//

void netstat_get(uint64_t* up_bps, uint64_t* down_bps,
                 uint32_t* total, uint32_t* lost, uint32_t* retransmits) {
	pthread_mutex_lock(&g_netstat.mutex);

	// Calculate bytes per second (simple delta since last call)
	time_t now = time(NULL);
	time_t elapsed = now - g_netstat.last_reset;

	if (elapsed > 0) {
		// BPS = delta bytes since last measurement
		g_netstat.up_bps = (g_netstat.bytes_up - g_netstat.last_up);
		g_netstat.down_bps = (g_netstat.bytes_down - g_netstat.last_down);
		g_netstat.last_up = g_netstat.bytes_up;
		g_netstat.last_down = g_netstat.bytes_down;
	}

	// Return current values
	*up_bps = g_netstat.up_bps;
	*down_bps = g_netstat.down_bps;
	*total = g_netstat.total_packets;
	*lost = g_netstat.lost_packets;
	*retransmits = g_netstat.retransmit_packets;

	pthread_mutex_unlock(&g_netstat.mutex);
}

//
// Format byte count for human-readable display
//
// Examples:
//   512       → "512B"
//   2048      → "2.0KB"
//   1500000   → "1.4MB"
//   2147483648 → "2.0GB"
//
// Thread-safe via thread-local storage.
//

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

//
// Statistics update functions (called by network code)
//

//
// Add transmitted bytes to upload counter
//

void netstat_add_tx_bytes(uint64_t bytes) {
	pthread_mutex_lock(&g_netstat.mutex);
	g_netstat.bytes_up += bytes;
	pthread_mutex_unlock(&g_netstat.mutex);
}

//
// Add received bytes to download counter
//

void netstat_add_rx_bytes(uint64_t bytes) {
	pthread_mutex_lock(&g_netstat.mutex);
	g_netstat.bytes_down += bytes;
	pthread_mutex_unlock(&g_netstat.mutex);
}

//
// Add received packet to total counter
//

void netstat_add_rx_packet(void) {
	pthread_mutex_lock(&g_netstat.mutex);
	g_netstat.total_packets++;
	pthread_mutex_unlock(&g_netstat.mutex);
}

//
// Increment lost packet counter
//

void netstat_add_lost_packet(void) {
	pthread_mutex_lock(&g_netstat.mutex);
	g_netstat.lost_packets++;
	pthread_mutex_unlock(&g_netstat.mutex);
}

//
// Increment retransmit counter
//

void netstat_add_retransmit(void) {
	pthread_mutex_lock(&g_netstat.mutex);
	g_netstat.retransmit_packets++;
	pthread_mutex_unlock(&g_netstat.mutex);
}
