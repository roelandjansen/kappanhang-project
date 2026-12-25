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
// - Sliding window tracking (15 minutes) for hourly rate estimation
// - Packet loss tracking
// - Retransmit tracking
// - Human-readable formatting (B, KB, MB, GB)
//
// Updated by network code (stream_common, pkt0, etc.) on every packet TX/RX.
// Read by status_log for display.
//

#define SLIDING_WINDOW_SECONDS 900  // 15 minutes

//
// Sliding window sample
//

typedef struct {
	time_t   timestamp;
	uint64_t bytes_up;
	uint64_t bytes_down;
} window_sample_t;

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

	// Sliding window for hourly rate estimation
	window_sample_t window_start;       // Sample at window start
	time_t          window_updated;     // Last window update time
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
	.last_reset = 0,
	.window_start = {0, 0, 0},
	.window_updated = 0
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
	g_netstat.window_start.timestamp = 0;
	g_netstat.window_start.bytes_up = 0;
	g_netstat.window_start.bytes_down = 0;
	g_netstat.window_updated = 0;
	pthread_mutex_unlock(&g_netstat.mutex);
}

//
// Get current statistics
//
// Calculates bytes-per-second rates based on delta since last call.
// Updates sliding window for hourly rate estimation.
// Called periodically by status_log for display updates.
//

void netstat_get(uint64_t* up_bps, uint64_t* down_bps,
                 uint32_t* total, uint32_t* lost, uint32_t* retransmits) {
	pthread_mutex_lock(&g_netstat.mutex);

	time_t now = time(NULL);

	// Update sliding window if needed
	if (g_netstat.window_start.timestamp == 0) {
		// Initialize window
		g_netstat.window_start.timestamp = now;
		g_netstat.window_start.bytes_up = g_netstat.bytes_up;
		g_netstat.window_start.bytes_down = g_netstat.bytes_down;
		g_netstat.window_updated = now;
	} else {
		// Check if window needs rotation
		time_t window_age = now - g_netstat.window_start.timestamp;
		if (window_age > SLIDING_WINDOW_SECONDS) {
			// Rotate window - move start forward
			g_netstat.window_start.timestamp = now - SLIDING_WINDOW_SECONDS;
			// Estimate bytes at new window start (linear interpolation)
			double progress = (double)SLIDING_WINDOW_SECONDS / (double)window_age;
			uint64_t delta_up = g_netstat.bytes_up - g_netstat.window_start.bytes_up;
			uint64_t delta_down = g_netstat.bytes_down - g_netstat.window_start.bytes_down;
			g_netstat.window_start.bytes_up = g_netstat.bytes_up - (uint64_t)(delta_up * progress);
			g_netstat.window_start.bytes_down = g_netstat.bytes_down - (uint64_t)(delta_down * progress);
		}
		g_netstat.window_updated = now;
	}

	// Calculate bytes per second since the last measurement
	time_t elapsed = now - g_netstat.last_reset;

	if (elapsed > 0) {
		// The first call has no earlier measurement: only take the baseline
		if (g_netstat.last_reset != 0) {
			g_netstat.up_bps = (g_netstat.bytes_up - g_netstat.last_up) / (uint64_t)elapsed;
			g_netstat.down_bps = (g_netstat.bytes_down - g_netstat.last_down) / (uint64_t)elapsed;
		}
		g_netstat.last_up = g_netstat.bytes_up;
		g_netstat.last_down = g_netstat.bytes_down;
		g_netstat.last_reset = now;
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
// Get hourly rate estimates
//
// Extrapolates current bandwidth over a 1-hour period based on
// the 15-minute sliding window.
//
// Returns estimated bytes per hour for upload and download.
//

void netstat_get_hourly_estimate(uint64_t* up_per_hour, uint64_t* down_per_hour) {
	pthread_mutex_lock(&g_netstat.mutex);

	*up_per_hour = 0;
	*down_per_hour = 0;

	if (g_netstat.window_start.timestamp > 0) {
		time_t now = time(NULL);
		time_t window_duration = now - g_netstat.window_start.timestamp;

		if (window_duration > 0) {
			uint64_t window_up = g_netstat.bytes_up - g_netstat.window_start.bytes_up;
			uint64_t window_down = g_netstat.bytes_down - g_netstat.window_start.bytes_down;

			// Extrapolate to 1 hour (3600 seconds)
			*up_per_hour = (window_up * 3600) / window_duration;
			*down_per_hour = (window_down * 3600) / window_duration;
		}
	}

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
