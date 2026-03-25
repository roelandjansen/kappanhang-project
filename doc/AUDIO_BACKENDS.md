# Audio Backends Guide

kappanhang supports two audio backends, selectable at runtime via the `--rtaudio` flag.

## Quick Comparison

| Feature | PulseAudio | RtAudio |
|---------|-----------|---------|
| **Latency** | ~100ms | ~43ms (2048 frames) |
| **Availability** | All Linux | Requires `librtaudio` |
| **Mono audio** | ✅ Perfect | ✅ Perfect |
| **Stereo audio** | ⚠️ May crackle | ✅ Smooth |
| **Jitter tolerance** | Limited | High (tunable buffer) |
| **CPU usage** | Low | Low-Medium |
| **Compatibility** | Universal | ALSA/PulseAudio/JACK |

## Recommendation

**Use RtAudio for stereo mode** - eliminates crackling caused by network jitter.

```bash
# Stereo with RtAudio (recommended)
./kappanhang -a radio --stereo --rtaudio

# Mono with PulseAudio (default, works fine)
./kappanhang -a radio
```

---

## PulseAudio Backend (Default)

### When to Use
- ✅ Mono audio only
- ✅ Standard desktop Linux
- ✅ No special dependencies
- ✅ Works everywhere

### Characteristics
- **Latency**: ~100ms typical
- **Buffer**: PulseAudio manages automatically
- **Jitter handling**: Moderate (relies on PulseAudio's resampling)
- **Stereo issues**: Network jitter can cause brief crackling

### Configuration

No configuration needed - works out of the box.

To specify a device:
```bash
# List PulseAudio sinks
pactl list sinks short

# Use specific sink (not yet implemented in kappanhang)
# Feature request: add -d/--device option
```

---

## RtAudio Backend

### When to Use
- ✅ Stereo audio (Dual Watch mode)
- ✅ Lower latency desired
- ✅ Network jitter issues with PulseAudio
- ✅ Direct hardware access needed

### Characteristics
- **Latency**: ~43ms (2048 frames @ 48kHz)
- **Buffer**: Configurable (512-3072 frames)
- **Jitter handling**: Excellent (absorbs 15-30ms gaps)
- **Stereo**: Perfect - no crackling

### Enabling RtAudio

```bash
# Check if compiled in
ldd ./kappanhang | grep rtaudio

# If missing, install library
sudo apt install librtaudio-dev        # Debian/Ubuntu
sudo zypper install librtaudio-devel   # SUSE

# Rebuild
make clean && make

# Run with RtAudio
./kappanhang -a radio --rtaudio
```

### Buffer Size Tuning

The buffer size determines latency vs jitter tolerance tradeoff.
Use `--buffer FRAMES` to adjust at runtime (no recompilation needed).

**Default: 2048 frames (~43ms @ 48kHz)**

```bash
# Lower latency (good network)
./kappanhang -a radio --rtaudio --buffer 1024

# Default
./kappanhang -a radio --rtaudio

# Higher jitter tolerance (poor network)
./kappanhang -a radio --rtaudio --buffer 4096
```

**Tuning recommendations:**

| Buffer | Latency | Use Case |
|--------|---------|----------|
| 256 | 5ms | Extremely low latency, rock-solid LAN only |
| 512 | 11ms | Excellent network, low latency critical |
| 1024 | 21ms | Good network, moderate latency |
| 1536 | 32ms | Average network with some jitter |
| **2048** | **43ms** | **Default - handles 15-29ms jitter** |
| 3072 | 64ms | Poor network, frequent dropouts |
| 4096 | 85ms | Very poor network conditions |
| 8192 | 170ms | Maximum buffer (extreme jitter) |

Valid range: 256–8192 frames. Using `--buffer` without `--rtaudio`
prints a warning (PulseAudio manages its own buffers internally).

**Signs you need a larger buffer:**
- Crackling or popping in audio
- "buffer underrun" messages in logs (with `-v`)
- Audio cuts out briefly during band changes

**Signs you can use a smaller buffer:**
- Audio is smooth with current setting
- Network is very stable (local LAN, wired)
- Lower latency is desired for real-time operation

**Example: testing different buffer sizes:**
```bash
# Start conservative, work down
./kappanhang -a radio --rtaudio --buffer 3072 --stereo -v
./kappanhang -a radio --rtaudio --buffer 2048 --stereo -v
./kappanhang -a radio --rtaudio --buffer 1024 --stereo -v
```

---

## Network Jitter Explained

### What is Jitter?

Audio packets arrive in **bursts** with variable gaps:
```
Packet 1 ─┐
Packet 2  ├─ 10μs apart (burst)
Packet 3  ├─ 20μs apart (burst)
Packet 4 ─┘
          │
        20ms gap (jitter)
          │
Packet 5 ─┐
Packet 6  ├─ 15μs apart (burst)
...
```

**Typical pattern observed:**
- 4 packets arrive within 1ms
- 15-29ms gap until next burst
- Occasional 60ms+ gaps during band changes

### Why PulseAudio Crackles

PulseAudio's internal buffer (~100ms) should handle this, but:
1. PulseAudio prioritizes low-latency
2. Resampling adds complexity
3. Network bursts can overwhelm small internal buffers

Result: Brief crackling when gaps exceed buffer capacity.

### Why RtAudio Works

RtAudio's large buffer (2048 frames = 43ms) easily absorbs:
- 29ms typical jitter gaps ✅
- 68ms observed maximum gap ✅
- Smooth playback even under poor network conditions ✅

---

## Stereo Mode Details

### How Stereo Works

With `--stereo` flag and Dual Watch enabled on radio:
- **Left channel**: Main receiver audio
- **Right channel**: Sub receiver audio

Without Dual Watch, both channels carry identical audio.

### Stereo + PulseAudio Issues

The stereo duplication bug has been **fixed** (removed L→R copy logic). However, network jitter still causes occasional crackling in stereo mode with PulseAudio.

### Stereo + RtAudio Solution

RtAudio's larger buffer completely eliminates jitter-induced crackling:
```bash
# Perfect stereo audio
./kappanhang -a radio --stereo --rtaudio
```

Enable Dual Watch on radio (IC-7851/IC-7610/IC-7300):
1. Press `MAIN/SUB` button
2. Enable both receivers
3. Set different frequencies if desired

---

## Troubleshooting Audio Issues

### Crackling in Stereo Mode

**Symptom**: Brief crackling or popping every few seconds

**Solution**:
```bash
# Use RtAudio backend
./kappanhang -a radio --stereo --rtaudio
```

If still crackling, increase buffer size to 3072 frames:

```bash
./kappanhang -a radio --stereo --rtaudio --buffer 3072
```

### Audio Cutting Out

**Symptom**: Audio stops for brief periods

**Possible causes:**
1. Network issues (packet loss)
2. Buffer too small
3. CPU overload

**Solutions:**
```bash
# 1. Enable verbose logging to diagnose
./kappanhang -a radio --rtaudio -v 2>&1 | grep -i "underrun\|jitter"

# 2. Increase buffer size
./kappanhang -a radio --rtaudio --buffer 3072

# 3. Check network with ping
ping -c 100 <radio-ip>
```

### No Audio Output

**Symptom**: No sound, but connection works

**Checks:**
```bash
# 1. Verify audio is enabled (press 'l' hotkey)
# 2. Check PulseAudio
pactl list sinks short
pactl info

# 3. For RtAudio, check available devices
# (not yet implemented - uses default device)

# 4. Check system mixer
alsamixer
```

### Audio Monitor Toggle Not Working

**Symptom**: Pressing 'l' key does nothing

The `a` key toggles audio playback. With RtAudio:
```
Press 'l' → "rtaudio: playback ON" or "rtaudio: playback OFF"
```

With PulseAudio:
```
Press 'l' → "audio monitor on" or "audio monitor off"
```

### Wrong Audio Device

RtAudio currently uses **default device**. To change:

**Temporary (PulseAudio):**
```bash
# Set default sink
pactl set-default-sink <sink-name>
```

**Permanent (PulseAudio):**
Edit `/etc/pulse/default.pa`:
```
set-default-sink <sink-name>
```

**Feature Request**: Add `-d/--device` option to kappanhang for device selection.

---

## Performance Optimization

### CPU Usage

Both backends are CPU-efficient:
- **PulseAudio**: ~1-2% CPU
- **RtAudio**: ~2-4% CPU (depends on buffer size)

Smaller buffers = higher CPU usage.

### Memory Usage

- **PulseAudio**: ~15MB
- **RtAudio**: ~18MB (includes 4-second ring buffer)

### Real-Time Priority (Advanced)

For lowest latency and zero dropouts, enable real-time scheduling:

**1. Add to `/etc/security/limits.conf`:**
```
@audio   -  rtprio     95
@audio   -  memlock    unlimited
```

**2. Add your user to audio group:**
```bash
sudo usermod -aG audio $USER
```

**3. Logout and login for changes to take effect**

RtAudio will automatically use real-time priority if available (see `RTAUDIO_SCHEDULE_REALTIME` flag).

---

## Backend Selection Logic

When you run kappanhang:

```
1. Check for --rtaudio flag
   ↓
2. If present AND RtAudio compiled in:
   → Use RtAudio backend
   
3. Otherwise:
   → Use PulseAudio backend
```

**Runtime check in logs:**
```bash
./kappanhang -a radio --rtaudio -v 2>&1 | grep backend
```

Shows:
```
audio_queue_play called: len=XXX, backend=RtAudio
```

Or:
```
audio_queue_play called: len=XXX, backend=PulseAudio
```

---

## TX Speaker Mute (MONI)

By default, kappanhang silences the local speaker when PTT is active.
This prevents feedback loops and mirrors how most remote-operation
software behaves. When PTT is released, the speaker is automatically
restored to its previous state (on or off).

To keep the local speaker active during transmit — useful for
confirming TX audio is reaching the radio — use `--moni`:

```bash
# Default: speaker muted during TX
./kappanhang -a radio

# MONI enabled: speaker stays active during TX
./kappanhang -a radio --moni
```

The MONI feature works identically with both PulseAudio and RtAudio
backends. It is independent of `--silent` (which controls the initial
playback state at startup).

---

## FAQ

**Q: Can I use JACK instead of PulseAudio/RtAudio?**
A: RtAudio supports JACK as an underlying API, but kappanhang doesn't expose this yet. Feature request!

**Q: Which backend has lower latency?**
A: RtAudio (~43ms) vs PulseAudio (~100ms). But both are adequate for casual operation.

**Q: Will RtAudio work with PipeWire?**
A: Yes! RtAudio can use PipeWire as a backend through its PulseAudio compatibility layer.

**Q: Can I build with RtAudio only (no PulseAudio)?**
A: Currently no - the build requires both. This keeps fallback behavior robust.

**Q: Does the buffer size affect TX audio?**
A: No - buffer size only affects RX (receive) audio playback.

---

## Reporting Audio Issues

When reporting audio problems, include:

1. Backend in use (`--rtaudio` or default)
2. Operating system and version
3. Radio model
4. Stereo mode enabled? (`--stereo`)
5. Logs with verbose flag:
```bash
./kappanhang -a radio --rtaudio --stereo -v 2>&1 | tee kappanhang.log
```
6. Network quality (ping statistics to radio)
7. For crackling: try different buffer sizes and report results

See [HOTKEYS.md](HOTKEYS.md) for keyboard shortcut reference.
