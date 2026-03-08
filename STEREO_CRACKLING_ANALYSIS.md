# Deep Analysis: Remaining Crackling in Audio Peaks

## What We Know

1. ✅ **Stereo duplication bug FIXED** - no longer corrupting R channel
2. ⚠️ **Still crackling in peaks** - both PulseAudio and RtAudio
3. ✅ **Mono works perfectly** - no crackling
4. ⚠️ **Stereo improved** but not perfect

## Hypothesis: The Issue is in Packet Sizes

### Observed Pattern
```
1364 bytes (682 samples) - appears 2x in a row
1112 bytes (556 samples) - appears 2x in a row
```

### In Stereo Mode (2 channels)
- 682 samples = 341 L+R frames = 7.1ms @ 48kHz
- 556 samples = 278 L+R frames = 5.8ms @ 48kHz

### The Problem
These durations don't align cleanly with audio buffer boundaries!

RtAudio callback requests **512 frames** (10.7ms):
- Needs 512 frames
- Gets 341 frames from packet #1 (shortfall: 171 frames)
- Gets 341 frames from packet #2 (total: 682 frames, excess: 170 frames)
- Gets 278 frames from packet #3 (total: 960 frames, excess: 448 frames!)

**Every callback has misaligned data!** This causes:
- Buffer underruns (silence inserted)
- Buffer overruns (data dropped)
- **Crackling/clicking at buffer boundaries**

## Why Mono Works

In mono, the same packets become:
- 1364 bytes = 682 samples = 14.2ms
- 1112 bytes = 556 samples = 11.6ms

Still odd, but perhaps they combine better:
- 682 + 556 = 1238 samples = 25.8ms
- Closer to 2× callback period (21.4ms)

## Theories for Peaks Specifically

**Theory 1: AGC/Compression Artifacts**
- Radio's AGC compresses loud signals
- Compression creates transients
- Transients at packet boundaries → crackling

**Theory 2: Clipping**
- Peaks might be clipping at 16-bit boundaries
- INT16_MAX = 32767
- If radio sends values near max, any processing causes wrap-around

**Theory 3: Network Jitter**
- Strong signals → more CPU load on radio
- Radio delays packet sending
- Irregular packet timing → buffer issues
- Most noticeable during peaks

**Theory 4: Sample Rate Mismatch**
- Radio might be sending 44.1kHz data labeled as 48kHz
- Resampling artifacts worse at peaks
- But unlikely since mono works...

**Theory 5: Interleaving Issue**
- Packets come in pairs: 1364, 1364, 1112, 1112
- This suggests LEFT and RIGHT channels sent separately!
- Maybe PART1 = left channel, PART2 = right channel?
- We're interleaving them wrong?

## Tests to Diagnose

### Test 1: Check for Clipping
Add to audio_rtaudio_queue():
```cpp
int16_t max_val = 0;
for (size_t i = 0; i < num_samples; i++) {
    if (abs(samples[i]) > abs(max_val))
        max_val = samples[i];
}
if (abs(max_val) > 30000)
    log_print("PEAK! max=%d", max_val);
```

### Test 2: Packet Timing
Log timestamp of each packet to detect jitter:
```cpp
static struct timespec last_time = {0};
struct timespec now;
clock_gettime(CLOCK_MONOTONIC, &now);
if (last_time.tv_sec != 0) {
    long delta_us = (now.tv_sec - last_time.tv_sec) * 1000000 +
                    (now.tv_nsec - last_time.tv_nsec) / 1000;
    if (delta_us > 12000 || delta_us < 8000)
        log_print("JITTER: %ld us between packets", delta_us);
}
last_time = now;
```

### Test 3: Buffer Underruns
Already logging in callback - check for correlation with peaks

### Test 4: Separate L/R Channels Theory
The pattern 1364, 1364, 1112, 1112 suggests:
- Packet 1: 1364 bytes LEFT channel
- Packet 2: 1364 bytes RIGHT channel  
- Packet 3: 1112 bytes LEFT channel
- Packet 4: 1112 bytes RIGHT channel

We should INTERLEAVE them, not play sequentially!

## Most Likely Culprit

**The packets are PLANAR (separate L/R), not INTERLEAVED!**

Current code assumes interleaved: LRLRLRLR...
But radio might send: LLLLLL... then RRRRRR...

This would explain:
- Why mono works (no interleaving needed)
- Why stereo crackles (wrong channel order)
- Why peaks are worse (more data = more obvious)
- Why removing duplication helped but didn't fix

## Next Steps

1. Examine packet headers (bytes 0-23) to find channel indicator
2. Test if packets alternate L/R or come in L/L/R/R pairs
3. Implement proper interleaving if needed
4. Add jitter detection
5. Check for clipping

Take your time with family - I'll be ready when you return! 🎯
