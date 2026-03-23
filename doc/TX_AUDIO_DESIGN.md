# TX Audio Path Design

## Overview

This document describes the architecture for transmit (TX) audio in kappanhang. The goal is to capture local microphone audio, encode it, and send it to the radio via the RS-BA1 protocol when PTT is active.

## Current State

### RX Audio Path (working)

```
Radio → UDP packets (24-byte header + PCM) → audio_stream_handle_audio_packet()
     → audio_queue_play() → PulseAudio/RtAudio → speakers
```

- Packets arrive at 20ms intervals (48kHz, 1920 samples = 40ms audio per pair)
- Two packet types per frame:
  - Part 1: magic `0x6c05`, 1364 bytes PCM
  - Part 2: magic `0x4402`, 556 bytes PCM
- Audio is raw 16-bit signed PCM, mono, 48kHz
- No Opus encoding — RS-BA1 uses uncompressed PCM

### TX Path (current)

- `audio_stream_loop()` already sends silent audio every 20ms via `audio_stream_send_part1/2()`
- This keeps the audio stream alive (required by protocol)
- PTT toggle via `civ_control_set_ptt()` works
- Missing: actual microphone capture and substitution for silent buffers

## Proposed Architecture

### Components

```
┌─────────────────────────────────────────────────────────────────────────┐
│                           audio_stream.c                                │
├─────────────────────────────────────────────────────────────────────────┤
│                                                                         │
│  ┌──────────────┐    ┌──────────────┐    ┌──────────────────────────┐  │
│  │ Mic capture  │───▶│ Ring buffer  │───▶│ audio_stream_loop()      │  │
│  │ (RtAudio in) │    │ (TX)         │    │ - reads 1920 samples     │  │
│  └──────────────┘    └──────────────┘    │ - splits part1/part2     │  │
│                                          │ - sends via UDP          │  │
│                                          └──────────────────────────┘  │
│                                                                         │
│  State: tx_active (bool)                                                │
│  - false: send silent audio (current behavior)                          │
│  - true:  send captured mic audio                                       │
│                                                                         │
└─────────────────────────────────────────────────────────────────────────┘
```

### State Machine

```
                    ┌─────────────────┐
                    │   IDLE (RX)     │
                    │ tx_active=false │
                    └────────┬────────┘
                             │ spacebar pressed
                             ▼
              ┌──────────────────────────────┐
              │ 1. civ_control_set_ptt(true) │
              │ 2. start mic capture         │
              │ 3. tx_active = true          │
              └──────────────┬───────────────┘
                             │
                             ▼
                    ┌─────────────────┐
                    │   TX ACTIVE     │
                    │ tx_active=true  │◀────┐
                    └────────┬────────┘     │
                             │              │ audio_stream_loop()
                             │              │ reads mic → sends
                             └──────────────┘
                             │ spacebar pressed
                             ▼
              ┌───────────────────────────────┐
              │ 1. tx_active = false          │
              │ 2. stop mic capture           │
              │ 3. civ_control_set_ptt(false) │
              └───────────────────────────────┘
                             │
                             ▼
                    ┌─────────────────┐
                    │   IDLE (RX)     │
                    └─────────────────┘
```

### Data Flow Details

#### Frame Timing

- RS-BA1 expects audio packets every 20ms
- Each 20ms cycle sends TWO packets (part1 + part2)
- Total: 1920 samples per 40ms = 48000 Hz

#### Ring Buffer

```c
#define TX_RING_SIZE  (1920 * 4)   // ~80ms buffer (4 frames)

typedef struct {
    int16_t  buffer[TX_RING_SIZE];
    size_t   write_pos;
    size_t   read_pos;
    size_t   count;
    pthread_mutex_t mutex;
} tx_ring_t;
```

- Mic callback writes samples
- `audio_stream_loop()` reads 1920 samples per 40ms cycle
- If buffer underrun: pad with silence (don't skip packets)

#### Packet Assembly

Reuse existing `audio_stream_send_part1/2()` — just change the PCM source:

```c
// In audio_stream_loop():
if (tx_active && tx_ring_read(samples, 1920)) {
    // Split into part1 (682 samples) and part2 (278 samples)
    // Note: 1364 bytes / 2 = 682 samples, 556 bytes / 2 = 278 samples
    audio_stream_send_part1(s, (uint8_t*)samples, AUDIO_PART1_PCM_SIZE);
    audio_stream_send_part2(s, (uint8_t*)(samples + 682), AUDIO_PART2_PCM_SIZE);
} else {
    // Send silence (current behavior)
    audio_stream_send_part1(s, silent_audio_part1, sizeof(silent_audio_part1));
    audio_stream_send_part2(s, silent_audio_part2, sizeof(silent_audio_part2));
}
```

## Implementation Plan

### Phase 1: TX Ring Buffer

Add to `audio_stream.h`:
- `tx_ring_t` structure
- `tx_ring_init()`, `tx_ring_write()`, `tx_ring_read()`

### Phase 2: Mic Capture (RtAudio)

Add to `audio_rtaudio.cpp`:
- Input stream alongside output stream (duplex or separate)
- Callback writes to TX ring buffer
- `audio_rtaudio_start_capture()`, `audio_rtaudio_stop_capture()`

### Phase 3: Integration

Modify `audio_stream_toggle_recording()`:
```c
void audio_stream_toggle_recording(void) {
    bool new_state = !g_civ_control.ptt;
    
    if (new_state) {
        // Starting TX
        audio_rtaudio_start_capture(&g_rtaudio);
        g_audio_stream.tx_active = true;
        civ_control_set_ptt(true);
        log_print("TX: PTT ON");
    } else {
        // Ending TX
        g_audio_stream.tx_active = false;
        civ_control_set_ptt(false);
        audio_rtaudio_stop_capture(&g_rtaudio);
        log_print("TX: PTT OFF");
    }
}
```

Modify `audio_stream_loop()`:
- Check `tx_active` flag
- Read from TX ring buffer instead of using silent buffers

### Phase 4: PulseAudio Backend (optional)

If RtAudio input doesn't work well, add PulseAudio capture as fallback.

## Open Questions

1. **Mic device selection**: Use same device as output, or separate `--mic-device` arg?
2. **VOX**: Implement voice-activated TX? (probably not for v1)
3. ~~**TX monitor**: Play captured audio locally during TX? (sidetone)~~ **Resolved**: `--moni` flag controls this. Default: speaker muted during TX. With `--moni`: speaker stays active (MONI mode).
4. **Gain control**: Add `--tx-gain` argument for mic level?

## Testing

1. Verify silent TX still works (no regression)
2. PTT toggles correctly with mic capture start/stop
3. Audio reaches radio (use another receiver to monitor)
4. No clicks/pops at TX start/end
5. Timing: verify 20ms packet rate maintained
6. Buffer underrun handling: verify silence padding works

## Files to Modify

| File | Changes |
|------|---------|
| `audio_stream.h` | Add `tx_ring_t`, `tx_active` flag |
| `audio_stream.c` | Modify loop to use TX ring, update toggle function |
| `audio_rtaudio.h` | Add capture functions |
| `audio_rtaudio.cpp` | Implement mic capture |
| `args.c` / `args.h` | (optional) Add `--mic-device`, `--tx-gain` |
