# kappanhang Source File Descriptions

## Core Protocol Files

**pkt0.c** - RS-BA1 control/keepalive protocol  
Handles session keepalive and reliable delivery. Manages retransmit buffer (100 packets, 3s retention), adaptive idle intervals (100ms→1000ms), and automatic retransmit requests.

**pkt7.c** - Ping/pong and RTT measurement  
21-byte ping packets every 100ms for connection monitoring. Tracks round-trip latency, detects 15s timeouts. Bypasses pkt0 tracking (manages own sequence numbers).

**seqbuf.c** - Packet reordering engine  
Reorders out-of-order UDP packets, detects gaps, requests retransmits. Wraparound-safe 16-bit sequence comparison. Lock timeout = max(length_ms, 2×RTT). Background watcher thread.

**stream_common.c** - RS-BA1 stream infrastructure  
Common UDP stream functionality for control/audio/serial. Session establishment (SID negotiation), packet routing (pkt0/pkt7/data), read queue (64 entries), background reader thread.

## Stream Implementations

**control_stream.c** - Control stream  
Main CI-V command transport. Handles login, device queries, token exchange, radio state monitoring. Routes CI-V packets between radio and local control systems.

**audio_stream.c** - Audio stream  
RX audio reception and playback. Supports PulseAudio and RtAudio backends. Stereo mode (L=main, R=sub). Sequence buffer integration, audio monitoring/recording. Gates playback between the rig (RS-BA1) and KiwiSDR sources via `audio_stream_toggle_source()`.

**serial_stream.c** - Serial stream  
CI-V command transport over RS-BA1. Bridges virtual PTY/TCP to radio. Packet format: 21-byte header + CI-V payload. Open/close commands, 16-bit sequence numbering.

## Audio Backends

**audio_rtaudio.cpp** - RtAudio backend (C++)  
Optional low-latency audio backend. Direct ALSA/OSS access. 2048-frame buffer (~43ms), 4-second ring buffer. Lock-free callback mechanism. Selected via --rtaudio flag.

**audio_kiwi.c** - KiwiSDR RX backend  
Alternate RX audio source: connects to a remote KiwiSDR, negotiates audio rate (requests 48kHz, falls back to empirical measurement + linear resample if not honored), tracks the rig's freq/mode automatically, and feeds decoded PCM into the shared playback path. Automatically reconnects with a 5s backoff on any connection loss (including the Kiwi's ~60 minute server-side session timeout), re-sending auth/ident_user/retune on each reconnect. Toggled via the `k` hotkey; configured with --kiwi-host/--kiwi-port/--kiwi-password/--kiwi-user/--kiwi-notls.

**kiwi_client.c** - KiwiSDR protocol client  
Low-level KiwiSDR WebSocket client: connect/auth, SET mod=/freq= tuning, SND audio frame receive. Supports both wss:// (TLS, default) and plain ws:// (--kiwi-notls) since not every Kiwi install sits behind a TLS front-end proxy. Originally developed and verified standalone against kiwisdr.kixs.org before being folded in here.

## Serial/CAT Integration

**serial_port.c** - Virtual serial PTY  
Creates pseudo-terminal for local CAT software (WSJT-X, fldigi, rigctl). PTY master/slave, raw mode, bidirectional forwarding. Symlink at /tmp/kappanhang-<device>.pty.

**serial_tcp_server.c** - Network CAT control  
TCP server for remote CAT control. Port 4533, listens on 127.0.0.1 unless `--bind` is given. Single client with replacement. 64KB circular buffers. Three threads: listen, handler, write loop.

## Hamlib Compatibility

**rigctld.c** - Hamlib protocol server  
Implements rigctld-compatible TCP interface. Port 4532 (default), listens on 127.0.0.1 unless `--bind` is given. Commands: f/F (freq), m/M (mode), t/T (PTT), V (VFO), s/S (split). Single client, text-based protocol.

## User Interface

**keyboard.c** - Terminal raw mode input  
Captures single keypresses without line buffering. Background thread, pthread_cancel cleanup, atexit registration. TTY validation, ISIG kept for Ctrl-C.

**hotkeys.c** - Command dispatcher  
Routes keyboard input to radio commands. Three modes: immediate, escape sequences (arrow keys), frequency entry. Handles standby mode (limited commands when radio off).

**status_log.c** - Real-time status bar  
3-line ANSI colored display. Line 1: frequency/mode/S-meter. Line 2: network stats (BPS/RTT/loss). Line 3: audio/runtime/split. Updates every 500ms. Color-coded TX/RX/TUNE states.

## Supporting Infrastructure

**freq_validation.c** - Frequency range validation  
Per-model TX frequency validation. Band tables for IC-705, IC-7300 Mk2, IC-7610, IC-7760, IC-7851, IC-9700, IC-905. Range description strings for error messages. Rejects out-of-band frequencies before sending to radio.

**utils.c** - Utility functions  
Password encoding (passcode_encode), cryptographic random bytes (get_random_bytes via /dev/urandom), string zeroization, device name sanitization.

**main.c** - Program entry and orchestration  
Connection flow, error handling, retry logic (5 attempts, 1s between). Power management (--power-on/--power-off). Signal handling with async-signal-safe requirements.

**log.c** - Thread-safe colored logging  
ANSI colors, ISO8601 timestamps, source location. Status bar integration (clear/restore). Four levels: DEBUG, INFO, ERROR, FATAL. Thread-local path trimming.

**args.c** - Command-line parser  
getopt_long wrapper. 17 global variables with defaults. Validates required --address, checks conflicts (--quiet/--verbose, --power-on/--power-off). Password zeroization.

**netstat.c** - Network statistics  
Tracks bandwidth (bytes up/down), packet loss, retransmits. BPS calculation (delta since last call). Human-readable formatting (B/KB/MB/GB) with thread-local buffers.

**cmdrunner.c** - External command lifecycle  
Manages --exec and --exec-serial commands. fork/exec, process monitoring, graceful shutdown (SIGTERM → 1s wait → SIGKILL). Automatic restart on crash.

**civ_control.c** - CI-V protocol core (2100+ lines)  
Decodes/encodes CI-V commands. Manages radio state (freq, mode, PTT, S-meter, etc.). Reply queue (circular, size 8). Band tables (HF/VHF/UHF). Debounced logging (200ms/800ms).

**cw_sender.c** - CW message sending  
Sends CW text via CI-V command 0x17. Character validation, WPM-to-BCD speed conversion, message chunking (30-char radio buffer limit), one-shot and beacon modes, interval parsing (seconds/minutes/hours).

---

**Total**: 23 source files (.c/.cpp), ~11,500 lines of code  
**Build**: Linux, GCC/G++, POSIX threads, PulseAudio/RtAudio  
**Protocol**: ICOM RS-BA1 UDP, CI-V serial
