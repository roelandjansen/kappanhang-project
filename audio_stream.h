#ifndef KAPPANHANG_AUDIO_STREAM_H
#define KAPPANHANG_AUDIO_STREAM_H

#include "stream_common.h"
#include "seqbuf.h"
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>
#include <pulse/simple.h>

// Audio constants
#define AUDIO_SAMPLE_RATE          48000
#define AUDIO_TIMEOUT_DURATION_MS  5000
#define AUDIO_RX_SEQ_BUF_LENGTH_MS 100

// Audio packet sizes
#define AUDIO_PART1_PCM_SIZE  1364
#define AUDIO_PART2_PCM_SIZE  556
#define AUDIO_TOTAL_PCM_SIZE  1920   // 1364 + 556

typedef struct audio_stream {
    stream_common_t common;

    pthread_t thread;
    bool thread_running;
    bool stop_requested;
    pthread_cond_t cond;
    pthread_mutex_t mutex;

    time_t timeout_at;
    bool received_audio;
    uint16_t last_received_seq;
    time_t server_audio_time;

    seq_buf_t* rx_seq_buf;

    uint16_t audio_send_seq;

    char* device_name;
    bool initialized;

    // PulseAudio playback stream — protected by pa_mutex
    pa_simple* playback_stream;
    pthread_mutex_t pa_mutex;

} audio_stream_t;

struct seq_buf_entry {
    uint16_t seq;
    uint8_t* data;
    size_t len;
};

// Init/deinit
int audio_stream_init(const char* dev_name);
void audio_stream_deinit(void);

// Hotkey handlers
void audio_stream_toggle_playback(void);
void audio_stream_toggle_recording(void);

#endif // KAPPANHANG_AUDIO_STREAM_H
