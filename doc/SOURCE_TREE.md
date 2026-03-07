# kappanhang Source Tree Summary (Updated)

## Overview
Complete kappanhang project with dual audio backend support (PulseAudio + RtAudio)

## Files Inventory

**Core Application** (19 C files):
- main.c (6020 bytes) - Entry point, connection retry, signal handling
- log.c (4750 bytes) - Logging subsystem
- args.c (9550 bytes) - CLI argument parsing with --model flag
- civ_control.c (60583 bytes) - LARGEST FILE - Full radio state machine
- status_log.c (21520 bytes) - Real-time status display
- hotkeys.c (11275 bytes) - Keyboard command processing
- keyboard.c (2652 bytes) - Raw keyboard input
- cmdrunner.c (7466 bytes) - External command execution

**Network Streams** (6 C files):
- stream_common.c (18516 bytes) - Base UDP stream handling
- control_stream.c (15122 bytes) - RS-BA1 control protocol
- serial_stream.c (10329 bytes) - CI-V over UDP
- audio_stream.c (16357 bytes) - Audio RX/TX with backend abstraction
- pkt0.c (9928 bytes) - Control packet sequencing
- pkt7.c (6311 bytes) - Watchdog/keepalive
- seqbuf.c (12994 bytes) - Sequence buffer management

**Audio Backends**:
- audio_stream.c - Dual backend support (#ifdef USE_RTAUDIO)
- audio_rtaudio.cpp (7886 bytes) - RtAudio implementation
- audio_rtaudio.h (911 bytes) - RtAudio C interface

**Serial/PTY** (3 C files):
- serial_port.c (9440 bytes) - PTY pseudo-terminal
- serial_tcp_server.c (11458 bytes) - TCP serial bridge
- rigctld.c (11380 bytes) - Hamlib rigctld compatibility

**Utilities** (2 C files):
- netstat.c (3087 bytes) - Network statistics
- utils.c (2206 bytes) - Utility functions

**Headers** (21 files):
- 19 C headers for core functionality
- 2 RtAudio headers (audio_rtaudio.h, common.h)

## Build System

**Makefile** (4310 bytes) - Unified build system:
- Default: PulseAudio backend
- USE_RTAUDIO=1: RtAudio backend
- Auto-detects RtAudio via pkg-config or /usr/include/rtaudio/
- Targets: all, clean, install, uninstall, dist, help

## Documentation (doc/)

**User Documentation**:
- HOTKEYS.md (2915 bytes) - Complete hotkey reference
- COMPATIBLE_RIGS.md (652 bytes) - Supported ICOM radios

**Developer Documentation**:
- SOURCE_TREE.md (33975 bytes) - Complete architecture overview
- kappanhang-dev.md (14920 bytes) - Development guide

**RtAudio Integration**:
- RTAUDIO_INTEGRATION.md (8580 bytes) - Full integration guide
- RTAUDIO_QUICKSTART.md (2296 bytes) - Quick start
- SUSE_BUILD.md (4629 bytes) - SUSE-specific instructions

## Code Statistics

Total Lines: 8,940
- C source: ~8,000 lines
- C++ source (RtAudio): ~280 lines
- Headers: ~660 lines

## Key Features Implemented

✅ Dual audio backend (PulseAudio/RtAudio)
✅ Automatic CI-V address detection
✅ Model-specific band tables (IC-705/7300/7610/7851/9700)
✅ Antenna tuner control with deferred tune-cycle
✅ Stereo audio support (L=main, R=sub for dual watch)
✅ Configurable UDP base port (-P flag)
✅ PTY serial device support
✅ rigctld compatibility
✅ Real-time status logging

## Build Instructions

```bash
# PulseAudio (default)
make clean
make

# RtAudio (low latency, fixes stereo hickups)
make clean
make USE_RTAUDIO=1

# Install
make install

# Help
make help
```

## Dependencies

**PulseAudio backend**:
- libpulse-simple, libpulse

**RtAudio backend**:
- librtaudio, ALSA/PulseAudio/JACK (compile-time selected)

**SUSE packages**:
- libpulse-devel (PulseAudio)
- librtaudio-devel (RtAudio)

## License
GPL (LICENSE file: 35149 bytes)

## Distribution
Create tarball: `make dist`
Includes all sources, headers, docs, and Makefile
