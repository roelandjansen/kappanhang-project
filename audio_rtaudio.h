#ifndef KAPPANHANG_AUDIO_RTAUDIO_H
#define KAPPANHANG_AUDIO_RTAUDIO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>  // for size_t

#ifdef __cplusplus
extern "C" {
#endif

// Opaque pointer - actual type defined in .cpp file
typedef struct RtAudioOpaque RtAudioOpaque;

#define AUDIO_SAMPLE_RATE 48000

typedef struct {
	RtAudioOpaque* dac;
	bool           playback_enabled;
	int            channels;
} audio_rtaudio_t;

//
// Initialize RtAudio
//

int audio_rtaudio_init(audio_rtaudio_t* audio, const char* device_name, int channels);

//
// Cleanup RtAudio
//

void audio_rtaudio_deinit(audio_rtaudio_t* audio);

//
// Queue audio for playback
//

void audio_rtaudio_queue(audio_rtaudio_t* audio, const uint8_t* data, size_t len);

//
// Toggle playback on/off
//

void audio_rtaudio_toggle_playback(audio_rtaudio_t* audio);

#ifdef __cplusplus
}
#endif

#endif // KAPPANHANG_AUDIO_RTAUDIO_H
