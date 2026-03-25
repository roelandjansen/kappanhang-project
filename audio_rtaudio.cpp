// Note: This file must be compiled as C++ (.cpp) due to RtAudio
// Use: g++ -c audio_rtaudio.cpp -o audio_rtaudio.o

#include "audio_rtaudio.h"

// C includes wrapped for C++ linkage
extern "C" {
#include "log.h"
#include "args.h"
#include "civ_control.h"
}

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <pthread.h>

// RtAudio header location varies by installation method:
// - From package: <rtaudio/RtAudio.h>
// - From source:  <RtAudio.h>
#ifdef RTAUDIO_SYSTEM_HEADER
#include <rtaudio/RtAudio.h>
#else
#include <RtAudio.h>
#endif

//
// Ring buffer for audio samples
//

#define RING_BUFFER_SIZE (48000 * 8)  // 4 seconds at 48kHz stereo 16-bit (increased from 1s)
#define TX_RING_BUFFER_SIZE (1920 * 8)  // ~160ms TX buffer (8 frames)

typedef struct {
	int16_t buffer[RING_BUFFER_SIZE];
	size_t  write_pos;
	size_t  read_pos;
	size_t  available;
	pthread_mutex_t mutex;
} ring_buffer_t;

typedef struct {
	int16_t buffer[TX_RING_BUFFER_SIZE];
	size_t  write_pos;
	size_t  read_pos;
	size_t  available;
	pthread_mutex_t mutex;
} tx_ring_buffer_t;

static ring_buffer_t g_ring_buffer = {{0}, 0, 0, 0, PTHREAD_MUTEX_INITIALIZER};
static tx_ring_buffer_t g_tx_ring_buffer = {{0}, 0, 0, 0, PTHREAD_MUTEX_INITIALIZER};

//
// Ring buffer operations
//

static void ring_buffer_init(ring_buffer_t* rb) {
	memset(rb->buffer, 0, sizeof(rb->buffer));
	rb->write_pos = 0;
	rb->read_pos  = 0;
	rb->available = 0;
	pthread_mutex_init(&rb->mutex, NULL);
}

static void ring_buffer_deinit(ring_buffer_t* rb) {
	pthread_mutex_destroy(&rb->mutex);
}

static size_t ring_buffer_write(ring_buffer_t* rb, const int16_t* data, size_t samples) {
	pthread_mutex_lock(&rb->mutex);
	
	size_t space = RING_BUFFER_SIZE - rb->available;
	if (samples > space) {
		// Buffer overrun — drop oldest samples
		log_debug("rtaudio: ring buffer overrun, dropping %zu samples", samples - space);
		samples = space;
	}
	
	size_t to_write = samples;
	while (to_write > 0) {
		size_t chunk = RING_BUFFER_SIZE - rb->write_pos;
		if (chunk > to_write)
			chunk = to_write;
		
		memcpy(&rb->buffer[rb->write_pos], data, chunk * sizeof(int16_t));
		rb->write_pos = (rb->write_pos + chunk) % RING_BUFFER_SIZE;
		data += chunk;
		to_write -= chunk;
	}
	
	rb->available += samples;
	pthread_mutex_unlock(&rb->mutex);
	return samples;
}

static size_t ring_buffer_read(ring_buffer_t* rb, int16_t* out, size_t samples) {
	pthread_mutex_lock(&rb->mutex);
	
	if (samples > rb->available)
		samples = rb->available;
	
	size_t to_read = samples;
	while (to_read > 0) {
		size_t chunk = RING_BUFFER_SIZE - rb->read_pos;
		if (chunk > to_read)
			chunk = to_read;
		
		memcpy(out, &rb->buffer[rb->read_pos], chunk * sizeof(int16_t));
		rb->read_pos = (rb->read_pos + chunk) % RING_BUFFER_SIZE;
		out += chunk;
		to_read -= chunk;
	}
	
	rb->available -= samples;
	pthread_mutex_unlock(&rb->mutex);
	return samples;
}

//
// TX ring buffer operations
//

static void tx_ring_buffer_init(tx_ring_buffer_t* rb) {
	memset(rb->buffer, 0, sizeof(rb->buffer));
	rb->write_pos = 0;
	rb->read_pos  = 0;
	rb->available = 0;
	pthread_mutex_init(&rb->mutex, NULL);
}

static void tx_ring_buffer_deinit(tx_ring_buffer_t* rb) {
	pthread_mutex_destroy(&rb->mutex);
}

static size_t tx_ring_buffer_write(tx_ring_buffer_t* rb, const int16_t* data, size_t samples) {
	pthread_mutex_lock(&rb->mutex);

	size_t space = TX_RING_BUFFER_SIZE - rb->available;
	if (samples > space) {
		// Buffer overrun — drop oldest samples
		log_debug("rtaudio: TX ring buffer overrun, dropping %zu samples", samples - space);
		samples = space;
	}

	size_t to_write = samples;
	while (to_write > 0) {
		size_t chunk = TX_RING_BUFFER_SIZE - rb->write_pos;
		if (chunk > to_write)
			chunk = to_write;

		memcpy(&rb->buffer[rb->write_pos], data, chunk * sizeof(int16_t));
		rb->write_pos = (rb->write_pos + chunk) % TX_RING_BUFFER_SIZE;
		data += chunk;
		to_write -= chunk;
	}

	rb->available += samples;
	pthread_mutex_unlock(&rb->mutex);
	return samples;
}

static size_t tx_ring_buffer_read(tx_ring_buffer_t* rb, int16_t* out, size_t samples) {
	pthread_mutex_lock(&rb->mutex);

	size_t available = rb->available;
	if (samples > available) {
		// Underrun — return what we have
		samples = available;
	}

	size_t to_read = samples;
	while (to_read > 0) {
		size_t chunk = TX_RING_BUFFER_SIZE - rb->read_pos;
		if (chunk > to_read)
			chunk = to_read;

		memcpy(out, &rb->buffer[rb->read_pos], chunk * sizeof(int16_t));
		rb->read_pos = (rb->read_pos + chunk) % TX_RING_BUFFER_SIZE;
		out += chunk;
		to_read -= chunk;
	}

	rb->available -= samples;
	pthread_mutex_unlock(&rb->mutex);
	return samples;
}

static size_t tx_ring_buffer_available(tx_ring_buffer_t* rb) {
	pthread_mutex_lock(&rb->mutex);
	size_t avail = rb->available;
	pthread_mutex_unlock(&rb->mutex);
	return avail;
}

//
// RtAudio callback
//

static int rtaudio_callback(void* outputBuffer, void* inputBuffer,
                            unsigned int nFrames, double streamTime,
                            RtAudioStreamStatus status, void* userData) {
	(void)inputBuffer;
	(void)streamTime;
	
	audio_rtaudio_t* audio = (audio_rtaudio_t*)userData;
	int16_t* out = (int16_t*)outputBuffer;
	
	if (status)
		log_debug("rtaudio: stream status flags: 0x%x", status);
	
	if (!audio->playback_enabled) {
		memset(out, 0, nFrames * audio->channels * sizeof(int16_t));
		return 0;
	}
	
	size_t samples_needed = nFrames * audio->channels;
	size_t samples_read = ring_buffer_read(&g_ring_buffer, out, samples_needed);
	
	// Fill remainder with silence if buffer underrun
	if (samples_read < samples_needed) {
		memset(&out[samples_read], 0, (samples_needed - samples_read) * sizeof(int16_t));
		// Log ALL underruns to diagnose rattling
		log_debug("rtaudio: buffer underrun! read=%zu needed=%zu deficit=%zu", 
		          samples_read, samples_needed, samples_needed - samples_read);
	}
	
	return 0;
}

//
// Initialize RtAudio
//

int audio_rtaudio_init(audio_rtaudio_t* audio, const char* device_name, int channels) {
	memset(audio, 0, sizeof(*audio));
	audio->channels = channels;
	
	ring_buffer_init(&g_ring_buffer);
	
	try {
		audio->dac = (RtAudioOpaque*)new RtAudio();
	} catch (RtAudioErrorType& e) {
		log_error("rtaudio: failed to create RtAudio instance (error type: %d)", e);
		return -1;
	} catch (...) {
		log_error("rtaudio: failed to create RtAudio instance (unknown error)");
		return -1;
	}
	
	RtAudio* dac = (RtAudio*)audio->dac;
	
	if (dac->getDeviceCount() < 1) {
		log_error("rtaudio: no audio devices found");
		delete dac;
		audio->dac = NULL;
		return -1;
	}
	
	RtAudio::StreamParameters params;
	
	// If device_name specified, try to find it
	if (device_name && device_name[0]) {
		bool found = false;
		unsigned int devices = dac->getDeviceCount();
		for (unsigned int i = 0; i < devices; i++) {
			RtAudio::DeviceInfo info = dac->getDeviceInfo(i);
			if (info.name.find(device_name) != std::string::npos && 
			    info.outputChannels >= (unsigned int)channels) {
				params.deviceId = i;
				found = true;
				log_print("rtaudio: using device '%s' (id=%u)", info.name.c_str(), i);
				break;
			}
		}
		if (!found) {
			log_print("rtaudio: device '%s' not found, using default", device_name);
			params.deviceId = dac->getDefaultOutputDevice();
		}
	} else {
		params.deviceId = dac->getDefaultOutputDevice();
	}
	
	RtAudio::DeviceInfo info = dac->getDeviceInfo(params.deviceId);
	log_print("rtaudio: opening device '%s'", info.name.c_str());
	
	params.nChannels = channels;
	params.firstChannel = 0;
	
	RtAudio::StreamOptions options;
	options.flags = RTAUDIO_MINIMIZE_LATENCY | RTAUDIO_SCHEDULE_REALTIME;
	options.numberOfBuffers = 8;  // Increased from 4
	options.streamName = "kappanhang";
	
	// Buffer size: configurable via --buffer (default: 2048 frames = ~43ms at 48kHz)
	// Tuned to absorb network jitter (packets arrive in bursts with 15-29ms gaps)
	unsigned int bufferFrames = (unsigned int)args_rtaudio_buffer;
	
	try {
		dac->openStream(&params, NULL, RTAUDIO_SINT16, AUDIO_SAMPLE_RATE,
		                       &bufferFrames, &rtaudio_callback, audio, &options);
		dac->startStream();
		audio->playback_enabled = true;
		log_print("rtaudio: stream started (buffer=%u frames, rate=%u Hz, channels=%d)",
		          bufferFrames, AUDIO_SAMPLE_RATE, channels);
	} catch (RtAudioErrorType& e) {
		log_error("rtaudio: failed to open stream (error type: %d)", e);
		delete dac;
		audio->dac = NULL;
		return -1;
	} catch (...) {
		log_error("rtaudio: failed to open stream (unknown error)");
		delete dac;
		audio->dac = NULL;
		return -1;
	}
	
	return 0;
}

//
// Cleanup RtAudio
//

void audio_rtaudio_deinit(audio_rtaudio_t* audio) {
	if (audio->dac) {
		RtAudio* dac = (RtAudio*)audio->dac;
		try {
			if (dac->isStreamRunning())
				dac->stopStream();
			if (dac->isStreamOpen())
				dac->closeStream();
		} catch (RtAudioErrorType& e) {
			log_error("rtaudio: cleanup error (error type: %d)", e);
		} catch (...) {
			log_error("rtaudio: cleanup error (unknown)");
		}
		delete dac;
		audio->dac = NULL;
	}
	
	ring_buffer_deinit(&g_ring_buffer);
}

//
// Queue audio for playback
//

void audio_rtaudio_queue(audio_rtaudio_t* audio, const uint8_t* data, size_t len) {
	if (!audio->playback_enabled)
		return;
	
	// Radio sends proper stereo data - just queue it directly
	const int16_t* samples = (const int16_t*)data;
	size_t num_samples = len / sizeof(int16_t);
	ring_buffer_write(&g_ring_buffer, samples, num_samples);
}

//
// Toggle playback on/off
//

void audio_rtaudio_toggle_playback(audio_rtaudio_t* audio) {
	audio->playback_enabled = !audio->playback_enabled;
	log_print("rtaudio: playback %s", audio->playback_enabled ? "ON" : "OFF");
}

//
// TX capture callback
//

static int rtaudio_capture_callback(void* outputBuffer, void* inputBuffer,
                                    unsigned int nFrames, double streamTime,
                                    RtAudioStreamStatus status, void* userData) {
	(void)outputBuffer;
	(void)streamTime;
	(void)userData;

	if (status)
		log_debug("rtaudio: capture status flags: 0x%x", status);

	if (!inputBuffer)
		return 0;

	const int16_t* in = (const int16_t*)inputBuffer;
	tx_ring_buffer_write(&g_tx_ring_buffer, in, nFrames);

	return 0;
}

//
// Start mic capture
//

int audio_rtaudio_start_capture(audio_rtaudio_t* audio) {
	if (audio->capture_enabled) {
		log_debug("rtaudio: capture already running");
		return 0;
	}

	tx_ring_buffer_init(&g_tx_ring_buffer);

	try {
		audio->adc = (RtAudioOpaque*)new RtAudio();
	} catch (RtAudioErrorType& e) {
		log_error("rtaudio: failed to create capture instance (error type: %d)", e);
		return -1;
	} catch (...) {
		log_error("rtaudio: failed to create capture instance (unknown error)");
		return -1;
	}

	RtAudio* adc = (RtAudio*)audio->adc;

	if (adc->getDeviceCount() < 1) {
		log_error("rtaudio: no audio devices found for capture");
		delete adc;
		audio->adc = NULL;
		return -1;
	}

	RtAudio::StreamParameters params;
	params.deviceId = adc->getDefaultInputDevice();
	params.nChannels = 1;  // Mono mic input
	params.firstChannel = 0;

	RtAudio::DeviceInfo info = adc->getDeviceInfo(params.deviceId);
	log_print("rtaudio: opening capture device '%s'", info.name.c_str());

	RtAudio::StreamOptions options;
	options.flags = RTAUDIO_MINIMIZE_LATENCY;
	options.numberOfBuffers = 4;
	options.streamName = "kappanhang-tx";

	// 960 frames = 20ms at 48kHz (matches TX packet rate)
	unsigned int bufferFrames = 960;

	try {
		adc->openStream(NULL, &params, RTAUDIO_SINT16, AUDIO_SAMPLE_RATE,
		                &bufferFrames, &rtaudio_capture_callback, audio, &options);
		adc->startStream();
		audio->capture_enabled = true;
		log_print("rtaudio: capture started (buffer=%u frames)", bufferFrames);
	} catch (RtAudioErrorType& e) {
		log_error("rtaudio: failed to open capture stream (error type: %d)", e);
		delete adc;
		audio->adc = NULL;
		return -1;
	} catch (...) {
		log_error("rtaudio: failed to open capture stream (unknown error)");
		delete adc;
		audio->adc = NULL;
		return -1;
	}

	return 0;
}

//
// Stop mic capture
//

void audio_rtaudio_stop_capture(audio_rtaudio_t* audio) {
	if (!audio->capture_enabled)
		return;

	audio->capture_enabled = false;

	if (audio->adc) {
		RtAudio* adc = (RtAudio*)audio->adc;
		try {
			if (adc->isStreamRunning())
				adc->stopStream();
			if (adc->isStreamOpen())
				adc->closeStream();
		} catch (RtAudioErrorType& e) {
			log_error("rtaudio: capture cleanup error (error type: %d)", e);
		} catch (...) {
			log_error("rtaudio: capture cleanup error (unknown)");
		}
		delete adc;
		audio->adc = NULL;
	}

	tx_ring_buffer_deinit(&g_tx_ring_buffer);
	log_print("rtaudio: capture stopped");
}

//
// Read samples from TX buffer
//

size_t audio_rtaudio_read_tx(int16_t* out, size_t samples) {
	return tx_ring_buffer_read(&g_tx_ring_buffer, out, samples);
}

//
// Get available TX samples
//

size_t audio_rtaudio_tx_available(void) {
	return tx_ring_buffer_available(&g_tx_ring_buffer);
}
