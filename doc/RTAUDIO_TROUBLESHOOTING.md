# RtAudio Rattling Troubleshooting

## Changes Made

1. **Buffer size**: Increased from 256 → 512 frames (~10.7ms latency)
2. **Number of buffers**: Increased from 4 → 8 buffers
3. **Ring buffer**: Increased from 1s → 4s capacity
4. **Logging**: Now logs ALL underruns with details

## Rebuild and Test

```bash
make clean
make USE_RTAUDIO=1

# Run with debug logging
./kappanhang -a <radio_ip> -S -d
```

## What to Look For

Watch for these messages:

### Good (no issues):
```
rtaudio: stream started (buffer=512 frames, rate=48000 Hz, channels=2)
```

### Problem indicators:
```
rtaudio: buffer underrun! read=0 needed=1024 deficit=1024
rtaudio: stream status flags: 0x2  (indicates xruns)
```

## If Still Rattling

### Option 1: Even Larger Buffers
Edit `audio_rtaudio.cpp` line ~211:
```cpp
unsigned int bufferFrames = 1024;  // ~21ms latency
```

### Option 2: Try Different RtAudio Backend
Edit line ~206:
```cpp
// Try ALSA only (no PulseAudio in the middle)
options.flags = RTAUDIO_ALSA_USE_DEFAULT | RTAUDIO_MINIMIZE_LATENCY;
```

### Option 3: Check for Network Issues
Rattling might be network jitter, not RtAudio. Test:
```bash
# Monitor for packet loss
./kappanhang -a <radio_ip> -S -d 2>&1 | grep -i "loss\|timeout\|retrans"
```

### Option 4: Compare with PulseAudio
```bash
# Build PulseAudio version
make clean
make

# Test - does it also rattle?
./kappanhang -a <radio_ip> -S
```

If PulseAudio also rattles → network/radio issue
If only RtAudio rattles → RtAudio config issue

## ALSA Configuration (Advanced)

Create `~/.asoundrc`:
```
pcm.!default {
    type plug
    slave.pcm {
        type hw
        card 0
        device 0
    }
    slave.period_size 512
    slave.buffer_size 4096
}
```

Find your card:
```bash
aplay -l
```

## Disable PulseAudio (Nuclear Option)

If you want RtAudio to talk directly to ALSA:
```bash
systemctl --user stop pulseaudio.socket
systemctl --user stop pulseaudio.service

# Test
./kappanhang -a <radio_ip> -S -d

# Re-enable when done
systemctl --user start pulseaudio.socket
```

## Expected Latency

- PulseAudio: 20-50ms
- RtAudio 256 frames: ~5ms (aggressive, may underrun)
- RtAudio 512 frames: ~11ms (balanced)
- RtAudio 1024 frames: ~21ms (conservative, should be stable)

## Network Jitter Analysis

The rattling might be from inconsistent UDP packet arrival. Check:
```bash
# In one terminal - run kappanhang
./kappanhang -a <radio_ip> -S -d

# In another - monitor network
ping -i 0.2 <radio_ip>
```

Ping should be stable (<5ms variance). If ping is erratic → network problem.
