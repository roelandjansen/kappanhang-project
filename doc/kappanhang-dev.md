# kappanhang — Developer Documentation

## Overview

kappanhang is a C application that connects to ICOM transceivers over a LAN
using the RS-BA1 UDP protocol. It exposes the radio as a virtual serial device
and/or a TCP serial port, plays back received audio, and provides a hotkey
terminal UI backed by CI-V (ICOM serial control bus) commands.

The project was originally written in Go by HA2NON and ES1AKOS; this is the
C conversion. Build target: Linux (GCC, POSIX threads, PulseAudio).

---

## Building

```
make           # builds ./kappanhang
make install   # installs to /usr/local/bin
make dist      # produces kappanhang-project.tar.gz
```

Compiler flags: `-Wall -Wextra -Wformat=2 -Wmissing-prototypes -std=c11
-pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2`

Link flags: `-pthread -lm -lpulse-simple -lpulse`

Dependency tracking is done via `-MMD -MP` (auto-generated `.d` files).

---

## Command-line Reference

```
kappanhang -a <host> [OPTIONS]
```

| Option | Default | Description |
|--------|---------|-------------|
| `-a` / `--address` | required | IP/hostname of the radio |
| `-u` / `--username` | `beer` | RS-BA1 username |
| `-p` / `--password` | `beerbeer` | RS-BA1 password |
| `-c` / `--civ-address` | auto | CI-V hex address of radio |
| `-P` / `--port` | `50001` | UDP base port (control=P, serial=P+1, audio=P+2) |
| `-t` / `--serial-tcp-port` | `4531` | TCP port for serial stream |
| `-s` / `--enable-serial-device` | off | Expose `/dev/pts/N` virtual serial device |
| `-r` / `--rigctld-port` | `4532` | rigctld TCP port |
| `-e` / `--exec` | none | Shell command to run on connect |
| `-o` / `--exec-serial` | socat | Shell command to run when serial device is created; `-` disables |
| `-i` / `--log-interval` | `100` | Status bar refresh interval (ms) |
| `-d` / `--set-data-tx` | off | Enable data mode automatically on TX |
| `-m` / `--model` | auto | Force radio model number (705, 9700, 7851, etc.) |
| `--power-on` | — | Send power-on, then exit |
| `--power-off` | — | Send power-off/standby, then exit |
| `-v` / `--verbose` | off | Debug logging |
| `-q` / `--quiet` | off | Suppress all but fatal errors |

The base port `-P` drives all three UDP channels: control on `P+0`, serial on
`P+1`, audio on `P+2`. This allows multiple radios per host.

---

## Source File Map

| File | Purpose |
|------|---------|
| `main.c` | Entry point, signal handling, retry loop |
| `args.c` / `args.h` | CLI argument parsing (getopt_long) |
| `common.h` | Shared types, error codes, forward declarations |
| `log.c` / `log.h` | Levelled logging (debug / info / error / fatal) |
| `control_stream.c` / `.h` | RS-BA1 control UDP stream, auth, session setup |
| `stream_common.c` / `.h` | Shared UDP socket, read thread, packet queue |
| `serial_stream.c` / `.h` | RS-BA1 serial UDP stream, CI-V framing |
| `audio_stream.c` / `.h` | RS-BA1 audio UDP stream, PulseAudio playback |
| `pkt0.c` / `pkt0.h` | Keepalive/ack packet handler, TX retransmit buffer |
| `pkt7.c` / `pkt7.h` | Ping/latency packet handler |
| `seqbuf.c` / `seqbuf.h` | Sliding-window sequence buffer for reorder/retransmit |
| `civ_control.c` / `.h` | CI-V command encode/decode, radio state machine |
| `hotkeys.c` / `hotkeys.h` | Terminal hotkey dispatcher |
| `keyboard.c` / `keyboard.h` | Raw terminal input (non-blocking, cbreak mode) |
| `status_log.c` / `.h` | Status bar rendering (S-meter, freq, mode, etc.) |
| `serial_port.c` / `.h` | PTY virtual serial device (`/dev/pts/N`) |
| `serial_tcp_server.c` / `.h` | TCP server exposing the serial stream |
| `rigctld.c` / `rigctld.h` | hamlib rigctld-compatible TCP server |
| `cmdrunner.c` / `cmdrunner.h` | Background process launcher (for `-e` / `-o`) |
| `netstat.c` / `netstat.h` | Network statistics (dropped packets, RTT) |
| `utils.c` / `utils.h` | String utilities, `zeroize_string` |
| `doc/HOTKEYS.md` | User-facing hotkey reference |
| `doc/COMPATIBLE_RIGS.md` | Tested rigs and CI-V addresses |

---

## Architecture

### Startup Sequence

```
main()
  parse_args()
  log_init()
  signal handlers (SIGTERM, SIGINT; SIGPIPE ignored)
  status_log_init()
  keyboard_init()
  retry loop:
    run_control_stream()
      control_stream_init()         → UDP connect, RS-BA1 handshake
        serial_stream_init()        → serial UDP socket
        audio_stream_init()         → audio UDP socket
        civ_control_init()          → spawn civ_control_loop thread
      wait on error_cond (1s timedwait loop)
      control_stream_deinit()
  do_cleanup()
```

On fatal errors any subsystem calls `report_error()`, which signals the main
thread via `error_cond`. The main thread then tears down and optionally retries
(up to `RETRY_COUNT = 5`, 1 s between retries). Auth failures and DNS failures
skip retries.

### Thread Model

| Thread | Source | Role |
|--------|--------|------|
| main | `main.c` | CLI, retry loop, cleanup |
| control_read | `stream_common.c` | Reads UDP socket, enqueues packets |
| serial_read | `stream_common.c` | Reads UDP socket, enqueues packets |
| audio_read | `stream_common.c` | Reads UDP socket, enqueues packets |
| control_loop | `control_stream.c` | Dequeues, dispatches control packets |
| pkt0 | `pkt0.c` | Periodic keepalive / ack sending |
| pkt7 | `pkt7.c` | Periodic ping / latency measurement |
| civ_control | `civ_control.c` | 100 ms tick: timeouts, deferred TX, periodic log |
| status_log | `status_log.c` | Periodic status bar refresh |
| keyboard | `keyboard.c` | Non-blocking stdin reader |
| serial_tcp_server | `serial_tcp_server.c` | Accepts TCP clients for serial port |
| rigctld | `rigctld.c` | Accepts rigctld TCP connections |

`g_quit_requested` (`volatile sig_atomic_t`) is the global shutdown flag set
by signal handlers and the `q`/`Q` hotkey. All threads check it periodically.

---

## RS-BA1 Protocol Summary

kappanhang opens three UDP sockets to the radio:

- **Control** (base port): session authentication, CI-V tunnelling.
- **Serial** (base + 1): carries CI-V bytes wrapped in RS-BA1 framing.
- **Audio** (base + 2): carries 16-bit PCM audio frames.

### Session Setup (Control Stream)

1. Send login packet (username, password, random session ID).
2. Receive `0x60` reply — contains device name and controlling-client info.
3. Exchange auth challenge/response (`0x00` / `0xA8` magic bytes).
4. Send "request serial + audio" packet.
5. Wait for serial and audio stream acknowledgements.
6. Start `pkt0` keepalive and `pkt7` ping on all three streams.

### `pkt0` — Keepalive / Ack

Sent at 100 ms intervals when there is traffic; falls back to 1 s idle interval.
Carries TX sequence numbers and ACKs received sequence numbers.
Lost packets are tracked in `tx_seq_buf_t` and retransmitted on request.

### `pkt7` — Ping

Sent every 3 s on each stream. Contains a 16-bit random nonce for matching
replies. RTT is measured and reported to `status_log`. Timeout (3 s with no
reply) triggers `report_error()`.

### Serial Stream Framing

CI-V payloads are wrapped in a 21-byte header before being sent over the serial
UDP stream. The header encodes local/remote session IDs, a serial sequence number
(`send_seq`), and the payload length. `serial_stream_send()` assembles this
frame and calls `pkt0_send_tracked_packet()` so the packet is stored for
possible retransmission.

---

## CI-V Control (`civ_control.c`)

### State (`civ_control_t` — `civ_control.h`)

All radio state lives in the global `g_civ_control`. Key fields:

| Field | Type | Description |
|-------|------|-------------|
| `radio_address` | `uint8_t` | CI-V address (0x00 = not yet discovered) |
| `freq` / `sub_freq` | `uint32_t` | Main / sub VFO frequency in Hz |
| `operating_mode_idx` | `int` | Index into `civ_operating_modes[]` |
| `data_mode` | `int` | 0 = off, 1 = D1, 2 = D2, 3 = D3 |
| `filter_idx` | `int` | Index into `civ_filters[]` |
| `ts_value` / `ts` | `uint8_t` / `uint32_t` | Tuning step index and Hz value |
| `ptt` / `tune` | `bool` | PTT and tuner-enable state |
| `tune_cycling` | `bool` | Tune cycle (0x02) actively running |
| `tune_cycle_pending` | `bool` | Deferred tune-cycle packet scheduled |
| `tune_cycle_after` | `struct timespec` | Monotonic time to fire tune-cycle packet |
| `waiting_freq/mode/data` | `bool` | Startup-query reply flags (suppress log bounce) |
| `power_on_pending` | `bool` | Set after power-on; cleared when freq arrives |
| `power_off_sent` | `bool` | Suppresses audio-timeout error after standby |
| `standby_wait` | `bool` | Radio unreachable (not powered); limits hotkeys |
| `power_cmd` | `int` | `1`=power-on, `-1`=power-off, `0`=none |

`mutex` protects all state written from the decode path (control_loop thread)
and read from the civ_control_loop thread and hotkey thread.

### Address Auto-Detection

On first received CI-V packet, `civ_control_decode()` reads `data[3]` (the
source address) and stores it as `radio_address` if the user did not specify
`-c`. After detection, `civ_control_query_state()` is called to fetch freq,
mode, filter, PTT, data mode, tuning step, NR, NB, and split.

### `send_cmd()` Rate Limiter

A static 100 ms rate limit prevents back-to-back CI-V packets from overwhelming
the radio. The `tune_cycle_pending` / `tune_cycle_after` mechanism works around
this: the tuner-enable packet (`0x1C 0x01 0x01`) is sent immediately; the
tune-cycle packet (`0x1C 0x01 0x02`) is deferred 150 ms and fired by the
`civ_control_loop` tick.

### Decode (`civ_control_decode`)

Processes incoming CI-V frames. Key command codes:

| Code | Meaning |
|------|---------|
| `0x00` / `0x03` | VFO frequency (transceive / query reply) |
| `0x01` / `0x04` / `0x06` | Mode and filter |
| `0x0F` | Split mode |
| `0x10` | Tuning step |
| `0x14` | Level settings (RF gain, squelch, NR, TX power) |
| `0x15` | Meter readings (S-meter, SWR, OVF) |
| `0x16` | Function settings (preamp, AGC, NR enable, NB enable) |
| `0x1A` sub `0x06` | Data mode |
| `0x1C` sub `0x00` | PTT |
| `0x1C` sub `0x01` | Tuner / tune-cycle state |
| `0x25` | Extended VFO frequency (IC-9700) |
| `0xFB` | OK ack |

### Band Tables

Three static band tables are compiled in:

- `civ_bands_hf[]` — 160 m – 6 m (default for IC-7610, IC-7851, IC-7300, etc.)
- `civ_bands_vhfuhf[]` — 2 m, 70 cm, 23 cm (IC-9700)
- `civ_bands_705[]` — HF + FM broadcast + airband + VHF/UHF (IC-705)

Selection is automatic from the device name received during session setup, or
overridden with `-m`. The `civ_control_set_device_model()` call is made by
`control_stream` after the device name is known.

### Freq/Mode Debouncing

A 200 ms quiet-period debounce (`g_freqmode_pending`, `flush_freqmode_log`)
prevents log noise when the radio sends freq and mode in quick succession on
connect. The three `waiting_freq / waiting_mode / waiting_data` flags suppress
logging entirely until the initial query replies have all arrived.

### Tuning-Step Probing

The TS table covers indices 0–13 (1 Hz – 100 kHz). After those are confirmed
working, kappanhang probes indices 14–19 (ICOM extended steps up to 1 MHz).
Radios that don't support them reject them silently; the local state is not
updated.

---

## Hotkey System

`keyboard.c` puts the terminal in cbreak/no-echo mode and delivers single
characters to `handle_hotkey()` in `hotkeys.c`.

Arrow keys arrive as 3-byte escape sequences (`ESC [ A/B/C/D`). They are
accumulated in `esc_buf[]` and dispatched via `handle_escape_sequence()`.

The `F <freq> Enter` mode accumulates decimal digits in `freq_buf[]` and
calls `civ_control_set_main_vfo_freq()` on Enter.

In `standby_wait` mode only `P`, `q`/`Q`, and `?` are accepted.

Full hotkey reference: `doc/HOTKEYS.md`.

---

## Status Bar (`status_log.c`)

The status bar is redrawn periodically (controlled by `--log-interval`) on a
single terminal line. It shows:

```
[RTT] [S-meter] [OVF/SWR] [freq] [mode] [filter] [PTT/tune] [pwr] [rfgain]
[sql] [NR] [preamp] [AGC] [split] [TS] [audio mon/rec]
```

Report functions (`status_log_report_*`) are called from `civ_control_decode`
and the stream handlers whenever a value changes. The status bar is mutex-
protected so concurrent updates don't corrupt the display.

---

## Serial Port Exposure

kappanhang can expose the CI-V serial stream via three independent mechanisms,
all active simultaneously if requested:

1. **TCP server** (always enabled, port 4531 by default): connects clients
   like flrig or WSJT-X.
2. **PTY device** (`-s`): creates a `/dev/pts/N` node. The default
   `--exec-serial` command wraps it with `socat` to produce a stable symlink
   (e.g. `/tmp/kappanhang-<device>-pty`).
3. **rigctld** (port 4532 by default): a minimal hamlib-compatible TCP server
   understanding `F` (set freq), `f` (get freq), `M`/`m` (mode), `T`/`t` (PTT).

---

## Power Control Mode

`--power-on` and `--power-off` are single-shot modes:

1. Connect and perform RS-BA1 handshake.
2. Wait for CI-V address auto-detection (or use `-c`).
3. Send the power command (`0x18 0x01` or `0x18 0x00`).
4. For power-on: issue `query_state()` so the radio's post-boot state is
   captured; `main()` waits until `power_cmd_sent` is set then exits.
5. For power-off: flush 300 ms, set `g_quit_requested`, disconnect.

When the radio is in standby (network reachable but CI-V silent), kappanhang
enters `standby_wait` mode: it probes with a broadcast `0x19 0x00` query,
waits for any CI-V reply that reveals the address, then sends the power command.

---

## Error Handling

`report_error(msg, need_wait)` is the single error reporting path for all
subsystem threads. It sets `got_error` and signals `error_cond`; the main
thread wakes, tears down the session, waits (if `need_wait`), and retries.
Only the first error per session is reported (subsequent ones are suppressed).

Error codes defined in `common.h`:

| Code | Value | Meaning |
|------|-------|---------|
| `ERR_OK` | 0 | Success |
| `ERR_GENERIC` | -1 | Generic failure |
| `ERR_AUTH_FAILED` | -2 | Wrong username/password |
| `ERR_NETWORK` | -3 | Network failure |
| `ERR_TIMEOUT` | -4 | No reply within timeout |
| `ERR_INVALID_PARAM` | -5 | Bad argument |
| `ERR_DNS` | -6 | Hostname not resolvable |

`ERR_AUTH_FAILED` and `ERR_DNS` suppress retries and exit immediately.

---

## Known Issues / Pending Work

- **IC-9700 RS-BA1 server hang**: the radio sometimes hangs after a kappanhang
  session and requires a full power cycle. Root cause not yet diagnosed; the
  next step is a packet capture comparing a normal session termination with a
  hanging one (timing / sequence / teardown differences).

---

## Compatible Rigs

See `doc/COMPATIBLE_RIGS.md`. Briefly:

| Rig | CI-V |
|-----|------|
| IC-705 | 0xA4 |
| IC-7610 | 0x98 |
| IC-7760 | 0x8C |
| IC-7851 | 0x8E |
| IC-9700 | 0xA2 |

Any ICOM radio with RS-BA1 network support should work; the CI-V address is
auto-detected by sniffing the source field of the first incoming packet.
