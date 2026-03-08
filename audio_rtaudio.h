#ifndef KAPPANHANG_AUDIO_RTAUDIO_H
#define KAPPANHANG_AUDIO_RTAUDIO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

//
// RtAudio backend for kappanhang
//

#define AUDIO_SAMPLE_RATE 48000

//
// Opaque pointer (actual type defined in .cpp file)
//

typedef struct RtAudioOpaque RtAudioOpaque;

//
// RtAudio context
//

typedef struct {
	RtAudioOpaque*  dac;                    // RtAudio device context (opaque)
	bool            playback_enabled;       // Is playback currently enabled?
	int             channels;               // Number of audio channels (1=mono, 2=stereo)
} audio_rtaudio_t;

//
// RtAudio functions
//

int  audio_rtaudio_init(audio_rtaudio_t* audio, const char* device_name, int channels);  // Initialize RtAudio
void audio_rtaudio_deinit(audio_rtaudio_t* audio);                                       // Cleanup RtAudio
void audio_rtaudio_queue(audio_rtaudio_t* audio, const uint8_t* data, size_t len);      // Queue audio for playback
void audio_rtaudio_toggle_playback(audio_rtaudio_t* audio);                              // Toggle playback on/off

#ifdef __cplusplus
}
#endif

#endif // KAPPANHANG_AUDIO_RTAUDIO_H
