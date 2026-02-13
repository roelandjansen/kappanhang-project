#include "audio.h"
#include "utils.h"
#include "log.h"
#include "status_log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

// NOTE: This is a simplified stub implementation
// For full PulseAudio support, add:
// - #include <pulse/simple.h>
// - Link with -lpulse-simple -lpulse

audio_system_t g_audio_system = {0};

// Queue audio for playback
int audio_queue_play(const uint8_t* data, size_t len) {
    pthread_mutex_lock(&g_audio_system.play_mutex);
    
    // Check if buffer has space
    if (g_audio_system.play_buffer_len + len > g_audio_system.play_buffer_size) {
        // Buffer full - drop oldest data
        size_t drop = (g_audio_system.play_buffer_len + len) - g_audio_system.play_buffer_size;
        memmove(g_audio_system.play_buffer, 
                g_audio_system.play_buffer + drop,
                g_audio_system.play_buffer_len - drop);
        g_audio_system.play_buffer_len -= drop;
        log_debug("audio: dropped %zu bytes from play buffer", drop);
    }
    
    // Add new data
    memcpy(g_audio_system.play_buffer + g_audio_system.play_buffer_len, data, len);
    g_audio_system.play_buffer_len += len;
    
    // Signal waiting thread
    pthread_cond_signal(&g_audio_system.play_cond);
    
    pthread_mutex_unlock(&g_audio_system.play_mutex);
    return 0;
}
// Get recorded audio (blocking with timeout)
int audio_get_recorded(uint8_t* data, size_t len, uint32_t timeout_ms) {
    pthread_mutex_lock(&g_audio_system.rec_mutex);
    
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    
    // Wait for data
    while (g_audio_system.rec_buffer_len < len && !g_audio_system.stop_requested) {
        int result = pthread_cond_timedwait(&g_audio_system.rec_cond, 
                                            &g_audio_system.rec_mutex, &ts);
        if (result == ETIMEDOUT) {
            pthread_mutex_unlock(&g_audio_system.rec_mutex);
            return -1;
        }
    }
    
    if (g_audio_system.stop_requested) {
        pthread_mutex_unlock(&g_audio_system.rec_mutex);
        return -1;
    }
    
    // Copy data
    memcpy(data, g_audio_system.rec_buffer, len);
    
    // Remove from buffer
    memmove(g_audio_system.rec_buffer, g_audio_system.rec_buffer + len,
            g_audio_system.rec_buffer_len - len);
    g_audio_system.rec_buffer_len -= len;
    
    pthread_mutex_unlock(&g_audio_system.rec_mutex);
    return 0;
}

// Playback loop (would use PulseAudio in full implementation)
static void* audio_playback_loop(void* arg) {
    (void)arg;
    
    uint8_t frame[AUDIO_FRAME_SIZE];
    
    while (!g_audio_system.stop_requested) {
        pthread_mutex_lock(&g_audio_system.play_mutex);
        
        // Wait for data
        while (g_audio_system.play_buffer_len < AUDIO_FRAME_SIZE && 
               !g_audio_system.stop_requested) {
            pthread_cond_wait(&g_audio_system.play_cond, &g_audio_system.play_mutex);
        }
        
        if (g_audio_system.stop_requested) {
            pthread_mutex_unlock(&g_audio_system.play_mutex);
            break;
        }
        
        // Get frame
        memcpy(frame, g_audio_system.play_buffer, AUDIO_FRAME_SIZE);
        memmove(g_audio_system.play_buffer, 
                g_audio_system.play_buffer + AUDIO_FRAME_SIZE,
                g_audio_system.play_buffer_len - AUDIO_FRAME_SIZE);
        g_audio_system.play_buffer_len -= AUDIO_FRAME_SIZE;
        
        pthread_mutex_unlock(&g_audio_system.play_mutex);
        
        // TODO: Actually play via PulseAudio
        // pa_simple_write(playback_stream, frame, AUDIO_FRAME_SIZE, NULL);
        
        // For now, just simulate playback timing
        usleep((AUDIO_FRAME_LENGTH_MS * 1000) / 2);
    }
    
    return NULL;
}

// Recording loop (would use PulseAudio in full implementation)
static void* audio_recording_loop(void* arg) {
    (void)arg;
    
    uint8_t frame[AUDIO_FRAME_SIZE];
    
    while (!g_audio_system.stop_requested) {
        if (!g_audio_system.recording_enabled) {
            usleep(10000);  // 10ms
            continue;
        }
        
        // TODO: Actually record via PulseAudio
        // pa_simple_read(record_stream, frame, AUDIO_FRAME_SIZE, NULL);
        
        // For now, just simulate with silence
        memset(frame, 0, AUDIO_FRAME_SIZE);
        usleep(AUDIO_FRAME_LENGTH_MS * 1000);
        
        // Skip silence frames
        if (is_all_zero(frame, AUDIO_FRAME_SIZE)) {
            continue;
        }
        
        // Add to buffer
        pthread_mutex_lock(&g_audio_system.rec_mutex);
        
        if (g_audio_system.rec_buffer_len + AUDIO_FRAME_SIZE > g_audio_system.rec_buffer_size) {
            log_debug("audio: record buffer overflow");
            pthread_mutex_unlock(&g_audio_system.rec_mutex);
            continue;
        }
        
        memcpy(g_audio_system.rec_buffer + g_audio_system.rec_buffer_len, 
               frame, AUDIO_FRAME_SIZE);
        g_audio_system.rec_buffer_len += AUDIO_FRAME_SIZE;
        
        pthread_cond_signal(&g_audio_system.rec_cond);
        
        pthread_mutex_unlock(&g_audio_system.rec_mutex);
    }
    
    return NULL;
}

// Toggle playback
void audio_toggle_playback(void) {
    pthread_mutex_lock(&g_audio_system.play_mutex);
    
    g_audio_system.playback_enabled = !g_audio_system.playback_enabled;
    
    if (g_audio_system.playback_enabled) {
        log_print("turned on audio playback");
        status_log_report_audio_mon(true);
        
        // TODO: Initialize PulseAudio playback stream
        // playback_stream = pa_simple_new(...);
    } else {
        log_print("turned off audio playback");
        status_log_report_audio_mon(false);
        
        // TODO: Close PulseAudio playback stream
        // pa_simple_free(playback_stream);
    }
    
    pthread_mutex_unlock(&g_audio_system.play_mutex);
}

// Toggle recording
void audio_toggle_recording(void) {
    pthread_mutex_lock(&g_audio_system.rec_mutex);
    
    g_audio_system.recording_enabled = !g_audio_system.recording_enabled;
    
    if (g_audio_system.recording_enabled) {
        log_print("turned on audio rec");
        status_log_report_audio_rec(true);
        
        // TODO: Initialize PulseAudio record stream
        // record_stream = pa_simple_new(...);
        
        // TODO: Enable PTT
        // civ_control_set_ptt(true);
    } else {
        log_print("turned off audio rec");
        status_log_report_audio_rec(false);
        
        // TODO: Close PulseAudio record stream
        // pa_simple_free(record_stream);
        
        // TODO: Disable PTT
        // civ_control_set_ptt(false);
    }
    
    pthread_mutex_unlock(&g_audio_system.rec_mutex);
}

// Initialize audio system
int audio_init_if_needed(const char* device_name) {
    if (g_audio_system.initialized) {
        return 0;  // Already initialized
    }
    
    memset(&g_audio_system, 0, sizeof(audio_system_t));
    
    g_audio_system.device_name = strdup(device_name);
    
    // Allocate buffers (5 seconds worth)
    g_audio_system.play_buffer_size = AUDIO_SAMPLE_RATE * AUDIO_SAMPLE_BYTES * 5;
    g_audio_system.play_buffer = malloc(g_audio_system.play_buffer_size);
    
    g_audio_system.rec_buffer_size = AUDIO_SAMPLE_RATE * AUDIO_SAMPLE_BYTES * 5;
    g_audio_system.rec_buffer = malloc(g_audio_system.rec_buffer_size);
    
    if (!g_audio_system.play_buffer || !g_audio_system.rec_buffer) {
        free(g_audio_system.play_buffer);
        free(g_audio_system.rec_buffer);
        free(g_audio_system.device_name);
        return -1;
    }
    
    // Initialize mutexes
    pthread_mutex_init(&g_audio_system.play_mutex, NULL);
    pthread_cond_init(&g_audio_system.play_cond, NULL);
    pthread_mutex_init(&g_audio_system.rec_mutex, NULL);
    pthread_cond_init(&g_audio_system.rec_cond, NULL);
    
    // TODO: Initialize PulseAudio
    // This would create virtual source/sink for applications
    
    log_print("audio system initialized for device: %s", device_name);
    
    g_audio_system.initialized = true;
    
    // Start threads
    pthread_t playback_thread, record_thread;
    pthread_create(&playback_thread, NULL, audio_playback_loop, NULL);
    pthread_create(&record_thread, NULL, audio_recording_loop, NULL);
    
    return 0;
}

// Deinitialize audio system
void audio_deinit(void) {
    if (!g_audio_system.initialized) {
        return;
    }
    
    log_debug("deinitializing audio system");
    
    // Stop threads
    g_audio_system.stop_requested = true;
    pthread_cond_broadcast(&g_audio_system.play_cond);
    pthread_cond_broadcast(&g_audio_system.rec_cond);
    
    // TODO: Join threads (need to store thread handles)
    
    // TODO: Close PulseAudio streams
    
    // Free buffers
    if (g_audio_system.play_buffer) {
        free(g_audio_system.play_buffer);
    }
    if (g_audio_system.rec_buffer) {
        free(g_audio_system.rec_buffer);
    }
    if (g_audio_system.device_name) {
        free(g_audio_system.device_name);
    }
    
    // Destroy mutexes
    pthread_mutex_destroy(&g_audio_system.play_mutex);
    pthread_cond_destroy(&g_audio_system.play_cond);
    pthread_mutex_destroy(&g_audio_system.rec_mutex);
    pthread_cond_destroy(&g_audio_system.rec_cond);
    
    g_audio_system.initialized = false;
}
