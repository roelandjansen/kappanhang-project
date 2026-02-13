#include "audio_stream.h"
#include "seqbuf.h"
#include "pkt0.h"
#include "control_stream.h"
#include <unistd.h>
#include "log.h"
#include "netstat.h"
#include "pkt7.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define AUDIO_STREAM_PORT 50003
#define AUDIO_RX_SEQ_BUF_LENGTH_MS 100

// Send audio part 1 (1364 bytes PCM)
static int __attribute__((unused)) audio_stream_send_part1(audio_stream_t* s, const uint8_t* pcm_data, size_t len) {
    if (len != AUDIO_PART1_PCM_SIZE) {
        return -1;
    }
    
    uint8_t pkt[24 + AUDIO_PART1_PCM_SIZE];
    
    // Header
    pkt[0] = 0x6c;
    pkt[1] = 0x05;
    memset(&pkt[2], 0, 6);
    
    // SIDs
    pkt[8] = (s->common.local_sid >> 24) & 0xff;
    pkt[9] = (s->common.local_sid >> 16) & 0xff;
    pkt[10] = (s->common.local_sid >> 8) & 0xff;
    pkt[11] = s->common.local_sid & 0xff;
    pkt[12] = (s->common.remote_sid >> 24) & 0xff;
    pkt[13] = (s->common.remote_sid >> 16) & 0xff;
    pkt[14] = (s->common.remote_sid >> 8) & 0xff;
    pkt[15] = s->common.remote_sid & 0xff;
    
    // Audio header
    pkt[16] = 0x80;
    pkt[17] = 0x00;
    uint16_t prev_seq = s->audio_send_seq - 1;
    pkt[18] = (prev_seq >> 8) & 0xff;
    pkt[19] = prev_seq & 0xff;
    pkt[20] = 0x00;
    pkt[21] = 0x00;
    pkt[22] = (len >> 8) & 0xff;
    pkt[23] = len & 0xff;
    
    // PCM data
    memcpy(&pkt[24], pcm_data, len);
    
    // Send via pkt0 (tracked)
    if (!s->common.pkt0) return -1;
    int result = pkt0_send_tracked_packet(s->common.pkt0, &s->common, pkt, sizeof(pkt));
    
    if (result == 0) {
        s->audio_send_seq++;
    }
    
    return result;
}

// Send audio part 2 (556 bytes PCM)
static int __attribute__((unused)) audio_stream_send_part2(audio_stream_t* s, const uint8_t* pcm_data, size_t len) {
    if (len != AUDIO_PART2_PCM_SIZE) {
        return -1;
    }
    
    uint8_t pkt[24 + AUDIO_PART2_PCM_SIZE];
    
    // Header
    pkt[0] = 0x44;
    pkt[1] = 0x02;
    memset(&pkt[2], 0, 6);
    
    // SIDs
    pkt[8] = (s->common.local_sid >> 24) & 0xff;
    pkt[9] = (s->common.local_sid >> 16) & 0xff;
    pkt[10] = (s->common.local_sid >> 8) & 0xff;
    pkt[11] = s->common.local_sid & 0xff;
    pkt[12] = (s->common.remote_sid >> 24) & 0xff;
    pkt[13] = (s->common.remote_sid >> 16) & 0xff;
    pkt[14] = (s->common.remote_sid >> 8) & 0xff;
    pkt[15] = s->common.remote_sid & 0xff;
    
    // Audio header
    pkt[16] = 0x80;
    pkt[17] = 0x00;
    uint16_t prev_seq = s->audio_send_seq - 1;
    pkt[18] = (prev_seq >> 8) & 0xff;
    pkt[19] = prev_seq & 0xff;
    pkt[20] = 0x00;
    pkt[21] = 0x00;
    pkt[22] = (len >> 8) & 0xff;
    pkt[23] = len & 0xff;
    
    // PCM data
    memcpy(&pkt[24], pcm_data, len);
    
    // Send via pkt0 (tracked)
    if (!s->common.pkt0) return -1;
    int result = pkt0_send_tracked_packet(s->common.pkt0, &s->common, pkt, sizeof(pkt));
    
    if (result == 0) {
        s->audio_send_seq++;
    }
    
    return result;
}

// Handle received audio packet
static int audio_stream_handle_audio_packet(audio_stream_t* s, const uint8_t* data, size_t len) {
    if (len < 24) {
        return 0;
    }
    
    // Extract sequence number
    uint16_t got_seq = data[6] | (data[7] << 8);
    
    pthread_mutex_lock(&s->mutex);
    
    // Reset timeout
    s->timeout_at = time(NULL) + (AUDIO_TIMEOUT_DURATION_MS / 1000);
    
    // Add to sequence buffer (which will handle reordering)
    if (s->rx_seq_buf) {
        seq_buf_add(s->rx_seq_buf, got_seq, &data[24], len - 24);
    }
    
    pthread_mutex_unlock(&s->mutex);
    
    return 0;
}

// Callback for delivering in-order audio
static void audio_deliver_callback(void* user_data, seq_buf_entry_t* entry) {
    audio_stream_t* s = (audio_stream_t*)user_data;
    
    uint16_t got_seq = entry->seq;
    
    if (s->received_audio) {
        uint16_t expected_seq = s->last_received_seq + 1;
        
        if (expected_seq != got_seq) {
            int missing_pkts;
            if (got_seq > expected_seq) {
                missing_pkts = got_seq - expected_seq;
            } else {
                missing_pkts = got_seq + 65536 - expected_seq;
            }
            
            netstat_add_lost_packet();
            log_error("lost %d audio packets", missing_pkts);
            
            // Advance server time
            s->server_audio_time += 10 * missing_pkts;  // 10ms per packet
        }
        
        s->server_audio_time += 10;  // 10ms per packet
    } else {
        s->server_audio_time = time(NULL);
    }
    
    s->last_received_seq = got_seq;
    s->received_audio = true;
    
    // TODO: Actually play the audio via PortAudio
    // audio_play(entry->data, entry->len);
    log_debug("received audio packet #%u (%zu bytes)", got_seq, entry->len);
}

// Read callback for stream_common
static void audio_read_callback(void* user_data, const uint8_t* data, size_t len) {
    audio_stream_t* s = (audio_stream_t*)user_data;
    
    // Check if this is an audio packet
    if (len >= 580 && 
        (memcmp(data, "\x6c\x05\x00\x00\x00\x00", 6) == 0 ||
         memcmp(data, "\x44\x02\x00\x00\x00\x00", 6) == 0)) {
        audio_stream_handle_audio_packet(s, data, len);
    }
}

// Main loop thread
static void* audio_stream_loop(void* arg) {
    audio_stream_t* s = (audio_stream_t*)arg;
    
    while (!s->stop_requested) {
        pthread_mutex_lock(&s->mutex);
        
        // Check for timeout
        if (s->timeout_at != 0 && time(NULL) >= s->timeout_at) {
            log_error("audio stream timeout");
            s->timeout_at = 0;
        }
        
        pthread_mutex_unlock(&s->mutex);
        
        // TODO: Handle audio recording here
        // For now, just sleep
        usleep(10000);  // 10ms
    }
    
    return NULL;
}

// Initialize audio stream
static int audio_stream_init_internal(audio_stream_t* s, const char* device_name) {
    if (!s || !device_name) {
        return -1;
    }
    
    memset(s, 0, sizeof(audio_stream_t));
    
    s->device_name = strdup(device_name);
    
    // Initialize common stream
    if (stream_common_init(&s->common, "audio", AUDIO_STREAM_PORT) != 0) {
        free(s->device_name);
        return -1;
    }
    
    // Set read callback
    s->common.read_callback = audio_read_callback;
    s->common.read_callback_user_data = s;
    
    // TODO: Initialize PortAudio
    // audio_init_if_needed(device_name);
    
    // Start stream
    if (stream_common_start(&s->common) != 0) {
        stream_common_deinit(&s->common);
        free(s->device_name);
        return -1;
    }
    
    // Start pkt7 (no timeout check for audio stream)
    if (s->common.pkt7) {
        pkt7_start_periodic_send(s->common.pkt7, &s->common, 1, false);
    }
    
    // Initialize audio send seq
    s->audio_send_seq = 1;
    
    log_print("audio stream started");
    
    // Initialize sequence buffer
    s->rx_seq_buf = seq_buf_create(AUDIO_RX_SEQ_BUF_LENGTH_MS, 0xffff, 0);
    if (s->rx_seq_buf) {
        seq_buf_set_deliver_callback(s->rx_seq_buf, audio_deliver_callback, s);
    }
    
    // Initialize mutex/cond
    pthread_mutex_init(&s->mutex, NULL);
    pthread_cond_init(&s->cond, NULL);
    
    // Set timeout
    s->timeout_at = time(NULL) + (AUDIO_TIMEOUT_DURATION_MS / 1000);
    
    // Start loop thread
    s->stop_requested = false;
    s->thread_running = true;
    
    if (pthread_create(&s->thread, NULL, audio_stream_loop, s) != 0) {
        log_error("failed to create audio stream thread");
        s->thread_running = false;
    }
    
    s->initialized = true;
    
    return 0;
}

// Deinitialize audio stream
static void audio_stream_deinit_internal(audio_stream_t* s) {
    if (!s || !s->initialized) {
        return;
    }
    
    // Stop thread
    if (s->thread_running) {
        s->stop_requested = true;
        pthread_cond_signal(&s->cond);
        pthread_join(s->thread, NULL);
        s->thread_running = false;
    }
    
    // Deinitialize common
    stream_common_deinit(&s->common);
    
    // Destroy sequence buffer
    if (s->rx_seq_buf) {
        seq_buf_destroy(s->rx_seq_buf);
        s->rx_seq_buf = NULL;
    }
    
    // Free device name
    if (s->device_name) {
        free(s->device_name);
        s->device_name = NULL;
    }
    
    pthread_mutex_destroy(&s->mutex);
    pthread_cond_destroy(&s->cond);
    
    s->initialized = false;
}


// TODO: Replace stubs above with real audio integration:
// 1. In audio_deliver_callback: call audio_queue_play(entry->data, entry->len)
// 2. In audio_stream_loop: call audio_get_recorded() and send via sendPart1/sendPart2
// 3. Uncomment audio_init_if_needed() call in audio_stream_init()

// Global instance wrappers
// static audio_stream_t g_audio_stream_instance = {0};


// Global instance
audio_stream_t g_audio_stream = {0};

// External API wrappers
int audio_stream_init(const char* device_name) {
    return audio_stream_init_internal(&g_audio_stream, device_name);
}

void audio_stream_deinit(void) {
    audio_stream_deinit_internal(&g_audio_stream);
}
