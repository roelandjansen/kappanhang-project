# control_stream.c — Code Analysis

## Overview

`control_stream.c` is the **session manager** for kappanhang. It handles the full ICOM network protocol lifecycle: login, authentication, session negotiation, and then hands off to `audio_stream` and `serial_stream` once the radio accepts the connection.

Port: **UDP 50001** (`CONTROL_STREAM_PORT`)

---

## Responsibilities

- Login and multi-step authentication with the radio
- Session negotiation (requesting serial + audio streams)
- Periodic re-authentication to keep the session alive
- Detecting auth failures and network disconnects
- Triggering `audio_stream_init()` and `rigctld_init()` after successful handshake

---

## Authentication / Session State Machine

The protocol uses a multi-step handshake. The state flags in `control_stream_t` track progress:

| Flag | Meaning |
|---|---|
| `got_auth_id` | Received 6-byte auth token from radio's login response |
| `auth_ok` | Full auth sequence completed |
| `got_a8_reply_id` | Received 16-byte session ID from radio's `0xa8` packet |
| `serial_and_audio_stream_opened` | Audio (and serial) successfully initialized |

### Startup Sequence

```
control_stream_init()
    │
    ├── stream_common_init()            // open UDP socket
    ├── stream_common_start()           // start read thread
    │
    ├── send_pkt_login()                // TX: 128-byte login packet
    │       contains: username, password (encoded), "icom-pc" client ID
    │
    ├── stream_common_expect()          // RX: wait for 96-byte response (0x60)
    │       checks: not \xff\xff\xff\xfe (= auth failed)
    │       extracts: auth_id[6]
    │
    ├── send_pkt_auth(0x02)             // TX: first auth handshake
    ├── send_pkt_auth(0x05)             // TX: second auth handshake
    │       → auth_ok = true
    │
    └── pthread_create(control_stream_loop)
```

After this, the read callback takes over for async packets:

```
Radio sends 0xa8 packet (168 bytes)
    → store a8_reply_id, got_a8_reply_id = true
    → call send_request_serial_and_audio_if_possible()

Radio sends 0x40 packet (64 bytes) with magic 0x05
    → auth_ok = true (re-auth confirmation)
    → call send_request_serial_and_audio_if_possible()

send_request_serial_and_audio_if_possible()
    → fires only when: auth_ok AND got_a8_reply_id AND NOT already opened
    → sends 144-byte stream request packet

Radio sends 0x90 packet (144 bytes) with data[96]==0
    → unsolicited session offer from radio
    → swap SIDs, extract auth_id, send 144-byte reply

Radio sends 0x90 packet (144 bytes) with data[96]==1
    → ack of our stream request
    → call control_stream_init_audio()
```

---

## Packet Reference

### Login Packet — TX (128 bytes)

| Offset | Content |
|---|---|
| 0–1 | `80 00` |
| 6–7 | `01 00` |
| 8–11 | Local SID |
| 12–15 | Remote SID |
| 19–22 | `70 01 00 30` |
| 23–24 | `auth_inner_send_seq` (LE) |
| 26–27 | Random 2-byte auth start ID |
| 28–63 | Zeros |
| 64–79 | Encoded username (16 bytes) |
| 80–95 | Encoded password (16 bytes) |
| 96–102 | `"icom-pc"` client identifier |
| 103–127 | Zeros |

### Auth Packet — TX (64 bytes)

| Offset | Content |
|---|---|
| 0–1 | `40 00` |
| 6–7 | `02 00` |
| 8–11 | Local SID |
| 12–15 | Remote SID |
| 19 | `30` |
| 20 | `01` |
| 21 | **magic byte** (`0x01`=deauth, `0x02`=first auth, `0x05`=auth/reauth) |
| 23–24 | `auth_inner_send_seq` (LE) |
| 26–31 | `auth_id[6]` |
| 32–63 | Zeros |

### Stream Request Packet — TX (144 bytes)

| Offset | Content |
|---|---|
| 0 | `0x90` |
| 8–11 | Local SID |
| 12–15 | Remote SID |
| 19 | `0x80` |
| 20 | `0x01` |
| 21 | `0x03` |
| 23–24 | `auth_inner_send_seq` (LE) |
| 26–31 | `auth_id[6]` |
| 32–47 | `a8_reply_id[16]` |
| 64–70 | `"IC-7851"` (hardcoded radio model) |
| 96–111 | Encoded username |
| 112–113 | `01 01` (channel config) |
| 114–115 | `04 04` (codec config?) |
| 118–119 | Audio sample rate (BE, 48000) |
| 122–123 | Audio sample rate (BE, 48000) |
| 126–127 | `SERIAL_STREAM_PORT` (BE) |
| 130–131 | `AUDIO_STREAM_PORT` (BE) |
| 134–135 | TX seq buf length ms (BE, 100) |
| 136 | `0x01` |

### Incoming Packet Dispatch

| Length | Magic prefix | Action |
|---|---|---|
| 168 | `a8 00 00 00 00 00` | Extract 16-byte `a8_reply_id`, trigger stream request |
| 64 | `40 00 00 00 00 00` | Auth response; magic `0x05` = auth complete |
| 80 | `50 00 00 00 00 00` | Error: `\xff\xff\xff\xff` = auth failed; `\x00\x00\x00` + `data[64]==1` = network error |
| 144 | `90 00 00 00 00 00` | Session negotiation (see state machine above) |

---

## Re-authentication

The `control_stream_loop` thread runs every 100 ms and handles periodic re-auth:

- Every `REAUTH_INTERVAL_SEC` seconds: sends `auth(0x05)` and sets `reauth_timeout`
- If no auth response within `REAUTH_TIMEOUT_SEC`: logs error, clears timeout
- Reauth response (0x40 packet with magic 0x05) resets `reauth_timeout = 0`

This keeps the session alive with the radio while connected.

---

## Audio/Serial Initialization Gate

`send_request_serial_and_audio_if_possible()` enforces that the stream request is only sent **once**, and only when all prerequisites are met:

```c
if (!s->serial_and_audio_stream_opened && s->auth_ok && s->got_a8_reply_id)
```

`control_stream_init_audio()` currently:
- **Skips** `serial_stream_init()` (commented out, marked "for testing")
- Calls `audio_stream_init(dev_name)`
- Calls `run_cmd_runner_start_if_needed()`
- Calls `rigctld_init_if_needed()`

The device name is hardcoded as `"IC-7851"` at the call site — this will need to become configurable.

---

## Threading Model

| Thread | Role |
|---|---|
| `stream_common` read thread | Receives UDP, fires `control_stream_read_callback` |
| `control_stream_loop` thread | Periodic re-auth, timeout watchdog |

The loop thread exits when `deinit_needed = true` and signals completion via `deinit_finished = true`.

---

## Shutdown Sequence

```
control_stream_deinit()
    ├── deinitializing = true           // suppress read callbacks
    ├── serial_and_audio_stream_opened = false
    ├── status_log_stop_periodic_print()
    ├── deinit_needed = true
    ├── pthread_join(loop_thread)
    ├── send_pkt_auth(0x01)             // TX: deauth (if session was established)
    ├── usleep(500ms)                   // give radio time to process
    ├── stream_common_deinit()
    ├── serial_stream_deinit()
    └── audio_stream_deinit()
```

---

## Error Codes

| Code | Meaning |
|---|---|
| `ERR_GENERIC` | Generic failure (init, send, etc.) |
| `ERR_AUTH_FAILED` | Radio rejected credentials |
| `ERR_NETWORK` | Radio sent disconnect signal |

Errors from `control_stream_handle_read()` bubble up to `report_error()`, which handles reconnect logic at a higher level.

---

## Notes for CI-V / Serial Development

- **`serial_stream_init()` is commented out** — the serial stream (CI-V path) is intentionally skipped right now. This is the first thing to re-enable when adding CI-V support.
- **Radio model is hardcoded** as `"IC-7851"` in both the stream request packet and the `control_stream_init_audio()` call. Should come from `args` eventually.
- **`args_enable_serial_device`** flag exists — `serial_cmd_runner_start_if_needed()` is already gated on it, so the args plumbing is partially in place.
- **`rigctld_init_if_needed()`** is called as part of audio init — rigctld is the hamlib daemon interface, so once serial is re-enabled, CI-V data will need to flow through here.
- The `serial_stream_t* serial` member is allocated in `control_stream_create()` but freed without any deinit call — once `serial_stream_init()` is re-enabled, make sure `serial_stream_deinit()` (already called in `control_stream_deinit()`) properly handles it.
