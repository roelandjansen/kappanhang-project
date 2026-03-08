# Building kappanhang

Complete build instructions for all supported platforms.

## Quick Build

```bash
# Install dependencies
make clean && make

# Run
./kappanhang -a <radio-ip>
```

That's it! The Makefile auto-detects available audio backends.

---

## Dependencies

### Debian / Ubuntu

```bash
# Required
sudo apt install build-essential libpulse-dev

# Optional (for --rtaudio support)
sudo apt install librtaudio-dev
```

### SUSE / openSUSE

```bash
# Required
sudo zypper install gcc make libpulse-devel

# Optional (for --rtaudio support)
sudo zypper install librtaudio-devel
```

### Fedora / RHEL

```bash
# Required
sudo dnf install gcc make pulseaudio-libs-devel

# Optional (for --rtaudio support)
sudo dnf install rtaudio-devel
```

---

## Build Process

The Makefile automatically detects which audio backends are available:

**If RtAudio is installed:**
```
Building with BOTH PulseAudio + RtAudio backends
Binary includes both, selectable via --rtaudio flag
```

**If RtAudio is NOT installed:**
```
RtAudio not found - building PulseAudio-only version
Install librtaudio-devel (SUSE) or librtaudio-dev (Debian) for dual backend support
```

### Build Commands

```bash
# Clean build
make clean && make

# Install to /usr/local/bin (uses sudo)
make install

# Uninstall
make uninstall

# Create source tarball
make dist
```

---

## Verify Build

### Check which backends were compiled in

```bash
# Run with verbose logging
./kappanhang -a radio -v 2>&1 | head -20
```

Look for:
```
audio_queue_play called: len=XXX, backend=PulseAudio
```

Or with `--rtaudio`:
```
audio_queue_play called: len=XXX, backend=RtAudio
```

### Check linked libraries

```bash
ldd ./kappanhang | grep -E 'pulse|rtaudio'
```

**PulseAudio-only build:**
```
libpulse-simple.so.0 => /usr/lib/libpulse-simple.so.0
libpulse.so.0 => /usr/lib/libpulse.so.0
```

**Dual backend build:**
```
libpulse-simple.so.0 => /usr/lib/libpulse-simple.so.0
libpulse.so.0 => /usr/lib/libpulse.so.0
librtaudio.so.6 => /usr/lib64/librtaudio.so.6
```

---

## Platform-Specific Notes

### SUSE / openSUSE

**Package naming:**
- Development: `librtaudio-devel` (not `-dev`)
- Runtime: `librtaudio6`

**Library location:**
- 64-bit: `/usr/lib64/librtaudio.so`
- Headers: `/usr/include/rtaudio/RtAudio.h`

**Check installation:**
```bash
rpm -qa | grep rtaudio
rpm -ql librtaudio-devel | grep -E '\.(h|so)'
```

### Debian / Ubuntu

**Package naming:**
- Development: `librtaudio-dev`
- Runtime: `librtaudio6`

**Library location:**
- `/usr/lib/x86_64-linux-gnu/librtaudio.so`
- Headers: `/usr/include/rtaudio/RtAudio.h`

**Check installation:**
```bash
dpkg -l | grep rtaudio
dpkg -L librtaudio-dev | grep -E '\.(h|so)'
```

---

## Troubleshooting Builds

### "RtAudio not found" during build

**Symptom:**
```
RtAudio not found - building PulseAudio-only version
```

**Solution:**
```bash
# Install RtAudio
sudo zypper install librtaudio-devel  # SUSE
sudo apt install librtaudio-dev       # Debian

# Rebuild
make clean && make
```

### "pulse/simple.h: No such file or directory"

**Symptom:**
```
audio_stream.h:10:10: fatal error: pulse/simple.h: No such file or directory
```

**Solution:**
```bash
# Install PulseAudio development headers
sudo zypper install libpulse-devel  # SUSE
sudo apt install libpulse-dev       # Debian

# Rebuild
make clean && make
```

### "librtaudio.so: cannot open shared object file"

**Symptom:**
```bash
./kappanhang: error while loading shared libraries: librtaudio.so.6: 
cannot open shared object file: No such file or directory
```

**Solution:**
```bash
# Install RtAudio runtime library
sudo zypper install librtaudio6      # SUSE
sudo apt install librtaudio6         # Debian
```

Or add library path temporarily:
```bash
export LD_LIBRARY_PATH=/usr/lib64:$LD_LIBRARY_PATH  # SUSE
export LD_LIBRARY_PATH=/usr/lib/x86_64-linux-gnu:$LD_LIBRARY_PATH  # Debian
./kappanhang -a radio
```

### Compiler warnings

Some warnings are expected during compilation. These can be ignored:
- `-Wunused-parameter` warnings in callback functions
- `-Wformat` warnings for non-literal format strings (safe in this context)

Critical errors (build failures) indicate missing dependencies.

---

## Advanced Build Options

### Cross-compilation

Not officially supported, but should work with appropriate cross-toolchain:

```bash
CC=arm-linux-gnueabihf-gcc \
CXX=arm-linux-gnueabihf-g++ \
make clean && make
```

### Static linking

Not supported by default due to PulseAudio dependencies. For static builds, consider:
- Building without PulseAudio (requires modifying source)
- Using ALSA directly (future feature)

### Debug builds

Debug symbols are included by default (`-g` flag). To add more debugging:

```bash
make clean
make CFLAGS="-Wall -Wextra -g -O0 -DDEBUG"
```

---

## Build System Details

### Makefile Structure

```makefile
# Auto-detects RtAudio
USE_RTAUDIO detection → pkg-config or common paths

# Sets appropriate flags
CFLAGS  += -DUSE_RTAUDIO (if found)
LDFLAGS += -lpulse-simple -lpulse (-lrtaudio if found)

# Compiles sources
*.c  → gcc with CFLAGS
*.cpp → g++ with CXXFLAGS (only audio_rtaudio.cpp)
```

### Source Files

**Always compiled:**
- All `.c` files (main, args, audio_stream, etc.)

**Conditionally compiled:**
- `audio_rtaudio.cpp` - only if `USE_RTAUDIO=1`

### Output

```
Binary: kappanhang
Size: ~150KB (PulseAudio-only) or ~200KB (dual backend)
Strips: No (debug symbols included for better stack traces)
```

---

## Installation

### System-wide install

```bash
make install
```

Installs to `/usr/local/bin/kappanhang` (uses sudo internally).

### Custom install location

```bash
make PREFIX=/opt/kappanhang install
```

### Uninstall

```bash
make uninstall
```

---

## Source Distribution

Create a source tarball for distribution:

```bash
make dist
```

Creates `kappanhang-project.tar.gz` containing all source files, excluding build artifacts.

---

## Next Steps

After building:
1. Test basic connection: `./kappanhang -a <radio-ip>`
2. Try RtAudio backend: `./kappanhang -a <radio-ip> --rtaudio`
3. Enable stereo: `./kappanhang -a <radio-ip> --rtaudio --stereo`

See [AUDIO_BACKENDS.md](AUDIO_BACKENDS.md) for backend comparison and tuning.
