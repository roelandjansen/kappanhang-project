#ifndef KAPPANHANG_AUDIO_STREAM_H
#define KAPPANHANG_AUDIO_STREAM_H

#include "stream_common.h"
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>
#include <pulse/simple.h>

//
// Audio stream constants
//

#define AUDIO_SAMPLE_RATE          48000        // Sample rate (Hz)
#define AUDIO_TIMEOUT_DURATION_MS  5000         // Audio timeout (ms)
#define AUDIO_RX_SEQ_BUF_LENGTH_MS 100          // RX sequence buffer length (ms)

#define AUDIO_PART1_PCM_SIZE       1364         // Part 1 PCM data size (bytes)
#define AUDIO_PART2_PCM_SIZE       556          // Part 2 PCM data size (bytes)
#define AUDIO_TOTAL_PCM_SIZE       1920         // Total PCM size (part1 + part2)

//
// RX audio source selection
//

typedef enum {
	AUDIO_SRC_RIG,           // Rig's own RX audio via RS-BA1 (default)
	AUDIO_SRC_KIWI,          // Remote KiwiSDR RX audio
} audio_source_t;

//
// Audio stream context
//

typedef struct audio_stream {
	stream_common_t common;                 // Base stream (UDP socket, threads, etc.)

	pthread_t       thread;                 // Main audio thread
	bool            thread_running;         // Thread running flag
	bool            stop_requested;         // Stop requested flag
	pthread_cond_t  cond;                   // Condition variable
	pthread_mutex_t mutex;                  // Mutex for thread synchronization

	time_t          timeout_at;             // Audio timeout timestamp
	bool            received_audio;         // Received any audio yet?
	time_t          last_audio_at;          // When we last received audio (for diagnostics)
	uint16_t        last_received_seq;      // Last received sequence number
	time_t          server_audio_time;      // Server audio timestamp


	uint16_t        audio_send_seq;         // TX sequence number
	bool            tx_active;              // TX audio active (mic capture running)

	char*           device_name;            // Audio device name
	bool            initialized;            // Stream initialized?

	//
	// PulseAudio playback (protected by pa_mutex)
	//

	pa_simple*      playback_stream;        // PulseAudio stream handle
	bool            playback_enabled;       // Playback enabled?
	pthread_mutex_t pa_mutex;               // PulseAudio mutex

	//
	// PulseAudio capture (TX mic input)
	//

	pa_simple*      capture_stream;         // PulseAudio capture stream
	bool            capture_enabled;        // Capture running?
	pthread_t       capture_thread;         // Capture read thread
	bool            capture_thread_running; // Capture thread active?

} audio_stream_t;

//
// Sequence buffer entry
//

struct seq_buf_entry {
	uint16_t seq;                           // Sequence number
	uint8_t* data;                          // Packet data
	size_t   len;                           // Data length
};

//
// Audio stream functions
//

int  audio_stream_init(const char* dev_name);   // Initialize audio stream
void audio_stream_deinit(void);                 // Deinitialize audio stream
void audio_stream_keep_monitor_state(void);     // Before a reconnect: next init keeps speaker on/off
void audio_stream_toggle_playback(void);        // Toggle playback on/off
void audio_stream_toggle_recording(void);       // Toggle PTT (TX audio TODO)

//
// RX source switching
//

void audio_stream_toggle_source(void);          // Switch between rig and Kiwi RX audio

// Called by the Kiwi backend (audio_kiwi.c) with decoded S16LE mono PCM
// at 48kHz. Dropped silently unless AUDIO_SRC_KIWI is the active source.
void audio_stream_inject_pcm(const uint8_t* data, size_t len);

#endif // KAPPANHANG_AUDIO_STREAM_H
