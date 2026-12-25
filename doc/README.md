# kappanhang

**Control ICOM radios over the network via RS-BA1 protocol**

C port of the original Go implementation by **nonoo** (github.com/nonoo/kappanhang), by **Roeland Jansen (PA3MET)** with assistance from **Claude (Anthropic)**.

## Features

- ✅ Connect to ICOM transceivers over LAN (RS-BA1/CI-V protocol)
- ✅ **Dual audio backend support** - PulseAudio or RtAudio (runtime selection)
- ✅ Real-time CI-V control with auto-address detection
- ✅ **Stereo audio** for Dual Watch (L=Main RX, R=Sub RX)
- ✅ **TX speaker mute** with optional MONI (keep local speaker active during TX)
- ✅ Interactive hotkeys for frequency, mode, VFO control
- ✅ Rigctld compatibility (Hamlib integration)
- ✅ Virtual serial port for CAT control
- ✅ Antenna tuner control with live status
- ✅ Model-specific band tables (IC-705, IC-7610, IC-7851, IC-7300, IC-9700)

## Quick Start

```bash
# Install dependencies (Debian/Ubuntu)
sudo apt install libpulse-dev librtaudio-dev build-essential

# Install dependencies (SUSE/openSUSE)
sudo zypper install libpulse-devel librtaudio-devel gcc make

# Build
make clean && make

# Connect to radio
./kappanhang -a <radio-ip-address>

# With RtAudio backend (lower latency, recommended for stereo)
./kappanhang -a <radio-ip-address> --rtaudio --stereo
```

## Audio Backends

kappanhang supports **two audio backends**, selectable at runtime:

**PulseAudio** (default)
- Works on all Linux systems
- Standard latency (~100ms)
- Automatically selected if no `--rtaudio` flag

**RtAudio** (recommended for stereo)
- Lower latency (~43ms with 2048-frame buffer)
- Fixes network jitter issues in stereo mode
- Requires `librtaudio-dev` / `librtaudio-devel`
- Enable with `--rtaudio` flag

See [doc/AUDIO_BACKENDS.md](doc/AUDIO_BACKENDS.md) for detailed comparison and troubleshooting.

## Compatible Radios

Tested and working:
- IC-705
- IC-7300 Mark II
- IC-7610
- IC-7760
- IC-7851
- IC-905
- IC-9700

Note: All models require RS-BA1 network capability. USB-only models (e.g. original IC-7300) are not supported.

See [doc/COMPATIBLE_RIGS.md](doc/COMPATIBLE_RIGS.md) for full list and CI-V addresses.

## Command-Line Options

```
Usage: kappanhang [OPTIONS]

Options:
  -h, --help                  Display help message
  -v, --verbose               Enable verbose (debug) logging
  -q, --quiet                 Disable logging
  -a, --address ADDR          Connect to address (ip/hostname) [REQUIRED]
  -u, --username USER         Username (default: beer)
  -p, --password PASS         Password (default: beerbeer)
  -c, --civ-address ADDR      CI-V address in hex (default: auto-detect)
  -P, --port PORT             Base UDP port (default: 50001)
                              Control=PORT, Serial=PORT+1, Audio=PORT+2
  -t, --serial-tcp-port PORT  Expose serial port on TCP (default: 4533)
  -s, --enable-serial-device  Expose serial port as virtual serial device
  -r, --rigctld-port PORT     TCP port for rigctld (default: 4532)
      --bind ADDR             IPv4 listen address for rigctld and serial TCP
                              (default: 127.0.0.1; 0.0.0.0 = all interfaces)
  -e, --exec CMD              Execute command when connected
  -o, --exec-serial CMD       Execute command when virtual serial port created
  -i, --log-interval MS       Status bar interval in ms (default: 100)
  -d, --set-data-tx           Automatically enable data mode on TX
  -m, --model MODEL           Radio model override (705, 7610, 7851, 9700)
      --power-on              Connect, send power-on command, then exit
      --power-off             Connect, send power-off/standby command, then exit
      --stereo                Request stereo audio (L=Main, R=Sub; requires Dual Watch)
      --rtaudio               Use RtAudio backend (lower latency, fixes jitter)
```

## Keyboard Shortcuts

Interactive control via hotkeys (when connected):

| Key | Action |
|-----|--------|
| `?` | Show help |
| `i` | Show status info |
| `q` / `Q` | Quit |
| `P` / `X` | Power on / off (standby) |
| `F` _freq_ Enter | Set frequency (e.g. `F 14.200`). `A`/`M`=main, `S`/`B`=sub |
| `F` Enter | Show current frequency/mode/filter |
| `M` _name_ Enter | Set mode by name prefix (e.g. `M U` → USB) |
| `f` | Cycle filter (FIL1/FIL2/FIL3) |
| `d` | Cycle data mode (off/D1/D2/D3) |
| `→` / `←` | Frequency +/- by tuning step |
| `↑` / `↓` | Band next / prev |
| `>` / `<` | Frequency +/- 1 MHz |
| `}` / `{` | Tuning step next / prev |
| `l` | Toggle audio monitor (listen) |
| Space | Toggle TX/RX (PTT) |
| `p` | Toggle preamp |
| `a` | Toggle AGC |
| `+` / `-` | TX power +/- |
| `V` | VFO/receiver commands (`V A/B/M/S/D/T/X/=/E/P`) |
| `t` / `T` | Antenna tuner toggle / tune cycle |

See [doc/HOTKEYS.md](doc/HOTKEYS.md) for full list including RF gain, squelch, noise control, and VFO details.

## Examples

```bash
# Basic connection
./kappanhang -a 192.168.1.100

# Stereo audio with RtAudio backend
./kappanhang -a ic7851.local --stereo --rtaudio

# Custom ports with verbose logging
./kappanhang -a radio -P 50010 -v

# Enable virtual serial device
./kappanhang -a radio -s

# Power control (connect, send command, exit)
./kappanhang -a radio --power-on
./kappanhang -a radio --power-off

# Set frequency and tune
./kappanhang -a radio --freq 14.007.003 --tune

# Full CW sequence: power on, set freq, tune, send CW
./kappanhang -a radio --power-on --freq 14.007 --tune --speed 26 --cw cq de pa3met k

# CW beacon every 2 minutes
./kappanhang -a radio --power-on --freq 14.007 --speed 30 --beacon 2m --cw vvv de pa3met
```

See [doc/COMMANDLINE.md](doc/COMMANDLINE.md) for the full command-line reference.

## Building from Source

See [doc/BUILDING.md](doc/BUILDING.md) for detailed build instructions, including:
- Dependency installation for Debian/Ubuntu, SUSE/openSUSE
- Building with/without RtAudio
- Installation to system path

## Documentation

- **[BUILDING.md](doc/BUILDING.md)** - Build instructions and dependencies
- **[SUSE_BUILD.md](doc/SUSE_BUILD.md)** - SUSE/openSUSE-specific build notes
- **[COMMANDLINE.md](doc/COMMANDLINE.md)** - Command-line reference (one-shot operations, freq, tune, CW)
- **[CW_SENDING.md](doc/CW_SENDING.md)** - CW sending (CLI and interactive, character set, break-in)
- **[AUDIO_BACKENDS.md](doc/AUDIO_BACKENDS.md)** - PulseAudio vs RtAudio guide
- **[HOTKEYS.md](doc/HOTKEYS.md)** - Complete keyboard shortcut reference
- **[COMPATIBLE_RIGS.md](doc/COMPATIBLE_RIGS.md)** - Supported radio models and CI-V addresses
- **[MODELS_SUPPORTED.md](doc/MODELS_SUPPORTED.md)** - Detailed model capabilities and detection
- **[FREQUENCY_SUPPORT.md](doc/FREQUENCY_SUPPORT.md)** - Per-model frequency validation ranges
- **[FILE_DESCRIPTIONS.md](doc/FILE_DESCRIPTIONS.md)** - Source file overview

## Troubleshooting

**Audio crackling in stereo mode?**
→ Use `--rtaudio` flag and see [doc/AUDIO_BACKENDS.md](doc/AUDIO_BACKENDS.md)

**Connection refused?**
→ Verify radio IP, check firewall, ensure RS-BA1 server is enabled on radio

**CI-V address not detected?**
→ Use `-c 0x<address>` to specify manually (e.g., `-c 0x8e` for IC-7851)

See [doc/AUDIO_BACKENDS.md](doc/AUDIO_BACKENDS.md) for more audio troubleshooting.

## Development

Contributions welcome! See [doc/FILE_DESCRIPTIONS.md](doc/FILE_DESCRIPTIONS.md) for source code structure.

## License

GPL-3.0 License - see [LICENSE](LICENSE) file for details.

## Credits

- **Original Go implementation**: nonoo (github.com/nonoo/kappanhang)
- **C port**: Roeland Jansen (PA3MET)
- **RtAudio integration & debugging**: Claude (Anthropic)

## Links

- Original project: https://github.com/nonoo/kappanhang
- ICOM RS-BA1 protocol documentation: (internal)
