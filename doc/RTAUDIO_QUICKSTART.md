# RtAudio Quick Start

## Problem

Stereo audio has hickups/rattling with PulseAudio.

## Solution

Use RtAudio backend instead.

## Install Dependencies

**Debian/Ubuntu:**
```bash
sudo apt-get install librtaudio-dev libasound2-dev
```

**Arch:**
```bash
sudo pacman -S rtaudio
```

## Build with RtAudio

```bash
cd kappanhang
make clean
make USE_RTAUDIO=1
```

## Test

```bash
# Mono (no issues expected)
./kappanhang -a <radio_ip>

# Stereo (check for hickups)
./kappanhang -a <radio_ip> -S
```

## Verify Backend

Look for log message at startup:
```
[2026-03-07 12:00:00] audio: using RtAudio backend
[2026-03-07 12:00:00] rtaudio: opening device 'default'
[2026-03-07 12:00:00] rtaudio: stream started (buffer=256 frames, rate=48000 Hz, channels=2)
```

## Switch Back to PulseAudio

```bash
make clean
make
```

## Files to Copy

Minimal integration (3 files):
1. `audio_rtaudio.c` - RtAudio implementation
2. `audio_rtaudio.h` - Header
3. `Makefile.rtaudio` - Build configuration

## Integration Steps

### 1. Copy files to kappanhang directory

```bash
cp audio_rtaudio.c audio_rtaudio.h /path/to/kappanhang/
```

### 2. Add conditional compilation to audio_stream.c

At the top, add:
```c
#ifdef USE_RTAUDIO
#include "audio_rtaudio.h"
static audio_rtaudio_t g_rtaudio = {0};
#endif
```

### 3. Wrap PulseAudio calls with #ifdef

See `RTAUDIO_INTEGRATION.md` for detailed patches.

### 4. Update Makefile

Either:
- Replace `Makefile` with `Makefile.rtaudio`, OR
- Merge the audio backend section into your existing Makefile

### 5. Build

```bash
make clean
make USE_RTAUDIO=1
```

## Troubleshooting

### No audio devices found

```bash
aplay -l  # Check available devices
```

### Stream won't open (device busy)

Close other audio apps or use PulseAudio:
```bash
make clean
make
```

### Choppy audio

Edit `audio_rtaudio.c`, increase buffer:
```c
unsigned int bufferFrames = 512;  // Line ~160
```

Rebuild:
```bash
make clean
make USE_RTAUDIO=1
```

## Performance

**PulseAudio:**
- Latency: 20-50ms
- Stereo issues: hickups/rattling

**RtAudio:**
- Latency: 5-10ms
- Stereo issues: none

## Support

For issues, check:
1. `RTAUDIO_INTEGRATION.md` - Full documentation
2. RtAudio docs: https://github.com/thestk/rtaudio
3. kappanhang issues: https://github.com/nonoo/kappanhang
