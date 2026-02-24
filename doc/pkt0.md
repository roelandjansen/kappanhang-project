# pkt0.c — Code Analysis

## Overview

`pkt0.c` implements the **reliability layer** of the ICOM network protocol. It sits beneath the audio and control streams and provides:

- A **TX retransmit buffer** so lost packets can be resent on request
- **Keepalive / idle packet** sending to maintain the UDP session
- Handling of **retransmit requests** from the radio (single packet or range)

Pkt0 is not a stream in itself — it's a support module used by `stream_common` to wrap outgoing packets and respond to the radio's reliability requests.

---

## Components

### 1. `tx_seq_buf_t` — Transmit Retransmit Buffer

A fixed-capacity ring buffer that stores recently sent packets so they can be resent if the radio asks. Capacity is set to **100 packets** at init time.

**Structure (parallel arrays, indexed together):**

| Field | Purpose |
|---|---|
| `packets[]` | Heap-allocated copies of raw packet data |
| `packet_lens[]` | Length of each stored packet |
| `seq_nums[]` | Outer sequence number assigned to the packet |
| `added_at[]` | Timestamp when stored (for TTL purging) |

**Key behaviors:**

- `tx_seq_buf_add()` — Writes at `count % capacity` (ring), frees the old slot first. After each add, it sweeps the entire buffer and frees any entry older than **3 seconds** (the TTL).
- `tx_seq_buf_get()` — Linear search by sequence number, returns a heap-allocated copy (caller must free).
- The buffer is **not truly a FIFO ring** — insertion is ring-indexed but lookup is a linear scan over all slots. This is fine at 100-entry capacity.

---

### 2. `pkt0_t` — Pkt0 State

| Field | Purpose |
|---|---|
| `send_seq` | Outer sequence number for next TX packet (starts at 1) |
| `tx_seq_buf` | The retransmit buffer |
| `last_tracked_sent_at` | Timestamp of last non-idle sent packet |
| `interval_reset_requested` | Flag: a real packet was sent, reset idle timer |
| `mutex` / `cond` | Protect state; cond used for precise loop timing |
| `stop_requested` | Signals the loop thread to exit |
| `thread` / `thread_running` | Periodic send thread |

---

## Packet Types

### Idle Packet (16 bytes)

Sent periodically to keep the session alive. No payload beyond the header.

| Offset | Content |
|---|---|
| 0–1 | `10 00` |
| 2–5 | `00 00 00 00` |
| 6–7 | Sequence number (LE) |
| 8–11 | Local SID (BE) |
| 12–15 | Remote SID (BE) |

### Single Retransmit Request (from radio, 16 bytes)

| Offset | Content |
|---|---|
| 0–5 | `10 00 00 00 01 00` |
| 6–7 | Requested sequence number (LE) |

### Range Retransmit Request (from radio, 16 + N*4 bytes)

| Offset | Content |
|---|---|
| 0–5 | `18 00 00 00 01 00` |
| 16+ | Pairs of `[start_seq LE, end_seq LE]`, 4 bytes each |

Multiple ranges can be packed into one packet.

---

## Retransmit Handling

When the radio asks for a missing packet:

1. Look it up in `tx_seq_buf` by sequence number.
2. If found: retransmit via `stream_common_send_raw()` — **sent twice** (redundancy).
3. If not found (expired or never stored): send an idle packet with that sequence number — **also sent twice**.

The double-send is intentional: UDP is lossy and the radio already thinks one copy was lost, so sending twice gives better odds the retransmit gets through.

---

## Periodic Send Loop (`pkt0_loop`)

The loop thread maintains session keepalive with adaptive timing:

```
while running:
    wait for: cond signal OR timeout (interval_ms)

    if interval_reset_requested:
        reset interval to PKT0_DEFAULT_SEND_INTERVAL_MS
        continue (don't send idle yet)

    if timeout:
        send idle packet (tracked)
        if time since last real packet >= PKT0_IDLE_AFTER_MS:
            switch to PKT0_IDLE_SEND_INTERVAL_MS (slower)
        else:
            stay at PKT0_DEFAULT_SEND_INTERVAL_MS (faster)
```

When a real (non-idle) packet is sent via `pkt0_send_tracked_packet()`, it sets `interval_reset_requested = true` and signals the cond — this resets the idle timer so we don't flood idle packets right after real traffic.

The relevant timing constants (defined in `pkt0.h`):

| Constant | Purpose |
|---|---|
| `PKT0_DEFAULT_SEND_INTERVAL_MS` | Idle send rate during active session |
| `PKT0_IDLE_SEND_INTERVAL_MS` | Slower rate after `PKT0_IDLE_AFTER_MS` of no real traffic |
| `PKT0_IDLE_AFTER_MS` | Threshold to switch to slow idle rate |

---

## Tracked vs Raw Sends

Two send paths exist:

**`pkt0_send_tracked_packet()`** — for real outgoing data:
- Assigns the next outer sequence number into bytes 6–7 of the packet
- Stores in `tx_seq_buf` for potential retransmit
- Sends via `stream_common_send_raw()` (not `stream_common_send()`, to avoid re-entering pkt0)
- Increments `send_seq`
- Signals the loop thread to reset its idle timer

**`stream_common_send_raw()`** — for retransmit responses and untracked idles:
- Bypasses pkt0 entirely, goes straight to UDP
- Used to avoid infinite loops (retransmit → track → retransmit...)

---

## Lifecycle

```
pkt0_init()
    ├── memset to zero
    ├── send_seq = 1
    ├── pthread_mutex_init / cond_init
    └── tx_seq_buf_init(capacity=100)

pkt0_start_periodic_send()
    └── pthread_create(pkt0_loop)

pkt0_stop_periodic_send()
    ├── stop_requested = true
    ├── pthread_cond_signal   // wake loop immediately
    └── pthread_join

pkt0_deinit()
    ├── pkt0_stop_periodic_send()
    ├── tx_seq_buf_deinit()   // frees all stored packets
    ├── pthread_mutex_destroy
    └── pthread_cond_destroy
```

---

## Notes for CI-V Development

- **CI-V data (serial stream) will be wrapped as tracked packets** — any data going to the radio over the serial/CI-V path will go through `pkt0_send_tracked_packet()` so the radio can request retransmits if needed. This is important for reliability of rig control commands.
- **The retransmit buffer TTL is 3 seconds** — CI-V commands that haven't been ACKed within that window can't be retransmitted. For slow CI-V operations this should be fine.
- **`tx_seq_buf_get()` is a linear search** — at capacity 100 this is negligible, but worth noting if capacity is ever increased significantly.
- **The `(void)sc` in `pkt0_init()`** — `stream_common_t*` is passed but unused; probably a placeholder for future per-stream config.
