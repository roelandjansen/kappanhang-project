#include "audio_stream.h"
#include "pkt0.h"
#include "control_stream.h"
#include <unistd.h>
#include "log.h"
#include "pkt7.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pulse/simple.h>
#include <pulse/error.h>
#include <time.h>

#define AUDIO_STREAM_PORT  50003
#define AUDIO_SAMPLE_RATE  48000
#define AUDIO_CHANNELS     1

// Trigger main loop shutdown on fatal errors
extern void report_error(const char* error_msg, bool need_wait);

static pa_simple *playback_stream = NULL;

static int audio_init_if_needed(const char* device_name) {
    log_print("audio_init_if_needed called");
    if (playback_stream != NULL) {
        log_print("audio already initialized");
        return 0;
    }
    pa_sample_spec ss = {
        .format   = PA_SAMPLE_S16LE,
        .rate     = AUDIO_SAMPLE_RATE,
        .channels = AUDIO_CHANNELS
    };
    int error;
    playback_stream = pa_simple_new(
        NULL, "kappanhang", PA_STREAM_PLAYBACK,
        device_name, "Radio Audio", &ss, NULL, NULL, &error);
    if (!playback_stream) {
        log_error("PulseAudio init failed for device '%s': %s", device_name, pa_strerror(error));
        log_print("Falling back to default PulseAudio device");
        playback_stream = pa_simple_new(
            NULL, "kappanhang", PA_STREAM_PLAYBACK,
            NULL, "Radio Audio", &ss, NULL, NULL, &error);
        if (!playback_stream) {
            log_error("PulseAudio init failed on default device too: %s", pa_strerror(error));
            return -1;
        }
        log_print("PulseAudio output initialized on default device");
        return 0;
    }
    log_print("PulseAudio output initialized successfully on device: %s", device_name);
    return 0;
}

static void audio_queue_play(const uint8_t* data, size_t len) {
    if (!playback_stream) return;
    int error;
    if (pa_simple_write(playback_stream, data, len, &error) < 0)
        log_error("PulseAudio write failed: %s", pa_strerror(error));
}

// Free PulseAudio immediately without draining — drain blocks on dead connections
static void audio_cleanup(void) {
    if (playback_stream) {
        pa_simple_free(playback_stream);
        playback_stream = NULL;
    }
}

static int audio_stream_send_part1(audio_stream_t* s, const uint8_t* pcm_data, size_t len) {
    if (len != AUDIO_PART1_PCM_SIZE) return -1;
    uint8_t pkt[24 + AUDIO_PART1_PCM_SIZE];
    pkt[0] = 0x6c; pkt[1] = 0x05;
    memset(&pkt[2], 0, 6);
    pkt[6] = s->audio_send_seq & 0xff;
    pkt[7] = (s->audio_send_seq >> 8) & 0xff;
    pkt[8]  = (s->common.local_sid >> 24) & 0xff;
    pkt[9]  = (s->common.local_sid >> 16) & 0xff;
    pkt[10] = (s->common.local_sid >> 8) & 0xff;
    pkt[11] = s->common.local_sid & 0xff;
    pkt[12] = (s->common.remote_sid >> 24) & 0xff;
    pkt[13] = (s->common.remote_sid >> 16) & 0xff;
    pkt[14] = (s->common.remote_sid >> 8) & 0xff;
    pkt[15] = s->common.remote_sid & 0xff;
    pkt[16] = 0x80; pkt[17] = 0x00;
    uint16_t prev_seq = s->audio_send_seq - 1;
    pkt[18] = (prev_seq >> 8) & 0xff; pkt[19] = prev_seq & 0xff;
    pkt[20] = 0x00; pkt[21] = 0x00;
    pkt[22] = (len >> 8) & 0xff; pkt[23] = len & 0xff;
    memcpy(&pkt[24], pcm_data, len);
    int result = stream_common_send(&s->common, pkt, sizeof(pkt));
    if (result == 0) s->audio_send_seq++;
    return result;
}

static int audio_stream_send_part2(audio_stream_t* s, const uint8_t* pcm_data, size_t len) {
    if (len != AUDIO_PART2_PCM_SIZE) return -1;
    uint8_t pkt[24 + AUDIO_PART2_PCM_SIZE];
    pkt[0] = 0x44; pkt[1] = 0x02;
    memset(&pkt[2], 0, 6);
    pkt[6] = s->audio_send_seq & 0xff;
    pkt[7] = (s->audio_send_seq >> 8) & 0xff;
    pkt[8]  = (s->common.local_sid >> 24) & 0xff;
    pkt[9]  = (s->common.local_sid >> 16) & 0xff;
    pkt[10] = (s->common.local_sid >> 8) & 0xff;
    pkt[11] = s->common.local_sid & 0xff;
    pkt[12] = (s->common.remote_sid >> 24) & 0xff;
    pkt[13] = (s->common.remote_sid >> 16) & 0xff;
    pkt[14] = (s->common.remote_sid >> 8) & 0xff;
    pkt[15] = s->common.remote_sid & 0xff;
    pkt[16] = 0x80; pkt[17] = 0x00;
    uint16_t prev_seq = s->audio_send_seq - 1;
    pkt[18] = (prev_seq >> 8) & 0xff; pkt[19] = prev_seq & 0xff;
    pkt[20] = 0x00; pkt[21] = 0x00;
    pkt[22] = (len >> 8) & 0xff; pkt[23] = len & 0xff;
    memcpy(&pkt[24], pcm_data, len);
    int result = stream_common_send(&s->common, pkt, sizeof(pkt));
    if (result == 0) s->audio_send_seq++;
    return result;
}

static int audio_stream_handle_audio_packet(audio_stream_t* s, const uint8_t* data, size_t len) {
    if (len < 24) return 0;
    pthread_mutex_lock(&s->mutex);
    s->timeout_at = time(NULL) + (AUDIO_TIMEOUT_DURATION_MS / 1000);
    pthread_mutex_unlock(&s->mutex);
    audio_queue_play(&data[24], len - 24);
    return 0;
}

static void audio_read_callback(void* user_data, const uint8_t* data, size_t len) {
    audio_stream_t* s = (audio_stream_t*)user_data;
    if (len >= 580 &&
        (memcmp(data, "\x6c\x05\x00\x00\x00\x00", 6) == 0 ||
         memcmp(data, "\x44\x02\x00\x00\x00\x00", 6) == 0 ||
         memcmp(data, "\xd8\x03\x00\x00\x00\x00", 6) == 0)) {
        audio_stream_handle_audio_packet(s, data, len);
    }
}

static void* audio_stream_loop(void* arg) {
    audio_stream_t* s = (audio_stream_t*)arg;
    uint8_t silent_audio_part1[AUDIO_PART1_PCM_SIZE];
    uint8_t silent_audio_part2[AUDIO_PART2_PCM_SIZE];
    memset(silent_audio_part1, 0, sizeof(silent_audio_part1));
    memset(silent_audio_part2, 0, sizeof(silent_audio_part2));

    uint64_t last_tx_time = 0;
    const uint64_t TX_INTERVAL_US = 20000;

    while (!s->stop_requested) {
        pthread_mutex_lock(&s->mutex);
        if (s->timeout_at != 0 && time(NULL) >= s->timeout_at) {
            s->timeout_at = 0;
            pthread_mutex_unlock(&s->mutex);
            log_error("audio stream timeout");
            report_error("audio stream timeout", false);
            break;
        }
        pthread_mutex_unlock(&s->mutex);

        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_us = (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;

        if (now_us - last_tx_time >= TX_INTERVAL_US) {
            audio_stream_send_part1(s, silent_audio_part1, sizeof(silent_audio_part1));
            audio_stream_send_part2(s, silent_audio_part2, sizeof(silent_audio_part2));
            last_tx_time = now_us;
        }

        usleep(5000);
    }

    return NULL;
}

static int audio_stream_init_internal(audio_stream_t* s, const char* device_name) {
    if (!s || !device_name) return -1;
    memset(s, 0, sizeof(audio_stream_t));
    s->device_name = strdup(device_name);

    if (stream_common_init(&s->common, "audio", AUDIO_STREAM_PORT) != 0) {
        free(s->device_name); return -1;
    }
    if (audio_init_if_needed(device_name) != 0) {
        stream_common_deinit(&s->common); free(s->device_name); return -1;
    }
    if (stream_common_start(&s->common) != 0) {
        stream_common_deinit(&s->common); free(s->device_name); return -1;
    }

    // Set callback only after handshake is complete
    s->common.read_callback = audio_read_callback;
    s->common.read_callback_user_data = s;

    if (s->common.pkt7)
        pkt7_start_periodic_send(s->common.pkt7, &s->common, 1, false);

    s->audio_send_seq = 1;
    pthread_mutex_init(&s->mutex, NULL);
    pthread_cond_init(&s->cond, NULL);
    s->timeout_at = time(NULL) + (AUDIO_TIMEOUT_DURATION_MS / 1000);
    s->stop_requested = false;
    s->thread_running = true;

    if (pthread_create(&s->thread, NULL, audio_stream_loop, s) != 0) {
        log_error("failed to create audio stream thread");
        s->thread_running = false;
    }

    s->initialized = true;
    log_print("audio stream initialized on device: %s", device_name);
    return 0;
}

static void audio_stream_deinit_internal(audio_stream_t* s) {
    if (!s || !s->initialized) return;

    if (s->thread_running) {
        s->stop_requested = true;
        pthread_cond_signal(&s->cond);
        pthread_join(s->thread, NULL);
        s->thread_running = false;
    }

    // Free PulseAudio without draining — drain blocks on dead connections
    audio_cleanup();

    stream_common_deinit(&s->common);

    if (s->device_name) { free(s->device_name); s->device_name = NULL; }
    pthread_mutex_destroy(&s->mutex);
    pthread_cond_destroy(&s->cond);
    s->initialized = false;
}

audio_stream_t g_audio_stream = {0};

int audio_stream_init(const char* device_name) {
    return audio_stream_init_internal(&g_audio_stream, device_name);
}

void audio_stream_deinit(void) {
    audio_stream_deinit_internal(&g_audio_stream);
}
