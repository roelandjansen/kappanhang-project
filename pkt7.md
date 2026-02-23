# pkt7.c — Code Analysis

## Overview

`pkt7.c` implements the **ping / latency measurement** layer of the ICOM network protocol. It runs independently of `pkt0` — it has its own sequence numbers, bypasses pkt0 tracking entirely, and serves two purposes:

- **Keepalive ping** — periodic 21-byte packets sent to the radio; replies update RTT latency
- **Session timeout watchdog** — if the radio stops replying, log a timeout error

Pkt7 is attached to `stream_common_t` instances and runs on all streams (control and audio at minimum).

---

## Packet Format (21 bytes)

All pkt7 packets are exactly 21 bytes.

| Offset | Content |
|---|---|
| 0 | `0x15` |
| 1–5 | `00 00 00 07 00` |
| 6–7 | Sequence number (LE) — pkt7's own outer seq, NOT pkt0's |
| 8–11 | Local SID (BE) |
| 12–15 | Remote SID (BE) |
| 16 | Reply flag: `0x00` = request, `0x01` = reply |
| 17–20 | Reply ID (4 bytes) |

**Detection:** `pkt7_is_pkt7()` checks `len == 21` and `data[1..5] == 00 00 00 07 00`.

---

## Reply ID Generation

When sending a new ping (not a reply), the reply ID is constructed as:

| Byte | Value |
|---|---|
| `[0]` | 1 random byte from `/dev/urandom` (fallback: `rand()`) |
| `[1]` | `inner_send_seq & 0xff` |
| `[2]` | `(inner_send_seq >> 8) & 0xff` |
| `[3]` | `0x06` (fixed) |

`inner_send_seq` starts at `0x8304` and increments with each ping sent. The outer `send_seq` (bytes 6–7) increments separately per packet.

When **replying** to a radio ping, the same 4-byte reply ID from the incoming packet is echoed back verbatim, with `reply_flag = 0x01`.

---

## Two Directions

### Radio pings us (`data[16] == 0x00`)

The radio sends a pkt7 request. We reply immediately via `pkt7_send_reply()`, echoing the radio's reply ID and sequence number. This happens regardless of whether the periodic thread is running.

### We ping the radio (`data[16] == 0x01`)

The radio replied to one of our pings. We:
1. Reset `timeout_at` to `now + PKT7_TIMEOUT_DURATION_MS/1000`
2. If this is the **control stream**, compute RTT and update the rolling average latency:
   ```
   latency_ms = (latency_ms + rtt_ms) / 2   // if already have a sample
   latency_ms = rtt_ms                        // first sample
   ```
3. Report to `status_log` and update the global `g_control_stream_latency_ms`

RTT latency is only tracked on the **control stream** — audio stream pkt7 pings don't contribute to the latency metric.

---

## Periodic Send Loop (`pkt7_loop`)

Simple timer loop — no adaptive interval like pkt0:

```
while running:
    wait for: cond signal OR PKT7_SEND_INTERVAL_MS timeout

    if check_ping_timeout AND timeout_at != 0 AND now >= timeout_at:
        log error "ping timeout"
        timeout_at = 0

    if ETIMEDOUT:
        send pkt7 ping
```

The `check_ping_timeout` flag controls whether timeout detection is active. Looking at the call sites:
- **Control stream**: called with `check_ping_timeout = false` (from `stream_common`)
- **Audio stream**: called with `check_ping_timeout = false`

So timeout logging is currently disabled everywhere — `timeout_at` is set but the check is gated on a flag that's always false at the call sites. This may be intentional while the code is stabilizing.

---

## Why pkt7 Bypasses pkt0

Pkt0's `pkt0_send_tracked_packet()` overwrites bytes `[6][7]` with its own sequence number. Pkt7 manages its own sequence number at `[6][7]` independently. If pkt7 went through pkt0:
- Its sequence numbers would be corrupted
- It would consume pkt0 sequence numbers
- It could end up in the retransmit buffer unnecessarily

So all pkt7 sends use `stream_common_send_raw()` directly.

---

## State Fields

| Field | Purpose |
|---|---|
| `send_seq` | Outer pkt7 sequence number (set at start, increments per send) |
| `inner_send_seq` | Used to build reply ID bytes [1][2]; starts at `0x8304` |
| `last_send_at` | Timestamp of last outgoing ping (for RTT calculation) |
| `latency_ms` | Rolling average RTT in milliseconds |
| `timeout_at` | Deadline for radio reply; 0 = not waiting |
| `check_ping_timeout` | Whether to enforce timeout watchdog |

---

## Lifecycle

```
pkt7_init()
    └── memset, mutex_init, cond_init

pkt7_start_periodic_send(pkt, sc, first_seq_no, check_ping_timeout)
    ├── send_seq = first_seq_no
    ├── inner_send_seq = 0x8304
    ├── check_ping_timeout = (param)
    └── pthread_create(pkt7_loop)

pkt7_stop_periodic_send()
    ├── stop_requested = true
    ├── pthread_cond_signal
    └── pthread_join
```

No explicit `pkt7_deinit()` — `pkt7_stop_periodic_send()` is the teardown entry point; mutex/cond cleanup is handled by the owning `stream_common`.

---

## Global

```c
uint32_t g_control_stream_latency_ms = 0;
```

Exported global — the last computed RTT to the radio on the control stream. Used by `status_log` for display. Updated on every pkt7 reply received on the control stream.

---

## Notes for CI-V Development

- **Pkt7 is transparent to CI-V** — the serial/CI-V stream will have its own `stream_common` instance, and pkt7 will attach to it the same way it does to audio. No changes needed here for CI-V.
- **Timeout watchdog is currently a no-op** — `check_ping_timeout` is always `false` at current call sites. If CI-V session reliability becomes important, enabling this on the control stream would give early warning of a dying session.
- **Latency metric is control-stream only** — if per-stream latency is ever wanted, the `strcmp(sc->name, "control")` gate in `pkt7_handle` would need to be generalized.
