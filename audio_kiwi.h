#ifndef KAPPANHANG_AUDIO_KIWI_H
#define KAPPANHANG_AUDIO_KIWI_H

#include <stdint.h>

//
// KiwiSDR RX audio backend
//
// Owns a background thread that connects to a remote KiwiSDR, keeps its
// tuned frequency/mode in sync with the rig's CI-V state, decodes SND
// audio frames to PCM, and feeds them into the shared playback path
// (audio_stream_inject_pcm) exactly like RS-BA1 rig audio does. Only
// one of {rig audio, kiwi audio} is ever actually written to the
// PulseAudio sink at a time -- see audio_stream_toggle_source().
//

//
// Lifecycle
//

int  audio_kiwi_start(void);   // Connect + spawn RX thread. 0 on success.
void audio_kiwi_stop(void);    // Disconnect + join RX thread. Safe if not started.

//
// Retune -- called from civ_control.c whenever the rig's freq/mode
// changes. No-op if the kiwi backend isn't running.
//

void audio_kiwi_set_freq_mode(uint32_t freq_hz, int civ_mode_idx);

#endif // KAPPANHANG_AUDIO_KIWI_H
