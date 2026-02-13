#ifndef KAPPANHANG_AUDIO_H
#define KAPPANHANG_AUDIO_H

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>

// Audio constants
#define AUDIO_SAMPLE_RATE 48000
#define AUDIO_SAMPLE_BYTES 2
#define AUDIO_FRAME_LENGTH_MS 20
#define AUDIO_FRAME_SIZE ((AUDIO_SAMPLE_RATE * AUDIO_SAMPLE_BYTES * AUDIO_FRAME_LENGTH_MS) / 1000)

// Audio system structure
typedef struct audio_system {
    char* device_name;
    bool initialized;
    
    pthread_t thread;
    bool thread_running;
    bool stop_requested;
    
    // Channels for audio data
    pthread_mutex_t play_mutex;
    pthread_cond_t play_cond;
    uint8_t* play_buffer;
    size_t play_buffer_size;
    size_t play_buffer_len;
    
    pthread_mutex_t rec_mutex;
    pthread_cond_t rec_cond;
    uint8_t* rec_buffer;
    size_t rec_buffer_size;
    size_t rec_buffer_len;
    
    // Playback/record state
    bool playback_enabled;
    bool recording_enabled;
    
    // Virtual soundcard (TODO: implement)
    // PulseAudio source/sink
    
} audio_system_t;

// Global audio system
extern audio_system_t g_audio_system;

// Initialize audio system
int audio_init_if_needed(const char* device_name);

// Deinitialize audio system
void audio_deinit(void);

// Toggle playback to default soundcard
void audio_toggle_playback(void);

// Toggle recording from default soundcard
void audio_toggle_recording(void);

// Queue audio for playback
int audio_queue_play(const uint8_t* data, size_t len);

// Get recorded audio (blocking)
int audio_get_recorded(uint8_t* data, size_t len, uint32_t timeout_ms);

#endif // KAPPANHANG_AUDIO_H
