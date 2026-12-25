#include "audio_kiwi.h"
#include "kiwi_client.h"
#include "audio_stream.h"
#include "civ_control.h"
#include "log.h"
#include "args.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

//
// Tuning constants
//

#define KIWI_AR_IN_HZ             12000    // Kiwi baseband decimation rate
#define KIWI_AR_OUT_HZ            48000    // Requested output rate -- not guaranteed honored
#define KIWI_TARGET_RATE_HZ       48000    // Rate audio_stream_inject_pcm() expects
#define KIWI_RATE_MEASURE_FRAMES  40       // SND frames to average over before locking rate
#define KIWI_RATE_TOLERANCE_PCT   5        // Skip resampling if measured rate is this close

#define SND_HDR_LEN               10       // "SND" + flags(1) + seq(4) + smeter(2)
#define SND_SMETER_OFFSET         8

#define KIWI_RESAMPLE_BUF_SAMPLES 8192     // Max samples per resample pass

//
// Per-mode default filter width (Hz offsets from carrier, sideband-aware,
// matching kiwi_set_freq_mode()'s convention)
//

typedef struct {
	int32_t low_cut;
	int32_t high_cut;
} kiwi_mode_width_t;

static const kiwi_mode_width_t kiwi_mode_width[] = {
	[KIWI_MODE_AM]   = { -5000, 5000 },
	[KIWI_MODE_AMN]  = { -2500, 2500 },
	[KIWI_MODE_USB]  = {   300, 2700 },
	[KIWI_MODE_LSB]  = { -2700, -300 },
	[KIWI_MODE_CW]   = {   300,  800 },
	[KIWI_MODE_CWN]  = {   400,  700 },
	[KIWI_MODE_NBFM] = { -6000, 6000 },
	[KIWI_MODE_IQ]   = { -5000, 5000 },
};

//
// Rig mode -> Kiwi mode mapping
//
// Indices match civ_operating_modes[] in civ_control.c: LSB, USB, AM, CW,
// RTTY, FM, WFM, CW-R, RTTY-R, DV. Modes with no Kiwi equivalent fall
// back to the closest usable mode and log once the first time they're hit.
//

typedef struct {
	kiwi_mode_t mode;
	bool        is_fallback;
} rig_to_kiwi_mode_t;

static const rig_to_kiwi_mode_t rig_to_kiwi_mode[] = {
	{ KIWI_MODE_LSB,  false },  // 0 LSB
	{ KIWI_MODE_USB,  false },  // 1 USB
	{ KIWI_MODE_AM,   false },  // 2 AM
	{ KIWI_MODE_CW,   false },  // 3 CW
	{ KIWI_MODE_USB,  true  },  // 4 RTTY    -> USB
	{ KIWI_MODE_NBFM, false },  // 5 FM
	{ KIWI_MODE_AM,   true  },  // 6 WFM     -> AM
	{ KIWI_MODE_CW,   true  },  // 7 CW-R    -> CW (Kiwi has no reverse CW)
	{ KIWI_MODE_USB,  true  },  // 8 RTTY-R  -> USB
	{ KIWI_MODE_AM,   true  },  // 9 DV      -> AM
};
#define RIG_TO_KIWI_MODE_COUNT (sizeof(rig_to_kiwi_mode) / sizeof(rig_to_kiwi_mode[0]))

//
// Backend state
//

typedef struct {
	kiwi_client_t   client;

	pthread_t       thread;
	bool            thread_running;
	bool            stop_requested;

	pthread_mutex_t mutex;             // protects pending_* fields below
	bool            pending_update;
	uint32_t        pending_freq_hz;
	int             pending_mode_idx;

	bool            rate_locked;
	double          measured_rate_hz;
	long            measure_sample_count;
	struct timespec measure_start;
	int             measure_frames_seen;

	int             last_logged_fallback_idx;  // -1 = none logged yet
} audio_kiwi_t;

static audio_kiwi_t g_kiwi = {
	.mutex = PTHREAD_MUTEX_INITIALIZER,   // never destroyed: retunes come from other threads
	.last_logged_fallback_idx = -1,
};

//
// linear_resample_to_48k
//
// Minimal linear-interpolation resampler, mono S16LE in -> mono S16LE
// out at KIWI_TARGET_RATE_HZ. Not hi-fi, but sufficient for SSB/AM/CW/FM
// monitoring, and avoids pulling in a resampling library for a single
// RX-only audio path.
//

static size_t linear_resample_to_48k(const int16_t *in, size_t in_samples,
                                      double in_rate_hz, int16_t *out, size_t out_max) {

	if (in_rate_hz <= 0.0 || in_samples == 0) return 0;

	double ratio = (double)KIWI_TARGET_RATE_HZ / in_rate_hz;
	size_t out_samples = (size_t)((double)in_samples * ratio);
	if (out_samples > out_max) out_samples = out_max;

	for (size_t i = 0; i < out_samples; i++) {
		double src_pos = (double)i / ratio;
		size_t idx = (size_t)src_pos;
		double frac = src_pos - (double)idx;

		if (idx + 1 >= in_samples) {
			out[i] = in[in_samples - 1];
			continue;
		}

		// In double: the step between two samples does not fit an int16_t
		out[i] = (int16_t)(in[idx] + ((double)in[idx + 1] - in[idx]) * frac);
	}

	return out_samples;
}

//
// resolve_kiwi_mode
//
// Maps a civ_operating_modes[] index to a kiwi_mode_t, logging once if
// this is a fallback mapping (no direct Kiwi equivalent).
//

static kiwi_mode_t resolve_kiwi_mode(audio_kiwi_t *k, int civ_mode_idx) {

	if (civ_mode_idx < 0 || (size_t)civ_mode_idx >= RIG_TO_KIWI_MODE_COUNT) {
		return KIWI_MODE_USB;
	}

	const rig_to_kiwi_mode_t *m = &rig_to_kiwi_mode[civ_mode_idx];

	if (m->is_fallback && k->last_logged_fallback_idx != civ_mode_idx) {
		k->last_logged_fallback_idx = civ_mode_idx;
		log_feedback("kiwi: rig mode has no direct Kiwi equivalent, using fallback");
	}

	return m->mode;
}

//
// send_retune
//
// Applies a pending freq/mode change to the live Kiwi connection.
// Called only from the RX thread -- kiwi_client_t is not safe to touch
// from multiple threads concurrently.
//

static void send_retune(audio_kiwi_t *k, uint32_t freq_hz, int civ_mode_idx) {

	kiwi_mode_t mode = resolve_kiwi_mode(k, civ_mode_idx);
	const kiwi_mode_width_t *w = &kiwi_mode_width[mode];

	kiwi_set_freq_mode(&k->client, freq_hz / 1000.0, mode, w->low_cut, w->high_cut);
}

//
// Kiwi connection setup and reconnect handling
//

#define KIWI_RECONNECT_DELAY_SEC 5   // Backoff between reconnect attempts

//
// kiwi_connect_and_setup
//
// Opens the TLS/WebSocket connection and replays the full setup sequence
// (auth, ident_user, retune to last known freq/mode, AR/squelch/agc/
// compression) and resets the rate-measurement state. Used both for the
// initial connect and for every reconnect after the Kiwi drops us --
// notably the server-side ~60 minute idle/session timeout.
//

static bool kiwi_connect_and_setup(audio_kiwi_t *k) {

	if (kiwi_connect(&k->client, args_kiwi_host, args_kiwi_port, !args_kiwi_notls) != 0) {
		log_error("kiwi: connect to %s:%u failed", args_kiwi_host, args_kiwi_port);
		return false;
	}

	kiwi_send_auth(&k->client, args_kiwi_password ? args_kiwi_password : "");
	kiwi_send_ident_user(&k->client, args_kiwi_user ? args_kiwi_user : "roeland-k");

	// pending_freq_hz/pending_mode_idx always hold the last known
	// freq/mode (set at audio_kiwi_start() and on every retune since),
	// regardless of pending_update, so this also re-applies the correct
	// tuning on reconnect rather than falling back to a stale default.
	pthread_mutex_lock(&k->mutex);
	uint32_t freq_hz  = k->pending_freq_hz;
	int      mode_idx = k->pending_mode_idx;
	k->pending_update = false;
	pthread_mutex_unlock(&k->mutex);

	send_retune(k, freq_hz, mode_idx);

	kiwi_send_text(&k->client, "SET AR OK in=12000 out=48000");
	kiwi_send_text(&k->client, "SET squelch=0 max=0");
	kiwi_send_text(&k->client, "SET agc=1 hang=0 thresh=-100 slope=6 decay=1000 manGain=50");
	kiwi_send_text(&k->client, "SET compression=0");  // raw PCM -- no codec to reverse

	clock_gettime(CLOCK_MONOTONIC, &k->measure_start);
	k->measure_sample_count = 0;
	k->measure_frames_seen = 0;
	k->rate_locked = false;
	k->measured_rate_hz = KIWI_AR_OUT_HZ;

	log_feedback("kiwi: connected to %s, RX audio active", args_kiwi_host);
	return true;
}

//
// kiwi_wait_before_reconnect
//
// Sleeps up to KIWI_RECONNECT_DELAY_SEC, polling stop_requested every
// 100ms so audio_kiwi_stop() stays responsive during the backoff.
//

static void kiwi_wait_before_reconnect(audio_kiwi_t *k) {

	for (int i = 0; i < KIWI_RECONNECT_DELAY_SEC * 10 && !k->stop_requested; i++) {
		usleep(100000);
	}
}

//
// audio_kiwi_thread
//

static void *audio_kiwi_thread(void *arg) {

	audio_kiwi_t *k = (audio_kiwi_t *)arg;
	unsigned char buf[4096];
	int opcode;

	while (!k->stop_requested) {

		if (!kiwi_connect_and_setup(k)) {
			kiwi_wait_before_reconnect(k);
			continue;
		}

		while (!k->stop_requested) {

			int n = kiwi_recv_frame(&k->client, &opcode, buf, sizeof(buf));
			if (n < 0) {
				log_error("kiwi: recv failed, reconnecting");
				break;
			}

			// Apply any pending retune between frames, not mid-parse.
			pthread_mutex_lock(&k->mutex);
			bool do_retune = k->pending_update;
			uint32_t rt_freq = k->pending_freq_hz;
			int      rt_mode = k->pending_mode_idx;
			k->pending_update = false;
			pthread_mutex_unlock(&k->mutex);

			if (do_retune) {
				send_retune(k, rt_freq, rt_mode);
			}

			if (opcode != 0x2 || n < SND_HDR_LEN) continue;
			if (buf[0] != 'S' || buf[1] != 'N' || buf[2] != 'D') continue;

			// Kiwi sends SND payload as big-endian 16-bit PCM (confirmed via
			// kiwi-diag-test: interpreting these bytes as native/little-endian
			// produces full-scale sample-to-sample jumps -- i.e. noise -- while
			// big-endian interpretation gives a smooth, plausible waveform).
			// x86 is little-endian, so every sample needs a byte swap here
			// regardless of host, since Kiwi's byte order is fixed, not
			// host-dependent.
			size_t pcm_samples = (size_t)(n - SND_HDR_LEN) / sizeof(int16_t);
			if (pcm_samples == 0) continue;

			static int16_t pcm_native[KIWI_RESAMPLE_BUF_SAMPLES];
			if (pcm_samples > KIWI_RESAMPLE_BUF_SAMPLES) pcm_samples = KIWI_RESAMPLE_BUF_SAMPLES;

			for (size_t i = 0; i < pcm_samples; i++) {
				const unsigned char *sp = &buf[SND_HDR_LEN + i * 2];
				pcm_native[i] = (int16_t)((sp[0] << 8) | sp[1]);
			}

			const int16_t *pcm = pcm_native;

			// Empirically measure the actual delivered sample rate over the
			// first KIWI_RATE_MEASURE_FRAMES frames -- the negotiated
			// "out=" value in the AR command is a request, not a guarantee
			// the firmware honors it exactly.
			if (!k->rate_locked) {
				k->measure_sample_count += (long)pcm_samples;

				struct timespec now;
				clock_gettime(CLOCK_MONOTONIC, &now);
				double elapsed = (now.tv_sec - k->measure_start.tv_sec) +
				                  (now.tv_nsec - k->measure_start.tv_nsec) / 1e9;

				k->measure_frames_seen++;

				if (k->measure_frames_seen >= KIWI_RATE_MEASURE_FRAMES && elapsed > 0.2) {
					k->measured_rate_hz = (double)k->measure_sample_count / elapsed;
					k->rate_locked = true;

					double pct_off = 100.0 * (k->measured_rate_hz - KIWI_TARGET_RATE_HZ)
					                  / KIWI_TARGET_RATE_HZ;
					if (pct_off < 0) pct_off = -pct_off;

					if (pct_off <= KIWI_RATE_TOLERANCE_PCT) {
						log_feedback("kiwi: audio rate confirmed ~%.0f Hz, no resample needed",
						             k->measured_rate_hz);
						k->measured_rate_hz = KIWI_TARGET_RATE_HZ;  // snap to exact
					} else {
						log_feedback("kiwi: audio rate measured ~%.0f Hz (requested %d), resampling to %d",
						             k->measured_rate_hz, KIWI_AR_OUT_HZ, KIWI_TARGET_RATE_HZ);
					}
				}
			}

			if (!k->rate_locked) {
				// Still measuring the true delivery rate -- don't play these
				// frames. Feeding them straight to the sink before we know
				// whether to resample plays them at the wrong speed (garbled/
				// fast), which is exactly the ~1s of noise heard at startup.
				continue;
			}

			if (k->measured_rate_hz != KIWI_TARGET_RATE_HZ) {
				static int16_t resample_buf[KIWI_RESAMPLE_BUF_SAMPLES];
				size_t out_samples = linear_resample_to_48k(pcm, pcm_samples,
				                          k->measured_rate_hz, resample_buf,
				                          KIWI_RESAMPLE_BUF_SAMPLES);
				audio_stream_inject_pcm((const uint8_t *)resample_buf,
				                         out_samples * sizeof(int16_t));
			} else {
				audio_stream_inject_pcm((const uint8_t *)pcm, pcm_samples * sizeof(int16_t));
			}
		}

		kiwi_close(&k->client);

		if (!k->stop_requested) {
			log_feedback("kiwi: connection lost, reconnecting to %s in %ds",
			             args_kiwi_host, KIWI_RECONNECT_DELAY_SEC);
			kiwi_wait_before_reconnect(k);
		}
	}

	return NULL;
}

//
// Public API
//

int audio_kiwi_start(void) {

	audio_kiwi_t *k = &g_kiwi;

	if (k->thread_running) return 0;

	if (!args_kiwi_host || !args_kiwi_host[0]) {
		log_error("kiwi: no --kiwi-host configured");
		return -1;
	}

	k->stop_requested = false;

	// Seed the initial tune from the rig's actual current state so the
	// Kiwi comes up on-frequency immediately, rather than defaulting
	// to a hardcoded fallback. audio_kiwi_set_freq_mode() is a no-op
	// until thread_running is true, so this can't rely on a prior call
	// from civ_control -- it has to be read here, before the thread
	// starts.
	if (g_civ_control.freq > 0) {
		k->pending_freq_hz  = g_civ_control.freq;
		k->pending_mode_idx = g_civ_control.operating_mode_idx;
		k->pending_update   = true;
	} else {
		// Rig state not yet settled (e.g. toggled 'k' immediately at
		// startup, before the first CI-V state broadcast) -- fall back
		// to a sane default; the next real freq/mode update will
		// correct it.
		k->pending_freq_hz  = 14200000;
		k->pending_mode_idx = 1;  // USB
		k->pending_update   = true;
		log_print("kiwi: rig freq not yet known, starting on fallback 14.200 USB");
	}

	if (pthread_create(&k->thread, NULL, audio_kiwi_thread, k) != 0) {
		log_error("kiwi: failed to start RX thread");
		return -1;
	}

	k->thread_running = true;
	return 0;
}

void audio_kiwi_stop(void) {

	audio_kiwi_t *k = &g_kiwi;

	if (!k->thread_running) return;

	k->stop_requested = true;
	pthread_join(k->thread, NULL);
	k->thread_running = false;

	log_feedback("kiwi: disconnected from %s", args_kiwi_host ? args_kiwi_host : "?");
}

void audio_kiwi_set_freq_mode(uint32_t freq_hz, int civ_mode_idx) {

	audio_kiwi_t *k = &g_kiwi;

	if (!k->thread_running) return;

	pthread_mutex_lock(&k->mutex);
	k->pending_freq_hz  = freq_hz;
	k->pending_mode_idx = civ_mode_idx;
	k->pending_update   = true;
	pthread_mutex_unlock(&k->mutex);
}
