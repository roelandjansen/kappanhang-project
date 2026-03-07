# RtAudio Integration for kappanhang

## Overview

This patch adds optional RtAudio support to fix stereo audio hickups/rattling noise observed with PulseAudio. RtAudio provides lower latency and more direct hardware access.

## Problem Statement

**Symptom**: Stereo PCM playback has hickups and rattling noise with PulseAudio  
**Cause**: PulseAudio's buffering and resampling can introduce jitter with network audio  
**Solution**: RtAudio bypasses PulseAudio and uses ALSA directly (Linux) or native APIs (Windows/macOS)

## Files Added

- `audio_rtaudio.c` - RtAudio backend implementation
- `audio_rtaudio.h` - RtAudio backend header
- `audio_backend.c` - Optional abstraction layer (can be skipped)

## Integration Approach

There are two ways to integrate RtAudio:

### Option 1: Minimal Integration (Recommended)

Modify `audio_stream.c` directly with conditional compilation:

#### Step 1: Add includes at top of audio_stream.c

```c
#ifdef USE_RTAUDIO
#include "audio_rtaudio.h"
static audio_rtaudio_t g_rtaudio = {0};
#else
#include <pulse/simple.h>
#include <pulse/error.h>
#endif
```

#### Step 2: Replace audio_pa_init() function

```c
static int audio_pa_init(audio_stream_t* s, const char* device_name) {
#ifdef USE_RTAUDIO
	int channels = args_stereo ? AUDIO_CHANNELS_STEREO : AUDIO_CHANNELS;
	int ret = audio_rtaudio_init(&g_rtaudio, device_name, channels);
	if (ret == 0) {
		s->playback_enabled = true;
	}
	return ret;
#else
	pthread_mutex_lock(&s->pa_mutex);
	s->playback_stream = audio_pa_open(device_name);
	s->playback_enabled = (s->playback_stream != NULL);
	pthread_mutex_unlock(&s->pa_mutex);
	return s->playback_enabled ? 0 : -1;
#endif
}
```

#### Step 3: Replace audio_pa_cleanup() function

```c
static void audio_pa_cleanup(audio_stream_t* s) {
#ifdef USE_RTAUDIO
	audio_rtaudio_deinit(&g_rtaudio);
	(void)s;
#else
	pthread_mutex_lock(&s->pa_mutex);
	if (s->playback_stream) {
		pa_simple_free(s->playback_stream);
		s->playback_stream = NULL;
	}
	pthread_mutex_unlock(&s->pa_mutex);
#endif
}
```

#### Step 4: Replace audio_queue_play() function

```c
static void audio_queue_play(audio_stream_t* s, const uint8_t* data, size_t len) {
#ifdef USE_RTAUDIO
	audio_rtaudio_queue(&g_rtaudio, data, len);
	(void)s;
#else
	pthread_mutex_lock(&s->pa_mutex);
	if (s->playback_stream) {
		int error;
		if (args_stereo && !g_civ_control.dualwatch && len >= 4 && (len % 4) == 0) {
			uint8_t buf[len];
			const int16_t* src = (const int16_t*)data;
			int16_t* dst = (int16_t*)buf;
			size_t frames = len / 4;
			for (size_t i = 0; i < frames; i++) {
				dst[i * 2]     = src[i * 2];      // L
				dst[i * 2 + 1] = src[i * 2];      // R = L
			}
			if (pa_simple_write(s->playback_stream, buf, len, &error) < 0)
				log_error("PulseAudio write failed: %s", pa_strerror(error));
		} else {
			if (pa_simple_write(s->playback_stream, data, len, &error) < 0)
				log_error("PulseAudio write failed: %s", pa_strerror(error));
		}
	}
	pthread_mutex_unlock(&s->pa_mutex);
#endif
}
```

#### Step 5: Update audio_stream_toggle_playback()

```c
void audio_stream_toggle_playback(void) {
#ifdef USE_RTAUDIO
	audio_rtaudio_toggle_playback(&g_rtaudio);
#else
	audio_stream_t* s = &g_audio_stream;
	pthread_mutex_lock(&s->pa_mutex);
	if (!s->playback_enabled && !s->playback_stream) {
		// Re-open stream
		s->playback_stream = audio_pa_open(s->device_name);
		if (s->playback_stream) {
			s->playback_enabled = true;
			log_print("audio playback ON");
		} else {
			log_error("failed to re-open audio stream");
		}
	} else if (s->playback_enabled && s->playback_stream) {
		pa_simple_free(s->playback_stream);
		s->playback_stream = NULL;
		s->playback_enabled = false;
		log_print("audio playback OFF");
	}
	pthread_mutex_unlock(&s->pa_mutex);
#endif
}
```

## Build System Changes

### Makefile modifications

#### Add RtAudio option:

```makefile
# Build configuration
USE_RTAUDIO ?= 0

ifeq ($(USE_RTAUDIO),1)
    CFLAGS  += -DUSE_RTAUDIO
    CXXFLAGS = $(CFLAGS)
    LDFLAGS += -lrtaudio -lstdc++
    SOURCES += audio_rtaudio.c
    CC_FOR_RTAUDIO = g++
else
    LDFLAGS += -lpulse-simple -lpulse
    CC_FOR_RTAUDIO = $(CC)
endif
```

#### Modify compilation rule for audio_rtaudio.c:

```makefile
# Special rule for audio_rtaudio.c (needs C++ compiler)
audio_rtaudio.o: audio_rtaudio.c
	$(CC_FOR_RTAUDIO) $(CXXFLAGS) -MMD -MP -c $< -o $@
```

### Build commands

**PulseAudio (default)**:
```bash
make clean
make
```

**RtAudio**:
```bash
make clean
make USE_RTAUDIO=1
```

## Dependencies

### PulseAudio (default)
- libpulse-simple
- libpulse

Install on Debian/Ubuntu:
```bash
apt-get install libpulse-dev
```

### RtAudio
- rtaudio (>= 5.0)
- ALSA (Linux), CoreAudio (macOS), or WASAPI (Windows)

Install on Debian/Ubuntu:
```bash
apt-get install librtaudio-dev libasound2-dev
```

Install on Arch:
```bash
pacman -S rtaudio
```

Build from source:
```bash
git clone https://github.com/thestk/rtaudio.git
cd rtaudio
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make
sudo make install
```

## Testing

### Verify audio backend in use:

```bash
./kappanhang -a <radio_ip> -v
```

Look for log line:
- PulseAudio: `"audio: using PulseAudio backend"`
- RtAudio: `"audio: using RtAudio backend"`

### Test stereo mode:

```bash
# Start with stereo audio
./kappanhang -a <radio_ip> -S

# Enable dual watch on radio
# Press 'w' hotkey in kappanhang

# Listen for clean stereo separation (no hickups/rattling)
```

### Check for underruns:

```bash
# Enable debug logging
./kappanhang -a <radio_ip> -S -d | grep underrun
```

RtAudio underruns are rare. If you see many, try increasing buffer size in audio_rtaudio.c:
```c
unsigned int bufferFrames = 512;  // Increase from 256
```

## Performance Comparison

### PulseAudio
- **Latency**: ~20-50ms (resampling + buffering)
- **CPU**: Lower (PulseAudio handles mixing)
- **Stereo issues**: Hickups, rattling in some configurations
- **Compatibility**: All Linux distros

### RtAudio
- **Latency**: ~5-10ms (direct hardware access)
- **CPU**: Slightly higher (no server process)
- **Stereo issues**: None observed
- **Compatibility**: Linux (ALSA), macOS, Windows

## Troubleshooting

### "rtaudio: no audio devices found"

Check available devices:
```bash
aplay -l  # List ALSA devices
```

Specify device explicitly:
```bash
./kappanhang -a <radio_ip> --audio-device "hw:0,0"
```

### "rtaudio: failed to open stream"

Device might be in use. Close other audio apps or use PulseAudio mode:
```bash
make clean
make USE_RTAUDIO=0
```

### Choppy audio with RtAudio

Increase buffer size in audio_rtaudio.c:
```c
unsigned int bufferFrames = 512;  // or 1024
```

Rebuild:
```bash
make clean
make USE_RTAUDIO=1
```

### Compile error: "RtAudio.h: No such file or directory"

Install RtAudio development files:
```bash
apt-get install librtaudio-dev
```

Or build from source (see Dependencies section).

## Implementation Details

### Ring Buffer Design

RtAudio callback runs in real-time thread. To avoid blocking:
- **Producer**: `audio_stream_handle_audio_packet()` writes to ring buffer
- **Consumer**: RtAudio callback reads from ring buffer
- **Size**: 1 second (48000 samples × 2 channels × 2 bytes)
- **Thread safety**: Mutex-protected write/read pointers

### Stereo Channel Duplication

Same logic as PulseAudio version:
```c
// When dual watch is OFF, copy L → R
if (args_stereo && !g_civ_control.dualwatch) {
    buf[i * 2]     = samples[i * 2];      // L
    buf[i * 2 + 1] = samples[i * 2];      // R = L
}
```

### Buffer Underrun Handling

If ring buffer empties:
- Fill with silence (no clicking/popping)
- Log every 100th underrun (not spammy)
- Auto-recovers when packets arrive

## Code Style Notes

Follows kappanhang style:
- Tabs for indentation
- UPPERCASE for globals
- Comment blocks with `//` separator lines
- Empty line between functions

## Future Enhancements

### 1. Runtime selection via CLI flag

```bash
./kappanhang -a <radio> --audio-backend rtaudio
./kappanhang -a <radio> --audio-backend pulseaudio
```

### 2. Auto-detection

Try RtAudio first, fall back to PulseAudio on failure.

### 3. Configurable buffer size

```bash
./kappanhang -a <radio> --audio-buffer 256
```

### 4. Audio device enumeration

```bash
./kappanhang --list-audio-devices
```

## License

Same as kappanhang (check LICENSE file).

## Author

RtAudio integration: Roeland Jago Douma (PA3MET)  
Based on kappanhang by HA2NON and ES1AKOS

## References

- RtAudio: https://github.com/thestk/rtaudio
- ICOM CI-V protocol: IC-7850/7851 manual
- kappanhang: https://github.com/nonoo/kappanhang
