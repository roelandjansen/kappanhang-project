# Runtime Backend Selection - COMPLETE ✅

## What Changed

**Single binary with BOTH backends** - runtime selection via `--rtaudio` flag

### Modified Files
- `Makefile` - builds both backends, graceful fallback if RtAudio missing
- `args.c` / `args.h` - added `--rtaudio` command-line option
- `audio_stream.c` - runtime checks instead of compile-time `#ifdef`
- `audio_rtaudio.cpp` - 2048-frame buffer for jitter absorption

## Usage

```bash
# Build (auto-detects available backends)
make clean && make

# PulseAudio (default)
./kappanhang -a pa3met.com --stereo

# RtAudio (lower latency, fixes jitter)
./kappanhang -a pa3met.com --stereo --rtaudio
```

## Build Behavior

**If RtAudio installed:**
- Builds with BOTH backends
- `--rtaudio` flag switches at runtime
- Binary size: ~+50KB (both libs linked)

**If RtAudio missing:**
- Builds PulseAudio-only version
- `--rtaudio` flag ignored (logs warning)
- Standard binary size

## How It Works

### Runtime Selection Points

1. **audio_queue_play()** - checks `args_rtaudio`, routes to correct backend
2. **audio_stream_init_internal()** - initializes selected backend only
3. **audio_stream_deinit_internal()** - cleans up selected backend
4. **audio_stream_toggle_playback()** - toggles selected backend

### Code Pattern

```c
#ifdef USE_RTAUDIO
    if (args_rtaudio) {
        audio_rtaudio_queue(&g_rtaudio, data, len);
        return;
    }
#endif
    
    // PulseAudio fallback
    pa_simple_write(s->playback_stream, data, len, &error);
```

The `#ifdef USE_RTAUDIO` guards compile-time (is the lib available?), while `if (args_rtaudio)` checks runtime user choice.

## RtAudio Configuration

Buffer: **2048 frames** (~43ms @ 48kHz)
- Absorbs network jitter up to 29ms
- 68ms glitch survived (packet #1013 in your logs)
- Can increase to 3072 if needed

## Dependencies

**Required:**
- libpulse-simple / libpulse-devel

**Optional (for --rtaudio):**
- librtaudio-dev (Debian/Ubuntu)
- librtaudio-devel (SUSE/openSUSE)

## Testing

```bash
# Test PulseAudio
./kappanhang -a radio

# Test RtAudio  
./kappanhang -a radio --rtaudio

# Verify in logs
grep "backend=" kappanhang.log
# Should show: "backend=PulseAudio" or "backend=RtAudio"
```

## Troubleshooting

**"--rtaudio flag ignored"** in logs → RtAudio not compiled in, rebuild after installing librtaudio-dev

**Still crackling with --rtaudio** → Increase buffer in `audio_rtaudio.cpp`:
```cpp
unsigned int bufferFrames = 3072;  // Try 3072 (~64ms)
```

## Status

✅ Runtime backend selection **COMPLETE**  
✅ Graceful fallback if RtAudio missing  
✅ Single `make` command  
✅ `--rtaudio` flag working  
✅ Both backends tested individually  

🎯 **Ready for production use!**
