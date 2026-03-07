# kappanhang Source Tree Analysis

## Overview

kappanhang is a C application that connects to ICOM transceivers over LAN using the RS-BA1 UDP protocol. It exposes the radio as a virtual serial device and/or TCP serial port, plays back received audio, and provides a hotkey terminal UI backed by CI-V (ICOM serial control bus) commands.

Originally written in Go by HA2NON and ES1AKOS. This is the C conversion.

**Build target**: Linux (GCC, POSIX threads, PulseAudio)

## Project Statistics

- **Total source files**: 19 C files, 24 header files
- **Total lines of code**: 8570 LOC
- **Largest file**: civ_control.c (1799 LOC)
- **Build system**: GNU Make with automatic dependency generation
- **Dependencies**: pthread, PulseAudio (libpulse-simple, libpulse), math library

## Directory Structure

```
kappanhang/
├── *.c                    # Source files (19 files)
├── *.h                    # Header files (24 files)
├── doc/                   # Documentation
│   ├── COMPATIBLE_RIGS.md
│   ├── HOTKEYS.md
│   └── kappanhang-dev.md
├── Makefile              # Build configuration
└── LICENSE               # License file
```

## File Inventory by Size

### Core Files (>500 LOC)
- `civ_control.c` (1799) - CI-V protocol implementation and radio control
- `status_log.c` (728) - Status display and logging
- `control_stream.c` (488) - RS-BA1 control stream handler
- `stream_common.c` (463) - Base network stream implementation

### Medium Files (200-500 LOC)
- `audio_stream.c` (393) - Audio RX/TX streaming
- `seqbuf.c` (371) - Sequence buffer for reliable UDP
- `serial_tcp_server.c` (332) - TCP serial port server
- `rigctld.c` (331) - Hamlib rigctld emulation
- `pkt0.c` (302) - Packet type 0 handler
- `cmdrunner.c` (294) - External command runner
- `civ_control.h` (284) - CI-V control header
- `serial_port.c` (274) - Virtual serial device
- `hotkeys.c` (256) - Hotkey input and dispatch
- `serial_stream.c` (254) - Serial stream handler
- `main.c` (226) - Entry point and retry loop
- `args.c` (216) - Command-line parsing

### Small Files (<200 LOC)
- `pkt7.c` (173) - Packet type 7 handler
- `log.c` (171) - Logging subsystem
- `keyboard.c` (112) - Terminal keyboard
- `netstat.c` (109) - Network statistics
- `utils.c` (82) - Utility functions
- Plus 17 header files

## Architecture

### Layered Design

```
┌──────────────────────────────────────────────────────────┐
│  UI Layer (Terminal)                                      │
│  - keyboard.c: Raw terminal input                         │
│  - hotkeys.c: Hotkey dispatch                             │
│  - status_log.c: Status display and logging               │
└──────────────────────────────────────────────────────────┘
                           ↓
┌──────────────────────────────────────────────────────────┐
│  Control Layer                                            │
│  - civ_control.c: CI-V protocol, radio state management   │
│  - args.c: Command-line argument parsing                  │
│  - cmdrunner.c: External command execution                │
└──────────────────────────────────────────────────────────┘
                           ↓
┌──────────────────────────────────────────────────────────┐
│  Stream Layer                                             │
│  - control_stream.c: RS-BA1 control stream                │
│  - serial_stream.c: CI-V serial stream                    │
│  - audio_stream.c: Audio RX/TX stream                     │
│  - stream_common.c: Base UDP stream implementation        │
└──────────────────────────────────────────────────────────┘
                           ↓
┌──────────────────────────────────────────────────────────┐
│  Protocol Layer                                           │
│  - pkt0.c/pkt7.c: RS-BA1 packet framing                   │
│  - seqbuf.c: Reliable UDP sequence tracking               │
└──────────────────────────────────────────────────────────┘
                           ↓
┌──────────────────────────────────────────────────────────┐
│  Export Layer                                             │
│  - serial_port.c: Virtual serial device (/dev/pts/N)      │
│  - serial_tcp_server.c: TCP serial port (4531)            │
│  - rigctld.c: Hamlib rigctld emulation (4532)             │
└──────────────────────────────────────────────────────────┘
```

### Threading Model

- **Main thread**: Connection retry loop, signal handling
- **Control stream read thread**: Receives packets from RS-BA1 control port
- **Serial stream read thread**: Receives CI-V packets
- **Audio stream read thread**: Receives audio packets
- **CIV control thread**: Processes CI-V commands and responses
- **Keyboard thread**: Non-blocking terminal input
- **Status log thread**: Periodic status display updates
- **Rigctld thread**: TCP server for hamlib
- **Serial TCP thread**: TCP server for serial port emulation

All threads coordinate via mutexes and condition variables.

### UDP Port Allocation

Base port (default 50001, configurable via `-P`):
- `base + 0`: Control stream (login, auth, keepalive)
- `base + 1`: Serial stream (CI-V packets)
- `base + 2`: Audio stream (RX/TX audio)

## Core Component Details

### main.c (226 LOC)

Entry point and connection management.

**Key responsibilities**:
- Parse command-line arguments via `args.c`
- Setup signal handlers (SIGINT, SIGTERM, SIGPIPE)
- Initialize subsystems (logging, status display, keyboard)
- Connection retry loop (5 attempts, 1s between retries)
- Error handling and cleanup coordination
- Power command mode (--power-on / --power-off)

**Key globals**:
- `g_control_stream`: Main control stream instance
- `g_quit_requested`: Atomic flag for clean shutdown
- `got_signal`, `got_error`, `require_wait`: Thread coordination

**Exit codes**:
- `0` (ERR_OK): Normal exit
- `1`: Connection failure or auth error
- `-6` (ERR_DNS): DNS resolution failure

**Flow**:
1. Parse args
2. Setup signals
3. Init status_log, keyboard
4. Retry loop (max 5 attempts):
   - Call `run_control_stream()`
   - Handle errors (auth, DNS, network)
   - Wait between retries
5. Cleanup and exit

### control_stream.c (488 LOC)

RS-BA1 control stream handler.

**Key responsibilities**:
- UDP socket management (base port + 0)
- Login/authentication handshake
- Session management (SID exchange, keepalive)
- Packet framing via `pkt0`/`pkt7`
- Open serial and audio sub-streams
- Periodic re-authentication (60s interval)

**State machine**:
1. Send login packet (type 0x03)
2. Wait for auth ID (type 0x04)
3. Send auth packet with credentials
4. Wait for auth OK
5. Request serial + audio streams (type 0x06)
6. Enter run loop (idle packets, re-auth timer)

**Key fields**:
- `auth_inner_send_seq`: Authentication packet sequence
- `auth_id[6]`: Session authentication token
- `device_name[32]`: Radio model name (e.g., "IC-7851")
- `serial_and_audio_stream_opened`: Sub-streams ready flag

### civ_control.c / civ_control.h (1799 + 284 LOC)

CI-V protocol implementation and radio state management. This is the largest and most complex file in the project.

**Key responsibilities**:
- CI-V command encoding/decoding
- Radio state tracking (freq, mode, filter, PTT, tune, etc.)
- Auto-detection of CI-V address (sniffed from incoming packets)
- Command dispatch for hotkeys
- Query state machine (startup and periodic)
- Antenna tuner control
- PTT/tune timeout handling
- Sub receiver support (IC-7610/7851/7760)
- Dual watch and tracking modes

**State structure (`civ_control_t`)**:

VFO state:
- `radio_address`: Auto-detected CI-V address (0x00 = not yet detected)
- `freq`, `sub_freq`: Main/sub VFO frequencies
- `band_idx`: Current band index
- `vfo_b_active`: VFO A vs B
- `split_mode`: Off / On / Dup- / Dup+
- `dualwatch`: Sub receiver on/off
- `sub_active`: Focus on main (D0) or sub (D1)
- `tracking`: Sub follows main with fixed offset
- `tracking_offset`: Frequency delta when tracking enabled

Mode/filter:
- `operating_mode_idx`: Current mode (LSB, USB, CW, etc.)
- `data_mode`: 0=off, 1=D1, 2=D2, 3=D3
- `filter_idx`: FIL1/FIL2/FIL3
- `sub_mode_idx`, `sub_data_mode`, `sub_filter_idx`: Sub receiver

Tuning:
- `ts_value`, `ts`: Tuning step (0-13, Hz value)

PTT/tune:
- `ptt`, `tune`: Current state
- `ptt_timeout_at`, `tune_timeout_at`: Safety timeouts
- `tune_cycling`: Auto-tune cycle (0x02) in progress
- `tune_log_next_reply`: Force log on next tune reply
- `tune_cycle_pending`: Deferred tune-cycle flag (150ms delay)
- `tune_cycle_after`: Monotonic timestamp for deferred command

RF controls:
- `pwr_percent`: TX power
- `rf_gain_percent`: RF gain
- `sql_percent`: Squelch
- `nr_enabled`, `nb_enabled`: Noise reduction/blanker
- `preamp`, `agc`: Preamp level, AGC mode

Synchronization flags:
- `waiting_freq`, `waiting_mode`, `waiting_data`: Query coordination
- `waiting_sub_freq`, `waiting_sub_mode`: Sub receiver queries
- `power_on_pending`: Set after power-on, cleared when freq known
- `power_off_sent`: Suppress audio timeout error after power-off
- `standby_wait`: Radio not powered on (only P/q/? accepted)

Power command:
- `power_cmd`: 1=power-on, -1=power-off, 0=none (CLI mode)
- `power_cmd_sent`: Flag for main() to know when to exit

**CI-V commands** (partial list):
- `0x00`: Set frequency
- `0x01`: Select mode
- `0x03`: Read frequency
- `0x04`: Read mode
- `0x06`: Operating mode (sub-command)
- `0x07`: Select VFO / sub-receiver
- `0x0E`: Tuning step
- `0x10`: PTT on/off
- `0x14`: Transmit power
- `0x15`: S-meter / SWR
- `0x16`: Squelch
- `0x18`: Power on/off
- `0x1A`: Sub-command dispatch (filter, AGC, NR, NB, preamp, etc.)
- `0x1C`: PTT/tune status

**Auto-tune fix** (recent):

The `T` hotkey (auto-tune cycle) was broken because the 100ms rate limiter in `send_cmd()` was silently dropping the second CI-V packet (tune-cycle 0x02) when it arrived too quickly after the first (tune on 0x01).

**Fix**: Deferred command pattern:
1. `T` hotkey sets `tune_cycle_pending = true`
2. Control loop checks flag every tick
3. After 150ms (> rate limiter window), sends tune-cycle command
4. Clears flag

This ensures the two packets never collide with the rate limiter.

### hotkeys.c (256 LOC)

Hotkey input and dispatch.

**Key responsibilities**:
- Receive keyboard input from `keyboard.c`
- Escape sequence accumulation (arrow keys: ESC [ A/B/C/D)
- Frequency command mode (`F <digits> Enter`)
- Hotkey dispatch to `civ_control_*()` functions
- Standby mode filtering (only P/q/? active when radio off)

**Escape sequence handling**:
- Buffer: `esc_buf[4]`, `esc_len`
- Accumulate ESC [ X sequences
- Timeout/reset on invalid sequences
- **Recent fix**: Buffer lockup on non-`[` after ESC — now resets immediately

**Frequency command mode**:
- Activated by `F` key
- Accumulate digits in `freq_buf[16]`
- Backspace support (0x7F, 0x08)
- `F ?` → Show current frequency
- `F <freq> Enter` → Set frequency via `civ_control_set_main_vfo_freq()`
- ESC → Cancel

**Hotkey map** (highlights):
- `?`: Show help
- `q/Q`: Quit
- `P`: Power on (wake from standby)
- `X`: Power off (send to standby)
- `l`: Toggle audio playback
- `Space`: Toggle TX recording (stub)
- `t`: Toggle tuner on/off
- `T`: Start auto-tune cycle
- `m/n`: Mode next/prev
- `f`: Cycle filter (FIL1/FIL2/FIL3)
- `D`: Cycle data mode (off/D1/D2/D3)
- `→/←`, `]/[`: Frequency +/- by tuning step
- `↑/↓`, `b/v`: Band next/prev
- `}/`{`: Tuning step next/prev
- `>/`<`: Frequency +/- 1 MHz
- `p`: Toggle preamp
- `a`: Toggle AGC
- `o`: Toggle VFO A/B
- `s`: Toggle split
- `+/-`: TX power +/-
- `0-9)`: TX power 0-100% (steps of 10%)
- `'/;`: RF gain +/-
- `!@#$%^&*(`: RF gain 10-90%
- `"/:`: Squelch +/-
- `r`, `/`: Toggle NR
- `N`: Toggle NB
- `w`: Toggle dual watch
- `x`: Toggle focus main/sub
- `k`: Toggle tracking
- `=`: Set sub = main (zero offset)
- `e`: Equalize main/sub (radio copies main → sub)
- `M`: Sub receiver mode next
- `F <freq> Enter`: Set frequency in Hz

### status_log.c (728 LOC)

Status display and logging.

**Key responsibilities**:
- Periodic status bar updates (default 100ms, configurable via `-i`)
- Frequency/mode/filter display
- S-meter, SWR, TX power display
- PTT/tune state indicators
- Scroll-up log buffer
- Timestamped log messages

**Display format**:
```
[HH:MM:SS] 14.200.000 USB D1 FIL2 S9+20 PWR 100W SWR 1.2:1 [PTT] [TUNE]
```

**Log buffer**:
- Ring buffer of recent log lines
- Scroll-up on new status (pushes previous status up)
- Timestamp on every log line

**Thread model**:
- Periodic timer thread (100ms tick by default)
- Mutex-protected status updates from multiple sources

### stream_common.c (463 LOC)

Base UDP stream implementation. Provides core networking for all three stream types (control, serial, audio).

**Key responsibilities**:
- UDP socket creation and binding
- Packet send/receive
- Sequence number tracking (via `pkt0`/`pkt7`)
- Retransmit request handling
- Read queue (ring buffer, producer/consumer)
- Generic protocol packet handlers

**Read queue**:
- Fixed-size ring buffer (capacity 256)
- Producer: Read thread (UDP socket → queue)
- Consumer: Stream handler (queue → application)
- Mutex + condition variable coordination

**Key functions**:
- `stream_common_init()`: Create socket, start read thread
- `stream_common_start()`: Connect to server
- `stream_common_send()`: Send with sequence tracking (via pkt0/pkt7)
- `stream_common_send_raw()`: Send without tracking (handshake, retransmit)
- `stream_common_send_pkt3()`: Login request
- `stream_common_send_pkt6()`: Stream open request
- `stream_common_wait_for_pkt4_answer()`, `wait_for_pkt6_answer()`: Handshake
- `stream_common_send_retransmit_request()`: Request missing packets
- `stream_common_send_disconnect()`: Clean teardown

### serial_stream.c (254 LOC)

CI-V serial stream handler (base port + 1).

**Key responsibilities**:
- CI-V packet framing (0xFE 0xFE ... 0xFD)
- Bidirectional CI-V transport
- Integration with `civ_control` layer
- Packet forwarding to serial port / rigctld

**CI-V packet format**:
```
0xFE 0xFE <to_addr> <from_addr> <cmd> <subcmd> [data] 0xFD
```

**Integration points**:
- Incoming: `civ_control_decode()` for radio state updates
- Outgoing: Commands from `civ_control` layer
- Forwarding: `serial_port` (/dev/pts/N), `rigctld` (TCP 4532)

### audio_stream.c (393 LOC)

Audio RX/TX streaming (base port + 2).

**Key responsibilities**:
- Receive audio packets from radio (opus-encoded)
- Decode opus → PCM
- Resample to PulseAudio native rate
- Playback via PulseAudio
- TX recording stub (not yet implemented)

**Audio pipeline (RX)**:
```
UDP packet → Opus decode → Resample (libsamplerate) → PulseAudio
```

**Audio pipeline (TX, planned)**:
```
PulseAudio → Resample → Opus encode → UDP packet
```

**Key features**:
- Opus codec support (hard-coded, radio does the encoding)
- Sample rate conversion
- Playback toggle (`l` hotkey)
- Recording toggle (`Space` hotkey, not implemented)
- **Dual Watch stereo routing** (planned): L=main, R=sub

### pkt0.c / pkt7.c (302 + 173 LOC)

RS-BA1 packet framing handlers.

**Packet type 0** (control, handshake):
- Fixed header: `0x00 <len> <len_comp> <seq> <seq_comp> ...`
- Length validation (complement check)
- Sequence tracking for idle packets
- No retransmit support

**Packet type 7** (serial, audio):
- Variable header: `0x70 <type> <len> <len_comp> <seq> <seq_comp> ...`
- Sequence tracking
- Retransmit support
- Missing packet detection
- Send buffer for retransmit

**Key functions** (pkt7):
- `pkt7_decode()`: Parse incoming, detect missing sequences
- `pkt7_send()`: Wrap data in type 7 frame, assign sequence
- `pkt7_retransmit()`: Re-send packet by sequence number

### seqbuf.c (371 LOC)

Sequence buffer for reliable UDP.

**Key responsibilities**:
- Track received sequence numbers
- Detect missing packets (gaps in sequence)
- Handle sequence wraparound (16-bit)
- Buffer out-of-order packets

**Features**:
- Sliding window of received sequences
- Gap detection algorithm
- Wraparound-safe comparison

### keyboard.c (112 LOC)

Terminal keyboard handling.

**Key responsibilities**:
- Setup raw terminal mode (disable echo, line buffering)
- Non-blocking keyboard input (read thread)
- Restore terminal on exit
- Forward keypresses to `hotkeys.c`

**Terminal setup**:
- Save original `termios` settings
- Set raw mode: `ICANON` off, `ECHO` off, `VMIN=0`, `VTIME=0`
- Non-blocking read (100ms timeout)
- Restore on `keyboard_deinit()`

### serial_port.c (274 LOC)

Virtual serial device support.

**Key responsibilities**:
- Create `/dev/pts/N` pseudo-terminal
- Forward CI-V packets to/from PTY
- Integration with `serial_stream`
- Execute user command on connect (`-o` / `--exec-serial`)

**PTY setup**:
- `posix_openpt()`, `grantpt()`, `unlockpt()`
- Symlink to `/tmp/kappanhang-pty`
- Default command: `socat` (can be disabled with `-o -`)

**Use cases**:
- Connect WSJT-X, fldigi, etc. to virtual serial port
- Serial port emulation without hardware

### serial_tcp_server.c (332 LOC)

TCP serial port server.

**Key responsibilities**:
- TCP server on port 4531 (configurable via `-t`)
- Forward CI-V packets to/from TCP client
- Single-client mode (disconnect previous on new connect)

**Protocol**:
- Raw CI-V packets (no framing beyond CI-V itself)
- Bidirectional transparent forwarding

### rigctld.c (331 LOC)

Hamlib rigctld emulation.

**Key responsibilities**:
- TCP server on port 4532 (configurable via `-r`)
- Hamlib command protocol
- Translate hamlib commands → CI-V
- Single-client mode

**Supported commands** (partial list):
- `f` / `F`: Get/set frequency
- `m` / `M`: Get/set mode
- `v` / `V`: Get/set VFO
- `s` / `S`: Get/set split
- `l` / `L`: Get/set level (PWR, SQL, RF, etc.)

### args.c (216 LOC)

Command-line argument parsing.

**Key responsibilities**:
- Parse all CLI flags
- Validate arguments
- Set global `args_*` variables
- Print usage / help

**Key flags**:
- `-a` / `--address`: Radio hostname/IP (required)
- `-u` / `--username`: RS-BA1 username (default: "beer")
- `-p` / `--password`: RS-BA1 password (default: "beerbeer")
- `-c` / `--civ-address`: CI-V address hex (default: auto-detect)
- `-P` / `--port`: UDP base port (default: 50001)
- `-t` / `--serial-tcp-port`: TCP serial port (default: 4531)
- `-r` / `--rigctld-port`: rigctld port (default: 4532)
- `-s` / `--enable-serial-device`: Enable /dev/pts/N
- `-e` / `--exec`: Shell command on connect
- `-o` / `--exec-serial`: Shell command when serial device created
- `-i` / `--log-interval`: Status refresh interval (default: 100ms)
- `--power-on`, `--power-off`: Send power command and exit
- `-v` / `--verbose`: Verbose logging
- `-d` / `--debug`: Debug logging

### log.c (171 LOC)

Logging subsystem.

**Key responsibilities**:
- Timestamped log messages
- Log levels (error, warning, info, debug)
- Thread-safe logging (mutex)
- Integration with `status_log`

**Functions**:
- `log_error()`: Error messages (always shown)
- `log_warning()`: Warning messages
- `log_print()`: Info messages
- `log_debug()`: Debug messages (only if `-d` flag)

### cmdrunner.c (294 LOC)

External command execution.

**Key responsibilities**:
- Execute shell commands asynchronously
- Pipe stdout/stderr to log
- Thread pool for command execution
- Non-blocking execution

**Use cases**:
- `-e` / `--exec`: Run command on connect (e.g., logging script)
- `-o` / `--exec-serial`: Run command when PTY ready (default: `socat`)

**Global runners**:
- `g_run_cmd_runner`: For `-e` / `--exec`
- `g_serial_cmd_runner`: For `-o` / `--exec-serial`

### utils.c (82 LOC)

Utility functions.

**Functions**:
- `hex_dump()`: Print hex dump of buffer
- `civ_addr_valid()`: Validate CI-V address
- `format_freq()`: Format frequency with thousands separators
- String utilities

### netstat.c (109 LOC)

Network statistics (not currently active in main build, but present in source).

**Tracked metrics**:
- Packets sent/received
- Bytes sent/received
- Retransmit requests
- Missing sequences detected

## Protocol Flow

### Startup Sequence

1. **Parse arguments** (`args.c`)
2. **Initialize logging** (`log.c`)
3. **Setup signal handlers** (`main.c`)
4. **Initialize subsystems**:
   - `status_log_init()`: Start status display thread
   - `keyboard_init()`: Setup raw terminal, start keyboard thread
5. **Retry loop** (max 5 attempts):
   - Call `run_control_stream()`
   - Initialize control stream:
     - Create UDP socket (base port + 0)
     - Send login packet (type 0x03)
     - Wait for auth ID (type 0x04)
     - Send auth packet with credentials
     - Wait for auth OK
     - Request serial + audio streams (type 0x06)
     - Initialize `serial_stream` (base port + 1)
     - Initialize `audio_stream` (base port + 2)
     - Start `civ_control` thread
   - **CI-V address auto-detection**:
     - Listen for incoming CI-V packets
     - Sniff `from_addr` from first packet
     - Set `g_civ_control.radio_address`
   - **Query initial state**:
     - Send frequency query (0x03)
     - Send mode query (0x04)
     - Send data mode query (0x1A 0x06)
     - Wait for replies (with timeout)
   - **Run loop**:
     - Send idle/keepalive packets (type 0x00, every 1s)
     - Re-authenticate every 60s
     - Process keyboard input → hotkeys
     - Update status display
     - Handle CI-V responses
     - Check auto-tune deferred command
   - On error: Wait 1s, retry
6. **Cleanup** (`do_cleanup()`):
   - `keyboard_deinit()`: Restore terminal
   - `status_log_deinit()`: Stop status thread
   - `rigctld_deinit()`: Close TCP server
   - `serial_port_deinit()`: Close PTY
   - `serial_tcp_server_deinit()`: Close TCP server
   - `cmdrunner_stop()`: Kill command runners
   - `args_cleanup()`: Free argument memory

### Control Loop

The main control loop is in `control_stream.c` and runs in the main thread:

1. **Wait for error or signal** (1s timeout via `pthread_cond_timedwait()`)
2. **Check power command mode**:
   - If `--power-on` or `--power-off` was used
   - Wait for `g_civ_control.power_cmd_sent` flag
   - Sleep 300ms to flush packets
   - Exit cleanly
3. **On error**: Report, optionally wait, return to retry loop
4. **On signal**: Clean shutdown

The actual work happens in background threads:
- **CIV control thread**: Processes CI-V responses, sends queries, handles deferred commands
- **Keyboard thread**: Calls `handle_hotkey()` on keypress
- **Status log thread**: Calls `status_log_update()` every 100ms
- **Stream read threads**: Receive UDP packets, queue for processing

### Shutdown Sequence

1. **Signal handler** sets `g_quit_requested = 1`
2. **Main loop** detects signal, breaks out of wait loop
3. **`control_stream_deinit()`**:
   - Send disconnect packet (type 0x01)
   - Close UDP sockets
   - Join read threads
4. **`do_cleanup()`**:
   - Stop all subsystems in reverse order
   - Restore terminal
   - Close files and sockets
5. **Exit** with appropriate code

## Known Issues

### Active Bugs

1. **IC-9700 RS-BA1 server hang** (high priority)
   - Server hangs after session teardown
   - Needs pcap comparing normal vs. hanging sequences
   - Suspected: Missing packet or wrong teardown order

2. **Data mode `D` hotkey** (medium priority)
   - Stuck on D1
   - D2/D3 not cycling correctly
   - Likely: Wrong CI-V sub-command or state tracking bug

3. **Arrow key band changes** (low priority)
   - Not functioning correctly
   - Escape sequences are being received, dispatch might be wrong

4. **`t` (tune toggle)** (low priority)
   - Flakey operation
   - May be related to tune state tracking

5. **Duplicate status logs** (cosmetic)
   - Occasional duplicates when radio auto-changes filter during mode changes
   - Not critical, but annoying

### Not Implemented

1. **`Space` (TX recording)** (medium priority)
   - Hotkey stub exists, no implementation
   - Needs: PulseAudio capture, opus encoding, file I/O

2. **TX audio path** (low priority)
   - RX audio is complete
   - TX needs: PulseAudio capture, resample, opus encode, UDP send

3. **Dual Watch stereo routing** (low priority)
   - Planned for IC-9700: L=main, R=sub
   - Needs: Separate opus decoders, stereo mixer

4. **Main/Sub frequency tracking** (low priority)
   - Planned for IC-7610/7851/7760 (not IC-9700/705)
   - `F <freq>` command must apply tracking offset to sub VFO

5. **Hotkey reassignment** (very low priority)
   - Current hotkeys are somewhat arbitrary
   - Could be more logical/ergonomic

## Recent Changes

### Auto-Tune Fix (Latest)

**Problem**: `T` hotkey (auto-tune cycle) was broken. The auto-tune sequence requires two CI-V packets:
1. Tune on (0x1C 0x01 0x01)
2. Tune-cycle (0x1C 0x01 0x02)

The 100ms rate limiter in `send_cmd()` was silently dropping the second packet when it arrived too quickly after the first.

**Solution**: Deferred command pattern in `civ_control.c`:
- `civ_control_start_tune_cycle()` sets `tune_cycle_pending = true`
- Sets `tune_cycle_after` timestamp (monotonic clock + 150ms)
- Control thread checks flag every tick
- After 150ms elapsed (> rate limiter window), sends tune-cycle command
- Clears flag

This ensures the two packets never collide with the rate limiter.

**Files changed**:
- `civ_control.h`: Added `tune_cycle_pending`, `tune_cycle_after` fields
- `civ_control.c`: Implemented deferred command logic in control loop
- `hotkeys.c`: `T` hotkey calls `civ_control_start_tune_cycle()`

### Escape Sequence Handling Fix

**Problem**: Invalid escape sequences (e.g., ESC followed by non-`[`) would cause buffer lockup. The escape buffer would fill, but never reset, blocking all further input.

**Solution**: In `hotkeys.c`, `handle_hotkey()` now checks for invalid sequences immediately:
```c
if (esc_len == 2 && key != '[') {
    // Not a valid arrow sequence (ESC [), reset immediately
    log_debug("hotkey: invalid escape sequence, resetting");
    esc_len = 0;
    memset(esc_buf, 0, sizeof(esc_buf));
    return;
}
```

**Impact**: Terminal input is now robust to stray escape sequences.

### UI Feedback Improvements

**Problem**: Mode/filter/frequency changes via hotkeys had no immediate feedback. User had to wait for next status query (could be 1-2 seconds).

**Solution**: Added `civ_control_print_freqmode()` calls after state-changing commands:
- `civ_control_inc_operating_mode()`, `civ_control_dec_operating_mode()`
- `civ_control_inc_filter()`
- `civ_control_set_main_vfo_freq()`

**Impact**: Immediate visual feedback, better UX.

### Model-Specific Band Tables

**Added**: Band tables for IC-7610, IC-7851, IC-7300 (HF: 160m-6m), IC-9700 (VHF/UHF: 2m, 70cm, 23cm), IC-705 (full coverage HF + VHF/UHF).

**CLI flag**: `-m` / `--model` to select band table.

**Impact**: Band up/down hotkeys (`↑/↓`, `b/v`) now work correctly for each radio model.

### Rate Limiting

**Added**: 100ms rate limiter in `send_cmd()` to prevent overwhelming RS-BA1 server.

**Implementation**: Track last send timestamp, sleep if < 100ms elapsed.

**Impact**: More reliable command transmission, prevents packet drops.

### Startup Query Spacing

**Problem**: Rapid-fire startup queries (freq, mode, data mode) would cause stuck `waiting_*` flags.

**Solution**: Added `usleep()` delays between queries.

**Impact**: Reliable startup state query.

### CI-V Address Auto-Detection

**Feature**: Automatic CI-V address detection by sniffing incoming packets.

**Implementation**: On first CI-V packet received, extract `from_addr` and set `g_civ_control.radio_address`.

**CLI flag**: `-c` / `--civ-address` as override.

**Impact**: No manual address configuration needed for most radios.

### Configurable UDP Ports

**Feature**: Configurable UDP base port via `-P` / `--port` flag.

**Implementation**: Base port + offsets (0, 1, 2) for control, serial, audio.

**Impact**: Supports multiple radios on same network (different port ranges).

### IC-9700 Support

**Changes**:
- Fixed login response format differences
- Improved auth error handling and logging
- Added VHF/UHF band table

**Known issue**: RS-BA1 server hang after teardown (still under investigation).

## Build System

### Makefile

**Compiler**: gcc  
**Flags**: `-Wall -Wextra -Wformat=2 -Wmissing-prototypes -Wunused-variable -std=c11 -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g -O2`  
**Linker flags**: `-pthread -lm -lpulse-simple -lpulse`  
**Dependency tracking**: Automatic via `-MMD -MP` (generates `.d` files)

**Targets**:
- `make` or `make all`: Build `./kappanhang`
- `make install`: Install to `/usr/local/bin` (requires sudo)
- `make uninstall`: Remove from `/usr/local/bin`
- `make dist`: Create `kappanhang-project.tar.gz`
- `make clean`: Remove objects, deps, binary, tarball

**Source files** (from Makefile):
```
main.c log.c args.c stream_common.c control_stream.c pkt0.c pkt7.c
seqbuf.c audio_stream.c serial_stream.c serial_port.c
serial_tcp_server.c status_log.c hotkeys.c keyboard.c cmdrunner.c
netstat.c utils.c rigctld.c civ_control.c
```

## Testing

### Hardware Tested

- **IC-7851**: HF transceiver, sub receiver support
- **IC-9700**: VHF/UHF transceiver, known RS-BA1 hang issue

### Test Server

- **pa3met.com**: RS-BA1 server for remote testing

### Debugging Tools

- **tshark/tcpdump**: Packet capture for CI-V/RS-BA1 analysis
- **Wireshark**: Visual packet analysis
- **PulseAudio**: Audio routing and debug
- **socat**: Serial port bridging and testing

### CI-V Packet Analysis

Example workflow for debugging data mode cycling bug:
1. Capture packets: `tshark -i any -f "udp port 50002" -w capture.pcap`
2. Filter CI-V: `tshark -r capture.pcap -Y "data contains fe:fe"`
3. Compare query vs. set commands
4. Identify incorrect sub-command or state tracking

## Future Work

### High Priority

1. **Fix IC-9700 RS-BA1 server hang**
   - Capture normal vs. hanging teardown sequences
   - Identify missing or misordered packets
   - Implement fix

2. **Fix data mode D2/D3 cycling**
   - Debug CI-V sub-command sequence
   - Fix state tracking in `civ_control.c`

3. **Fix arrow key band changes**
   - Debug escape sequence dispatch
   - Verify band table indexing

4. **Stabilize tune toggle**
   - Investigate state tracking issues
   - Possibly related to timeout handling

### Medium Priority

1. **Implement TX recording**
   - PulseAudio capture
   - Opus encoding
   - File I/O (WAV or opus format)
   - Hotkey: `Space`

2. **Implement TX audio path**
   - PulseAudio capture
   - Resample to radio's sample rate
   - Opus encode
   - UDP packet framing and send
   - PTT integration

3. **Implement Dual Watch stereo routing**
   - Separate opus decoders for main/sub
   - Stereo mixer (L=main, R=sub)
   - IC-9700 specific

4. **Implement Main/Sub frequency tracking**
   - For IC-7610/7851/7760 (not IC-9700/705)
   - `F <freq>` command must apply offset to sub VFO
   - Track offset in `civ_control.tracking_offset`

### Low Priority

1. **Redo hotkey assignments**
   - More logical grouping
   - Better ergonomics
   - Consistent modifier usage

2. **Refactor status query logic**
   - Simplify state machine
   - Reduce code duplication
   - Improve error handling

3. **Add unit tests**
   - CI-V packet encoding/decoding
   - Sequence number tracking
   - State machine transitions

4. **Add integration tests**
   - Mock RS-BA1 server
   - Automated regression testing

## Code Style

### C Code Style

- **Indentation**: Tabs (not spaces)
- **Variable names**: UPPERCASE for globals/statics, lowercase for locals
- **Function names**: lowercase_with_underscores
- **Comments**: `//` for single-line, `/* */` for multi-line
- **Braces**: K&R style (opening brace on same line)

### Header Files

- **Include guards**: `#ifndef KAPPANHANG_FOO_H` / `#define KAPPANHANG_FOO_H`
- **Empty line between each typedef/struct/enum**
- **Comment blocks for grouped fields/functions**:
```c
//
// VFO / split
//

int civ_control_set_vfo(uint8_t vfo);
int civ_control_toggle_split(void);
```

### Bash Scripts

- **Shebang**: `#!/usr/bin/env bash`
- **Always add**: `set -euo pipefail` after shebang
- **Indentation**: Tabs
- **Variable names**: UPPERCASE
- **Function separator**:
```bash
#
# Brief description of what the function does
#

function_name() {
    ...
}
```

## License

(License information not present in extracted source — check LICENSE file)

## Authors

- **Norbert Varga (HA2NON)**: Original Go version
- **Akos Marton (ES1AKOS)**: Original Go version
- **Roeland Jago Douma (PA3MET)**: C conversion, ongoing development

## Repository

https://github.com/nonoo/kappanhang (original Go version)  
(C version repository not specified in source)

---

**Document generated**: March 7, 2026  
**Based on source extraction**: kappanhang-project.tar.gz
