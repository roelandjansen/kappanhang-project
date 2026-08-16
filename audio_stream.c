#include "audio_stream.h"
#include "civ_control.h"
#include "pkt0.h"
#include "control_stream.h"
#include "stream_common.h"
#include "log.h"
#include "pkt7.h"
#include "status_log.h"
#include "args.h"
#include "audio_kiwi.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Rig model name (e.g. "IC-7851"), populated once connected -- used to
// label the RX source switch instead of a generic "rig".
extern control_stream_t g_control_stream;

//
// Active RX audio source -- gates which producer is allowed to write
// into the shared PulseAudio/RtAudio playback path.
//

static audio_source_t g_audio_source = AUDIO_SRC_RIG;

// Both backends available - runtime selection via args_rtaudio
#ifdef USE_RTAUDIO
#include "audio_rtaudio.h"
static audio_rtaudio_t g_rtaudio = {0};
#endif

#include <pulse/simple.h>
#include <pulse/error.h>

#include <time.h>
#include <stdio.h>
#include <sys/wait.h>
#include <fcntl.h>
#define AUDIO_CHANNELS     1
#define AUDIO_CHANNELS_STEREO 2
extern void report_error(const char* error_msg, bool need_wait);
audio_stream_t g_audio_stream = {0};

//
// PulseAudio TX capture ring buffer
// Shared between the PA capture thread (writer) and audio_stream_loop (reader).
//

#define PA_TX_RING_SIZE (1920 * 8)   // ~160ms at 48kHz mono (8 × 20ms frames)

static struct {
	int16_t         buffer[PA_TX_RING_SIZE];
	size_t          write_pos;
	size_t          read_pos;
	size_t          available;
	pthread_mutex_t mutex;
} g_pa_tx_ring = { .mutex = PTHREAD_MUTEX_INITIALIZER };

static void pa_tx_ring_reset(void) {
	pthread_mutex_lock(&g_pa_tx_ring.mutex);
	g_pa_tx_ring.write_pos = 0;
	g_pa_tx_ring.read_pos  = 0;
	g_pa_tx_ring.available = 0;
	pthread_mutex_unlock(&g_pa_tx_ring.mutex);
}

static size_t pa_tx_ring_write(const int16_t *data, size_t samples) {
	pthread_mutex_lock(&g_pa_tx_ring.mutex);
	size_t space = PA_TX_RING_SIZE - g_pa_tx_ring.available;
	if (samples > space) samples = space;
	size_t todo = samples;
	while (todo > 0) {
		size_t chunk = PA_TX_RING_SIZE - g_pa_tx_ring.write_pos;
		if (chunk > todo) chunk = todo;
		memcpy(&g_pa_tx_ring.buffer[g_pa_tx_ring.write_pos], data, chunk * sizeof(int16_t));
		g_pa_tx_ring.write_pos = (g_pa_tx_ring.write_pos + chunk) % PA_TX_RING_SIZE;
		data += chunk;
		todo -= chunk;
	}
	g_pa_tx_ring.available += samples;
	pthread_mutex_unlock(&g_pa_tx_ring.mutex);
	return samples;
}

static size_t pa_tx_ring_read(int16_t *out, size_t samples) {
	pthread_mutex_lock(&g_pa_tx_ring.mutex);
	if (samples > g_pa_tx_ring.available) samples = g_pa_tx_ring.available;
	size_t todo = samples;
	while (todo > 0) {
		size_t chunk = PA_TX_RING_SIZE - g_pa_tx_ring.read_pos;
		if (chunk > todo) chunk = todo;
		memcpy(out, &g_pa_tx_ring.buffer[g_pa_tx_ring.read_pos], chunk * sizeof(int16_t));
		g_pa_tx_ring.read_pos = (g_pa_tx_ring.read_pos + chunk) % PA_TX_RING_SIZE;
		out += chunk;
		todo -= chunk;
	}
	g_pa_tx_ring.available -= samples;
	pthread_mutex_unlock(&g_pa_tx_ring.mutex);
	return samples;
}

static size_t pa_tx_ring_available(void) {
	pthread_mutex_lock(&g_pa_tx_ring.mutex);
	size_t avail = g_pa_tx_ring.available;
	pthread_mutex_unlock(&g_pa_tx_ring.mutex);
	return avail;
}

//
// PulseAudio capture thread — reads mic samples into the TX ring buffer
//

static void *pa_capture_thread_func(void *arg) {
	audio_stream_t *s = (audio_stream_t *)arg;
	int16_t buf[960];   // 20ms at 48kHz mono
	int error;

	while (s->capture_enabled && s->capture_stream) {
		if (pa_simple_read(s->capture_stream, buf, sizeof(buf), &error) < 0) {
			log_error("PulseAudio capture read failed: %s", pa_strerror(error));
			break;
		}
		pa_tx_ring_write(buf, 960);
	}
	return NULL;
}

// Check if a PulseAudio sink with the given name exists.
// Uses fork/execvp so the device_name is never interpolated into a shell command.
static bool pulse_sink_exists(const char* device_name) {
	if (!device_name || !device_name[0]) return false;

	int pipefd[2];
	if (pipe(pipefd) != 0) return false;

	pid_t pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		return false;
	}

	if (pid == 0) {
		// Child: redirect stdout/stderr to /dev/null, pipe exit status via exit code
		close(pipefd[0]);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) {
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		close(pipefd[1]);
		// pactl list sinks short | grep -qF <name>
		// Run via sh so we can pipe, but device_name is a separate argv — not shell-expanded
		execlp("sh", "sh", "-c", "pactl list sinks short | grep -qF \"$1\"",
		       "--", device_name, (char*)NULL);
		_exit(127);
	}

	// Parent
	close(pipefd[0]);
	close(pipefd[1]);
	int status = 0;
	waitpid(pid, &status, 0);
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Open a PulseAudio playback stream — caller must hold pa_mutex
static pa_simple* audio_pa_open(const char* device_name) {
    pa_sample_spec ss = {
        .format   = PA_SAMPLE_S16LE,
        .rate     = AUDIO_SAMPLE_RATE,
        .channels = args_stereo ? AUDIO_CHANNELS_STEREO : AUDIO_CHANNELS
    };
    int error;
    // Check if the named sink exists before trying to open it.
    // On native PulseAudio (non-PipeWire), passing a non-existent sink name
    // to pa_simple_new can trigger an internal assertion in libpulse.
    const char* use_device = NULL;  // NULL = default
    if (device_name) {
        if (pulse_sink_exists(device_name)) {
            use_device = device_name;
        } else {
            log_print("PulseAudio sink '%s' not found, using default device", device_name);
        }
    }
    pa_simple* s = pa_simple_new(
        NULL, "kappanhang", PA_STREAM_PLAYBACK,
        use_device, "Radio Audio", &ss, NULL, NULL, &error);
    if (!s) {
        log_error("PulseAudio init failed for device '%s': %s",
            use_device ? use_device : "default", pa_strerror(error));
        if (use_device) {
            log_print("Falling back to default PulseAudio device");
            s = pa_simple_new(
                NULL, "kappanhang", PA_STREAM_PLAYBACK,
                NULL, "Radio Audio", &ss, NULL, NULL, &error);
            if (!s)
                log_error("PulseAudio init failed on default device too: %s", pa_strerror(error));
            else
                log_print("PulseAudio output initialized on default device");
        }
    } else {
        log_print("PulseAudio output initialized on device: %s",
            use_device ? use_device : "default");
    }
    return s;
}
static int audio_pa_init(audio_stream_t* s, const char* device_name) {
    pthread_mutex_lock(&s->pa_mutex);
    s->playback_stream = audio_pa_open(device_name);
    s->playback_enabled = (s->playback_stream != NULL);
    pthread_mutex_unlock(&s->pa_mutex);
    return s->playback_enabled ? 0 : -1;
}
static void audio_pa_cleanup(audio_stream_t* s) {
    pthread_mutex_lock(&s->pa_mutex);
    if (s->playback_stream) {
        pa_simple_free(s->playback_stream);
        s->playback_stream = NULL;
    }
    pthread_mutex_unlock(&s->pa_mutex);
}

// Play audio — runtime backend selection via args_rtaudio
static void audio_queue_play(audio_stream_t* s, const uint8_t* data, size_t len) {
	static int call_count = 0;
	if (++call_count <= 5) {
#ifdef USE_RTAUDIO
		log_print("audio_queue_play called: len=%4zu, backend=%s", 
		          len, args_rtaudio ? "RtAudio" : "PulseAudio");
#else
		log_print("audio_queue_play called: len=%4zu, backend=PulseAudio", len);
#endif
	}

#ifdef USE_RTAUDIO
	if (args_rtaudio) {
		audio_rtaudio_queue(&g_rtaudio, data, len);
		return;
	}
#endif

	// PulseAudio path
	pthread_mutex_lock(&s->pa_mutex);
	int write_error = 0;
	if (s->playback_stream) {
		int error;
		const uint8_t* write_data = data;
		size_t write_len = len;

		// In stereo mode with DW off, duplicate L→R (sub receiver is silent)
		// Radio sends L+R separately, but R is dead when DW off
		static uint8_t stereo_buf[2048];  // Large enough for typical audio packet
		if (args_stereo && !g_civ_control.dualwatch && len <= sizeof(stereo_buf)) {
			// Data is interleaved: L0 R0 L1 R1 L2 R2...
			// We need to copy L→R: L0 L0 L1 L1 L2 L2...
			const int16_t* samples = (const int16_t*)data;
			int16_t* out = (int16_t*)stereo_buf;
			size_t num_frames = len / 4;  // 4 bytes per stereo frame (2 channels × 2 bytes)
			
			for (size_t i = 0; i < num_frames; i++) {
				int16_t left = samples[i * 2];      // L channel
				out[i * 2] = left;                  // L output
				out[i * 2 + 1] = left;              // R output = L
			}
			write_data = stereo_buf;
			write_len = len;  // Same length, just different content
		}

		// Radio sends proper stereo data when DW is on - no duplication needed
		if (pa_simple_write(s->playback_stream, write_data, write_len, &error) < 0)
			write_error = error;
	}
	pthread_mutex_unlock(&s->pa_mutex);

	if (write_error)
		log_error("PulseAudio write failed: %s", pa_strerror(write_error));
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
    
    // Extract sequence number
    uint16_t seq = (data[18] << 8) | data[19];
    
    pthread_mutex_lock(&s->mutex);
    time_t now = time(NULL);
    s->timeout_at = now + (AUDIO_TIMEOUT_DURATION_MS / 1000);
    s->last_audio_at = now;
    
    // Gap detection and retransmit request (rate limited)
    static time_t last_retransmit_sec = 0;
    static int retransmit_count_this_sec = 0;
    static int rate_limit_hit_count = 0;
    static bool gap_detection_active = false;
    
    if (s->received_audio) {
        uint16_t expected = s->last_received_seq + 1;
        if (seq != expected) {
            // Gap detected - but check for backward sequence (out of order delivery)
            // If seq < expected and the difference is small, it's likely out-of-order, not wraparound
            int16_t diff = (int16_t)(seq - expected);
            
            if (diff < 0 && diff > -100) {
                // Out of order packet - ignore gap (packet arrived late)
                log_debug("audio RX out-of-order: expected #%u got #%u (arrived late, ignoring)", expected, seq);
                // Don't update last_received_seq - keep the highest sequence we've seen
            } else {
                // Real gap - calculate size
                uint16_t gap_start = expected;
                uint16_t gap_end = seq - 1;
                
                uint16_t gap_size;
                if (seq > expected) {
                    // Normal case - no wraparound
                    gap_size = seq - expected;
                } else {
                    // Wraparound case - expected is near 65535, seq wrapped to low numbers
                    gap_size = (0xFFFF - expected + 1) + seq;
                }
                
                // Large gap detection: if gap exceeds threshold, assume radio restart
                // or major packet loss event - reset buffers and resync
                #define MAX_GAP_BEFORE_RESET 50
                
                if (gap_size > MAX_GAP_BEFORE_RESET) {
                    log_print("audio RX large gap detected: expected #%u got #%u (%u pkts) - resetting buffers",
                             expected, seq, gap_size);
                    
                    // Reset sequence buffer to resynchronize
                    if (s->rx_seq_buf) {
                        pthread_mutex_lock(&s->rx_seq_buf->mutex);
                        
                        // Clear all buffered entries
                        for (size_t i = 0; i < s->rx_seq_buf->entries_count; i++) {
                            if (s->rx_seq_buf->entries[i].data) {
                                free(s->rx_seq_buf->entries[i].data);
                                s->rx_seq_buf->entries[i].data = NULL;
                            }
                        }
                        s->rx_seq_buf->entries_count = 0;
                        
                        // Reset tracking state
                        s->rx_seq_buf->already_returned_first_seq = false;
                        s->rx_seq_buf->requested_retransmit = false;
                        s->rx_seq_buf->locked_by_invalid_seq = false;
                        
                        pthread_mutex_unlock(&s->rx_seq_buf->mutex);
                    }
                    
                    // Reset sequence tracking - start fresh from current packet
                    s->last_received_seq = seq;
                    gap_detection_active = true;
                } else {
                    // Normal gap - attempt retransmit if within limits
                    
                    // Rate limiting: max 10 retransmit requests per second
                    time_t now = time(NULL);
                    if (now != last_retransmit_sec) {
                        if (rate_limit_hit_count > 0) {
                            log_print("retransmit rate limit was hit %d times in previous second",
                                     rate_limit_hit_count);
                        }
                        last_retransmit_sec = now;
                        retransmit_count_this_sec = 0;
                        rate_limit_hit_count = 0;
                    }
                    
                    if (retransmit_count_this_sec < 10) {
                        log_print("audio RX gap: expected #%u got #%u (gap %u-%u, %u pkts) - requesting retransmit",
                                 expected, seq, gap_start, gap_end, gap_size);
                        
                        // Check stream is still connected before requesting retransmit
                        if (s->common.connected) {
                            seq_num_range_t range = {gap_start, gap_end};
                            stream_common_request_retransmit(&s->common, range);
                        }
                        retransmit_count_this_sec++;
                    } else {
                        rate_limit_hit_count++;
                    }
                    
                    // Update to highest sequence seen (forward progress)
                    s->last_received_seq = seq;
                }
            }
        } else {
            // No gap - perfect sequence
            s->last_received_seq = seq;
        }
    } else {
        // First audio packet received
        if (!gap_detection_active) {
            log_print("audio RX gap detection active - starting at seq #%u", seq);
            gap_detection_active = true;
        }
        s->last_received_seq = seq;
    }
    
    s->received_audio = true;
    pthread_mutex_unlock(&s->mutex);
    
    // DEBUG: Log audio packet details to understand DW behavior
    // Log first 10 packets always, then every 50th packet
    static int pkt_count = 0;
    pkt_count++;
    if (pkt_count <= 10 || (pkt_count % 50) == 0) {
        size_t pcm_len = len - 24;
        log_debug("audio pkt #%d: len=%zu pcm=%zu hdr=[%02x %02x %02x %02x %02x %02x %02x %02x] "
                  "[%02x %02x %02x %02x %02x %02x %02x %02x] "
                  "[%02x %02x %02x %02x %02x %02x %02x %02x]",
                  pkt_count, len, pcm_len,
                  data[0], data[1], data[2], data[3], data[4], data[5], data[6], data[7],
                  data[8], data[9], data[10], data[11], data[12], data[13], data[14], data[15],
                  data[16], data[17], data[18], data[19], data[20], data[21], data[22], data[23]);
    }
    
    // Play packets as they arrive -- only if the rig is the active RX source
    if (g_audio_source == AUDIO_SRC_RIG) {
        audio_queue_play(s, &data[24], len - 24);
    }
    return 0;
}
static void audio_read_callback(void* user_data, const uint8_t* data, size_t len) {
    audio_stream_t* s = (audio_stream_t*)user_data;
    // Any packet with a 24-byte header and at least some PCM payload is audio.
    // Don't match on magic bytes — the IC-7851 and IC-9700 use different values.
    if (len >= 24 + 256) {
        log_debug("audio: got packet len=%zu hdr=%02x%02x%02x%02x%02x%02x",
                  len, data[0], data[1], data[2], data[3], data[4], data[5]);
        audio_stream_handle_audio_packet(s, data, len);
    }
}
static void* audio_stream_loop(void* arg) {
    audio_stream_t* s = (audio_stream_t*)arg;
    uint8_t silent_audio_part1[AUDIO_PART1_PCM_SIZE];
    uint8_t silent_audio_part2[AUDIO_PART2_PCM_SIZE];
    memset(silent_audio_part1, 0, sizeof(silent_audio_part1));
    memset(silent_audio_part2, 0, sizeof(silent_audio_part2));

    // TX audio buffer: 960 samples = 1920 bytes (part1 682 samples + part2 278 samples)
    int16_t tx_samples[960];

    uint64_t last_tx_time = 0;
    const uint64_t TX_INTERVAL_US = 20000;
    while (!s->stop_requested) {
        pthread_mutex_lock(&s->mutex);
        if (s->timeout_at != 0 && time(NULL) >= s->timeout_at) {
            s->timeout_at = 0;
            pthread_mutex_unlock(&s->mutex);
            if (!s->received_audio) {
                // No audio ever received — rig may just not be streaming yet.
                // Re-arm the timer and keep waiting without locking out hotkeys.
                pthread_mutex_lock(&s->mutex);
                s->timeout_at = time(NULL) + (AUDIO_TIMEOUT_DURATION_MS / 1000);
                pthread_mutex_unlock(&s->mutex);
            } else if (g_civ_control.power_off_sent) {
                // Expected — rig went to standby, audio stopped normally.
                log_print("audio stream stopped after power-off (expected)");
                g_civ_control.power_off_sent = false;
                g_civ_control.standby_wait = true;
                // Save last known address for recovery, then reset for re-probe
                if (g_civ_control.radio_address != 0)
                    g_civ_control.last_known_address = g_civ_control.radio_address;
                g_civ_control.radio_address = 0;
                log_print("press P to power on, q to quit");
                // Don't break — keep session alive so P can wake the rig
            } else {
                // Audio was flowing but has now stopped.
                // This could be:
                // 1. Radio actually powered off
                // 2. Auth timeout caused control stream issues
                // 3. Network problem causing sustained packet loss
                // 4. Radio idle timeout (audio stopped but radio still on)
                
                // Check if we recently had auth timeout (within last 60 seconds)
                extern time_t g_last_auth_timeout;  // Set by control_stream.c
                time_t now = time(NULL);
                bool recent_auth_timeout = (g_last_auth_timeout > 0 && 
                                           (now - g_last_auth_timeout) < 60);
                
                // Calculate how long since last audio
                time_t silence_duration = (s->last_audio_at > 0) ? (now - s->last_audio_at) : 0;
                
                if (recent_auth_timeout) {
                    log_print("audio stream stopped (likely due to auth timeout / network issue)");
                    log_print("kappanhang will automatically retry connection");
                } else {
                    g_civ_control.standby_wait = true;
                    // Save last known address for recovery — don't assume radio is off
                    if (g_civ_control.radio_address != 0)
                        g_civ_control.last_known_address = g_civ_control.radio_address;
                    g_civ_control.radio_address = 0;
                    log_print("audio timeout: no RX packets for %ld seconds (timeout=%dms)",
                              silence_duration, AUDIO_TIMEOUT_DURATION_MS);
                    log_print("press R to reconnect, P to power on, q to quit");
                }
                // timeout_at already cleared above — loop continues normally
            }
        } else {
            pthread_mutex_unlock(&s->mutex);
        }
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_us = (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
        if (now_us - last_tx_time >= TX_INTERVAL_US) {
            if (s->tx_active) {
                // TX active: read mic samples and send
                // Need 960 samples per 20ms (48kHz)
                // Part1: 682 samples (1364 bytes), Part2: 278 samples (556 bytes)
                size_t available = 0;
#ifdef USE_RTAUDIO
                if (args_rtaudio) {
                    available = audio_rtaudio_tx_available();
                    if (available >= 960) {
                        audio_rtaudio_read_tx(tx_samples, 960);
                    }
                } else
#endif
                {
                    available = pa_tx_ring_available();
                    if (available >= 960) {
                        pa_tx_ring_read(tx_samples, 960);
                    }
                }

                if (available >= 960) {
                    audio_stream_send_part1(s, (uint8_t*)tx_samples, AUDIO_PART1_PCM_SIZE);
                    audio_stream_send_part2(s, (uint8_t*)(tx_samples + 682), AUDIO_PART2_PCM_SIZE);
                } else {
                    // Underrun: send silence
                    audio_stream_send_part1(s, silent_audio_part1, sizeof(silent_audio_part1));
                    audio_stream_send_part2(s, silent_audio_part2, sizeof(silent_audio_part2));
                }
            } else {
                // Not TX: send silence
                audio_stream_send_part1(s, silent_audio_part1, sizeof(silent_audio_part1));
                audio_stream_send_part2(s, silent_audio_part2, sizeof(silent_audio_part2));
            }
            last_tx_time = now_us;
        }
        usleep(5000);
    }
    return NULL;
}
static int audio_stream_init_internal(audio_stream_t* s, const char* device_name) {
    if (!s || !device_name) return -1;
    // Guard against double-init (e.g. on retry after timeout)
    if (s->initialized) {
        log_debug("audio_stream already initialized, skipping");
        return 0;
    }
    memset(s, 0, sizeof(audio_stream_t));
    s->device_name = strdup(device_name);
    // Init mutexes early — audio_pa_init needs pa_mutex
    pthread_mutex_init(&s->pa_mutex, NULL);
    pthread_mutex_init(&s->mutex, NULL);
    pthread_cond_init(&s->cond, NULL);
    if (stream_common_init(&s->common, "audio", args_base_port + 2) != 0) {
        free(s->device_name);
        pthread_mutex_destroy(&s->pa_mutex);
        pthread_mutex_destroy(&s->mutex);
        pthread_cond_destroy(&s->cond);
        return -1;
    }

	// Initialize selected backend
#ifdef USE_RTAUDIO
	if (args_rtaudio) {
		int channels = args_stereo ? AUDIO_CHANNELS_STEREO : AUDIO_CHANNELS;
		if (audio_rtaudio_init(&g_rtaudio, device_name, channels) != 0) {
			stream_common_deinit(&s->common);
			free(s->device_name);
			pthread_mutex_destroy(&s->pa_mutex);
			pthread_mutex_destroy(&s->mutex);
			pthread_cond_destroy(&s->cond);
			return -1;
		}
	} else
#endif
	{
		if (audio_pa_init(s, device_name) != 0) {
			stream_common_deinit(&s->common);
			free(s->device_name);
			pthread_mutex_destroy(&s->pa_mutex);
			pthread_mutex_destroy(&s->mutex);
			pthread_cond_destroy(&s->cond);
			return -1;
		}
	}

    if (stream_common_start(&s->common) != 0) {
#ifdef USE_RTAUDIO
		if (args_rtaudio) {
			audio_rtaudio_deinit(&g_rtaudio);
		} else
#endif
		{
			audio_pa_cleanup(s);
		}
        stream_common_deinit(&s->common);
        free(s->device_name);
        pthread_mutex_destroy(&s->pa_mutex);
        pthread_mutex_destroy(&s->mutex);
        pthread_cond_destroy(&s->cond);
        return -1;
    }
    s->common.read_callback = audio_read_callback;
    s->common.read_callback_user_data = s;
    if (s->common.pkt7)
        pkt7_start_periodic_send(s->common.pkt7, &s->common, 1, false);
    s->audio_send_seq = 1;
    // In power command mode we don't expect any audio from the rig (it may be
    // in standby), so disable the timeout to avoid a spurious disconnect before
    // the CI-V command has been sent.
    s->timeout_at = (args_power_on || args_power_off)
                    ? 0
                    : time(NULL) + (AUDIO_TIMEOUT_DURATION_MS / 1000);
    s->stop_requested = false;
    s->thread_running = true;
    if (pthread_create(&s->thread, NULL, audio_stream_loop, s) != 0) {
        log_error("failed to create audio stream thread");
        s->thread_running = false;
    }
    s->initialized = true;
    log_print("audio stream initialized on device: %s", device_name);
    // --silent / --power-on / --power-off: start with audio monitor off.
    // Power commands connect briefly to send CI-V then exit — no need
    // for playback, and the few RX packets that arrive before the
    // command takes effect should not produce audible output.
    if (args_silent || args_power_on || args_power_off) {
#ifdef USE_RTAUDIO
        if (args_rtaudio) {
            audio_rtaudio_toggle_playback(&g_rtaudio);
        } else
#endif
        {
            audio_pa_cleanup(s);
            s->playback_enabled = false;
        }
    }
    return 0;
}
static void audio_stream_deinit_internal(audio_stream_t* s) {
    if (!s || !s->initialized) return;

    // Stop any active TX capture first
    if (s->capture_enabled) {
        s->capture_enabled = false;
        if (s->capture_thread_running) {
            pthread_join(s->capture_thread, NULL);
            s->capture_thread_running = false;
        }
        if (s->capture_stream) {
            pa_simple_free(s->capture_stream);
            s->capture_stream = NULL;
        }
    }

    // Stop loop thread — it may be calling audio_queue_play
    if (s->thread_running) {
        s->stop_requested = true;
        pthread_cond_signal(&s->cond);
        pthread_join(s->thread, NULL);
        s->thread_running = false;
    }
    // Now safe to free audio backend — loop thread is gone
#ifdef USE_RTAUDIO
	if (args_rtaudio) {
		audio_rtaudio_deinit(&g_rtaudio);
	} else
#endif
	{
		audio_pa_cleanup(s);
	}
    stream_common_deinit(&s->common);
    if (s->device_name) { free(s->device_name); s->device_name = NULL; }
    pthread_mutex_destroy(&s->mutex);
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->pa_mutex);
    s->initialized = false;
}
int audio_stream_init(const char* device_name) {
    return audio_stream_init_internal(&g_audio_stream, device_name);
}
void audio_stream_deinit(void) {
    audio_stream_deinit_internal(&g_audio_stream);
}
// Toggle audio monitor (playback) on/off
// pa_simple has no pause — free to stop, recreate to start
void audio_stream_toggle_playback(void) {
#ifdef USE_RTAUDIO
	if (args_rtaudio) {
		audio_rtaudio_toggle_playback(&g_rtaudio);
		return;
	}
#endif

	// PulseAudio path
	audio_stream_t* s = &g_audio_stream;
	if (!s->initialized) return;
	pthread_mutex_lock(&s->pa_mutex);
	if (s->playback_stream) {
		// Turn off
		pa_simple_free(s->playback_stream);
		s->playback_stream = NULL;
		s->playback_enabled = false;
		pthread_mutex_unlock(&s->pa_mutex);
		log_feedback("audio: off");
		status_log_report_audio_mon(false);
	} else {
		// Turn on — open without holding pa_mutex to avoid deadlock in audio_pa_open
		pthread_mutex_unlock(&s->pa_mutex);
		pa_simple* ps = audio_pa_open(s->device_name);
		pthread_mutex_lock(&s->pa_mutex);
		s->playback_stream = ps;
		s->playback_enabled = (ps != NULL);
		pthread_mutex_unlock(&s->pa_mutex);
		if (ps) {
			log_feedback("audio: on");
			status_log_report_audio_mon(true);
		}
	}
}
//
// RX source switching -- rig audio (RS-BA1) vs remote KiwiSDR
//

void audio_stream_toggle_source(void) {

	if (g_audio_source == AUDIO_SRC_RIG) {
		if (audio_kiwi_start() != 0) {
			log_error("kiwi: could not start Kiwi RX, staying on rig audio");
			return;
		}
		g_audio_source = AUDIO_SRC_KIWI;
		log_feedback("audio source: kiwi (%s)", args_kiwi_host ? args_kiwi_host : "?");
	} else {
		audio_kiwi_stop();
		g_audio_source = AUDIO_SRC_RIG;
		const char* rig_name = g_control_stream.device_name[0] ?
			g_control_stream.device_name : "rig";
		log_feedback("audio source: %s", rig_name);
	}
}

// Called by audio_kiwi.c with decoded mono PCM. Dropped unless Kiwi is
// active. Kiwi audio is single-channel; when stereo output is requested
// we duplicate L->R ourselves here, since audio_queue_play()'s built-in
// duplication logic assumes RS-BA1's already-interleaved L/R layout,
// not plain mono input.
void audio_stream_inject_pcm(const uint8_t* data, size_t len) {

	if (g_audio_source != AUDIO_SRC_KIWI) return;

	audio_stream_t* s = &g_audio_stream;
	if (!s->initialized) return;

	if (!args_stereo) {
		audio_queue_play(s, data, len);
		return;
	}

	static uint8_t stereo_buf[4096];
	size_t mono_samples = len / sizeof(int16_t);
	size_t max_samples  = sizeof(stereo_buf) / sizeof(int16_t) / 2;
	if (mono_samples > max_samples) mono_samples = max_samples;

	const int16_t* mono_in = (const int16_t*)data;
	int16_t*       out     = (int16_t*)stereo_buf;

	for (size_t i = 0; i < mono_samples; i++) {
		out[i * 2]     = mono_in[i];
		out[i * 2 + 1] = mono_in[i];
	}

	audio_queue_play(s, stereo_buf, mono_samples * 2 * sizeof(int16_t));
}

//
// Toggle PTT and TX audio capture
//

// Track whether playback was active before TX muted it.
// Used to restore playback state when PTT is released.
static bool playback_was_on_before_tx = false;

void audio_stream_toggle_recording(void) {
	bool new_state = !g_civ_control.ptt;
	audio_stream_t *s = &g_audio_stream;

	if (new_state) {
		// Starting TX — mute local speaker unless --moni is set
		if (!args_moni) {
			playback_was_on_before_tx = s->playback_enabled;
			if (s->playback_enabled) {
				audio_stream_toggle_playback();
				log_feedback("audio: speaker muted for TX (--moni to keep active)");
			}
		}

		// Starting TX — open mic capture on the active backend
#ifdef USE_RTAUDIO
		if (args_rtaudio) {
			if (audio_rtaudio_start_capture(&g_rtaudio) != 0) {
				log_feedback("TX: failed to start mic capture (RtAudio)");
				return;
			}
		} else
#endif
		{
			// PulseAudio capture path
			pa_sample_spec ss = {
				.format   = PA_SAMPLE_S16LE,
				.rate     = AUDIO_SAMPLE_RATE,
				.channels = AUDIO_CHANNELS
			};
			// Request low-latency capture: 20ms fragments (960 samples * 2 bytes)
			pa_buffer_attr ba = {
				.maxlength = (uint32_t)-1,           // default max buffer
				.tlength   = (uint32_t)-1,           // not used for recording
				.prebuf    = (uint32_t)-1,           // not used for recording
				.minreq    = (uint32_t)-1,           // not used for recording
				.fragsize  = 960 * sizeof(int16_t)   // 20ms fragments
			};
			int error;
			s->capture_stream = pa_simple_new(
				NULL, "kappanhang", PA_STREAM_RECORD,
				NULL, "Radio TX", &ss, NULL, &ba, &error);
			if (!s->capture_stream) {
				log_error("PulseAudio capture init failed: %s", pa_strerror(error));
				log_feedback("TX: failed to start mic capture (PulseAudio)");
				return;
			}
			pa_tx_ring_reset();
			s->capture_enabled = true;
			s->capture_thread_running = true;
			if (pthread_create(&s->capture_thread, NULL,
			                   pa_capture_thread_func, s) != 0) {
				log_error("failed to create PA capture thread");
				s->capture_enabled = false;
				s->capture_thread_running = false;
				pa_simple_free(s->capture_stream);
				s->capture_stream = NULL;
				return;
			}
			log_print("PulseAudio capture started (default input device)");
		}

		s->tx_active = true;
		if (civ_control_set_ptt(true) == 0) {
			log_feedback("TX: PTT ON");
		} else {
			log_feedback("TX: PTT command failed");
			s->tx_active = false;
#ifdef USE_RTAUDIO
			if (args_rtaudio) {
				audio_rtaudio_stop_capture(&g_rtaudio);
			} else
#endif
			{
				s->capture_enabled = false;
				if (s->capture_thread_running) {
					pthread_join(s->capture_thread, NULL);
					s->capture_thread_running = false;
				}
				if (s->capture_stream) {
					pa_simple_free(s->capture_stream);
					s->capture_stream = NULL;
				}
			}
			// Restore speaker if we muted it
			if (!args_moni && playback_was_on_before_tx) {
				if (!s->playback_enabled)
					audio_stream_toggle_playback();
				playback_was_on_before_tx = false;
			}
		}
	} else {
		// Ending TX — stop capture first, then release PTT
		s->tx_active = false;
		civ_control_set_ptt(false);
#ifdef USE_RTAUDIO
		if (args_rtaudio) {
			audio_rtaudio_stop_capture(&g_rtaudio);
		} else
#endif
		{
			s->capture_enabled = false;
			if (s->capture_thread_running) {
				pthread_join(s->capture_thread, NULL);
				s->capture_thread_running = false;
			}
			if (s->capture_stream) {
				pa_simple_free(s->capture_stream);
				s->capture_stream = NULL;
			}
			log_print("PulseAudio capture stopped");
		}
		log_feedback("TX: PTT OFF");

		// Restore local speaker if it was muted by TX
		if (!args_moni && playback_was_on_before_tx) {
			if (!s->playback_enabled) {
				audio_stream_toggle_playback();
				log_feedback("audio: speaker restored");
			}
			playback_was_on_before_tx = false;
		}
	}
}
