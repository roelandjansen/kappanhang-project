# RtAudio Build Instructions for openSUSE/SUSE

## Install RtAudio on SUSE

```bash
# Install RtAudio development package
sudo zypper install librtaudio-devel

# Verify installation
rpm -ql librtaudio-devel | grep -E '\.(h|so)'
```

Expected files:
- `/usr/include/rtaudio/RtAudio.h`
- `/usr/include/rtaudio/rtaudio_c.h`
- `/usr/lib64/librtaudio.so` (or `/usr/lib/librtaudio.so`)

## Build kappanhang with RtAudio

```bash
cd kappanhang

# Clean previous builds
make -f Makefile.rtaudio clean

# Build with RtAudio
make -f Makefile.rtaudio USE_RTAUDIO=1
```

Expected output:
```
Building with RtAudio backend
RtAudio pkg-config not found, trying common paths...
Found RtAudio at /usr/include/rtaudio/
gcc -Wall -Wextra ... -DUSE_RTAUDIO -DRTAUDIO_SYSTEM_HEADER ...
g++ -Wall -Wextra ... -DUSE_RTAUDIO -DRTAUDIO_SYSTEM_HEADER ...
```

## Verify RtAudio backend

```bash
./kappanhang -a <radio_ip> -v 2>&1 | grep -i audio
```

Look for:
```
[timestamp] audio: using RtAudio backend
[timestamp] rtaudio: opening device 'default'
[timestamp] rtaudio: stream started (buffer=256 frames, rate=48000 Hz, channels=1)
```

## Test stereo mode

```bash
# Start with stereo
./kappanhang -a <radio_ip> -S

# Enable dual watch on radio (w hotkey)
# Listen for clean stereo separation (no hickups)
```

## Troubleshooting

### "RtAudio not found" error

Check installation:
```bash
rpm -qa | grep rtaudio
ls -l /usr/include/rtaudio/
ls -l /usr/lib*/librtaudio.so
```

If missing:
```bash
sudo zypper install librtaudio-devel
```

### Library not found at runtime

```bash
ldd ./kappanhang | grep rtaudio
```

If shows "not found", add library path:
```bash
export LD_LIBRARY_PATH=/usr/lib64:$LD_LIBRARY_PATH
./kappanhang -a <radio_ip>
```

Or install runtime package:
```bash
sudo zypper install librtaudio6
```

### Compile error: "rtaudio/RtAudio.h not found"

The Makefile should auto-detect. If it fails, manually check:
```bash
ls /usr/include/rtaudio/RtAudio.h
```

If file exists but compile fails, try:
```bash
make -f Makefile.rtaudio USE_RTAUDIO=1 RTAUDIO_CFLAGS="-I/usr/include -DRTAUDIO_SYSTEM_HEADER" RTAUDIO_LDFLAGS="-lrtaudio"
```

## Switch back to PulseAudio

```bash
make -f Makefile.rtaudio clean
make -f Makefile.rtaudio
```

## ALSA Configuration (Optional)

For lowest latency, configure ALSA directly:

Edit `~/.asoundrc`:
```
pcm.!default {
    type hw
    card 0
    device 0
}

ctl.!default {
    type hw
    card 0
}
```

Find your card number:
```bash
aplay -l
```

## Performance Tips

### Reduce buffer size for lower latency

Edit `audio_rtaudio.cpp` line ~160:
```cpp
unsigned int bufferFrames = 128;  // Lower = less latency, higher CPU
```

Rebuild:
```bash
make -f Makefile.rtaudio clean
make -f Makefile.rtaudio USE_RTAUDIO=1
```

### CPU governor for real-time audio

```bash
# Check current governor
cat /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor

# Set to performance (temporary)
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor
```

### Real-time priority (advanced)

Add to `/etc/security/limits.conf`:
```
@audio   -  rtprio     95
@audio   -  memlock    unlimited
```

Add your user to audio group:
```bash
sudo usermod -aG audio $USER
```

Logout and login for changes to take effect.

## SUSE-specific Notes

- Package name: `librtaudio-devel` (not `librtaudio-dev`)
- Library typically in `/usr/lib64/` on 64-bit SUSE
- ALSA backend is default on SUSE (good for RtAudio)
- PulseAudio may conflict - consider disabling for lowest latency

## Disable PulseAudio (Optional)

For absolute lowest latency, disable PulseAudio:

```bash
# Stop PulseAudio
systemctl --user stop pulseaudio.socket
systemctl --user stop pulseaudio.service

# Disable autostart
systemctl --user mask pulseaudio.socket
systemctl --user mask pulseaudio.service
```

**Warning**: This disables audio for other applications. Only do this on dedicated radio computer.

To re-enable:
```bash
systemctl --user unmask pulseaudio.socket
systemctl --user unmask pulseaudio.service
systemctl --user start pulseaudio.socket
```

## Package Information

Check installed version:
```bash
rpm -qi librtaudio-devel
rpm -qi librtaudio6
```

Search for RtAudio packages:
```bash
zypper search rtaudio
```

## Compilation Flags Used

When building with RtAudio on SUSE, these flags are automatically added:

```
CXXFLAGS: -DUSE_RTAUDIO -DRTAUDIO_SYSTEM_HEADER -I/usr/include
LDFLAGS:  -lrtaudio -lstdc++
```

The `-DRTAUDIO_SYSTEM_HEADER` tells the code to use:
```cpp
#include <rtaudio/RtAudio.h>  // SUSE location
```

Instead of:
```cpp
#include <RtAudio.h>          // Source build location
```
