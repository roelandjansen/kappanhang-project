# audio_stream.c — Code Analysis

## Overview

`audio_stream.c` implements the **receive-side audio path** for kappanhang: it receives UDP audio packets from the ICOM radio, plays them via PulseAudio, and simultaneously sends a continuous stream of **silent audio packets** back to the radio to keep the connection alive.

Port: **UDP 50003**

---

## Key Constants

| Constant | Value | Purpose |
|---|---|---|
| `AUDIO_STREAM_PORT` | 50003 | UDP port for audio stream |
| `AUDIO_SAMPLE_RATE` | 48000 Hz | Fixed sample rate |
| `AUDIO_CHANNELS` | 1 | Mono |
| `AUDIO_SAMPLE_BYTES` | 2 | 16-bit PCM (S16LE) |
| `AUDIO_RX_SEQ_BUF_LENGTH_MS` | 100 ms | Defined but currently unused |
| `TX_INTERVAL_US` | 20000 µs | 20 ms TX interval = 50 pkt/s |

---

## Data Flow

### Receive Path (Radio → Speaker)

```
UDP socket (port 50003)
    └── stream_common (read thread)
            └── audio_read_callback()
                    └── audio_stream_handle_audio_packet()
                            └── audio_queue_play()   →   PulseAudio
```

Packets are identified by their first 6 bytes (magic + zero padding):

| Magic bytes | Meaning |
|---|---|
| `6c 05 00 00 00 00` | Audio part 1 (large frame) |
| `44 02 00 00 00 00` | Audio part 2 (small frame) |
| `d8 03 00 00 00 00` | Alternative audio frame |

Minimum packet length check: **580 bytes**. The first 24 bytes are the header; PCM audio starts at byte 24.

> **Note:** Sequence buffering (`rx_seq_buf` / `seqbuf`) is allocated in the struct but **not used** — audio is played immediately on arrival. The comment says "audio gaps are acceptable."

### Transmit Path (Silence → Radio)

The TX loop in `audio_stream_loop()` fires every **20 ms** and sends two silent PCM buffers:

- **Part 1** — `AUDIO_PART1_PCM_SIZE` bytes, header magic `6c 05`
- **Part 2** — `AUDIO_PART2_PCM_SIZE` bytes, header magic `44 02`

This continuous transmission is required by the radio protocol to maintain the audio session.

---

## Packet Format

Both TX packet types share the same 24-byte header structure:

| Offset | Length | Content |
|---|---|---|
| 0–1 | 2 | Magic / packet type (`6c 05` or `44 02`) |
| 2–5 | 4 | Zeros |
| 6–7 | 2 | Sequence number (little-endian) |
| 8–11 | 4 | Local SID (big-endian) |
| 12–15 | 4 | Remote SID (big-endian) |
| 16–17 | 2 | `80 00` (flags) |
| 18–19 | 2 | Previous sequence number (big-endian) |
| 20–21 | 2 | Zeros |
| 22–23 | 2 | PCM payload length (big-endian) |
| 24+ | N | Raw PCM data (S16LE) |

The sequence number is **shared** between part1 and part2 sends — each call to `send_part1` or `send_part2` increments `audio_send_seq` by 1.

---

## PulseAudio Integration

Initialization (`audio_init_if_needed`) tries the requested device name first and falls back to the PulseAudio default if that fails. The stream is created with:

- Format: `PA_SAMPLE_S16LE`
- Rate: 48000 Hz
- Channels: 1 (mono)
- Direction: `PA_STREAM_PLAYBACK`

Writes are blocking (`pa_simple_write`). On deinit, the stream is drained before freeing (`pa_simple_drain`).

---

## Threading Model

| Thread | Role |
|---|---|
| `stream_common` read thread | Receives UDP packets, fires `audio_read_callback` |
| `audio_stream_loop` thread | Sends silent TX packets every 20 ms |

Shared state (`timeout_at`) is protected by `s->mutex`. The `s->cond` condition variable exists but is not currently used for wakeup — the TX loop sleeps with `usleep(5000)` (5 ms) and polls the clock.

---

## Timeout Handling

- On each received audio packet, `timeout_at` is reset to `now + AUDIO_TIMEOUT_DURATION_MS/1000`.
- The TX loop checks this and logs an error if the timeout fires.
- After timeout, `timeout_at` is set to 0 (no further action — no reconnect logic here).

---

## Lifecycle

```
audio_stream_init(device_name)
    └── audio_stream_init_internal()
            ├── stream_common_init()        // set up UDP socket
            ├── audio_init_if_needed()      // open PulseAudio
            ├── stream_common_start()       // start read thread
            ├── pkt7_start_periodic_send()  // keepalive pkt7
            └── pthread_create(audio_stream_loop)

audio_stream_deinit()
    └── audio_stream_deinit_internal()
            ├── signal stop → join thread
            ├── audio_cleanup()             // drain + free PA stream
            ├── stream_common_deinit()
            └── seq_buf_destroy() if allocated
```

The global instance `g_audio_stream` is used — only one audio stream at a time.

---

## Current Limitations / Notes for Development

- **`rx_seq_buf` is allocated in the struct but never initialized or used.** If jitter buffering or reordering becomes important, this is the hook for it.
- **`s->cond` is unused.** The TX loop polls with `usleep` instead of using a condition variable for precise timing — fine for now but could be tightened.
- **No TX audio path yet.** The TX side only sends silence. Microphone capture and encoding will need to be added for full duplex.
- **Timeout doesn't trigger reconnect.** It logs an error and zeros `timeout_at`, but takes no further recovery action.
- **PCM sizes (`AUDIO_PART1_PCM_SIZE`, `AUDIO_PART2_PCM_SIZE`) are defined in `audio_stream.h`** — not visible in this file, worth checking those values to understand frame sizing.
