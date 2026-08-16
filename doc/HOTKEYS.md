# kappanhang Hotkey Reference

## General

| Key | Action |
|-----|--------|
| `?` | Show this help |
| `i` | Show status info |
| `q` / `Q` | Quit |

## Power

| Key | Action |
|-----|--------|
| `P` | Power on (wake from standby) |
| `X` | Power off (send to standby) |

## Frequency

| Key | Action |
|-----|--------|
| `→` / `←` | Frequency +/- by current tuning step |
| `>` / `<` | Frequency +/- 1 MHz |
| `}` / `{` | Tuning step next / prev |
| `F` _freq_ Enter | Set MAIN frequency in Hz (e.g. `F 14200000` → 14.200.000 Hz). Supports dot notation (e.g. `F 14.200` → 14.200.000 Hz). Backspace/DEL to edit. Press Esc to cancel. |
| `F A` _freq_ Enter | Set MAIN frequency (explicit, same as `F` _freq_). `F M` is also accepted. |
| `F S` _freq_ Enter | Set SUB frequency (dual RX radios only). `F B` is also accepted. Example: `F S 14.201` |
| `F` Enter | Show current frequency/mode/filter |

**Tracking**: When tracking is enabled (`V T`), setting MAIN with `F` will automatically move SUB by the same amount, preserving the offset.

Tuning steps (ICOM standard, selectable with `{`/`}`):

| Step | Hz |
|------|----|
| 0 | 1 Hz |
| 1 | 10 Hz |
| 2 | 100 Hz |
| 3 | 500 Hz |
| 4 | 1 kHz |
| 5 | 2.5 kHz |
| 6 | 5 kHz |
| 7 | 9 kHz |
| 8 | 10 kHz |
| 9 | 12.5 kHz |
| 10 | 20 kHz |
| 11 | 25 kHz |
| 12 | 50 kHz |
| 13 | 100 kHz |

## Band

| Key | Action |
|-----|--------|
| `↑` / `↓` | Band next / prev |

## Mode & Filter

| Key | Action |
|-----|--------|
| `M` _name_ Enter | Set mode by name prefix. Matches case-insensitively against: `LSB` `USB` `AM` `CW` `CW-R` `RTTY` `RTTY-R` `FM` `WFM` `DV`. Type enough letters to be unique; the mode is auto-confirmed as soon as the input is unambiguous and complete. Examples: `M U` → USB, `M CW` → CW, `M CW-` → CW-R, `M R` → RTTY. Press Esc to cancel. |
| `f` | Cycle filter (FIL1 / FIL2 / FIL3) |
| `d` | Cycle data mode (off / D1 / D2 / D3) |

## MOD Input

| Key | Action |
|-----|--------|
| `I` _name_ Enter | Set MOD input source by name prefix. Matches against: `MIC` `ACC` `MIC+ACC` `USB` `LAN`. Same prefix-match and auto-complete behaviour as mode selection. Press Esc to cancel. |
| `I` Enter | Query and display current MOD input source |

Examples:

| Input | Result |
|-------|--------|
| `I L` Enter | LAN (unique prefix, hint auto-fills `AN`) |
| `I U` Enter | USB (unique prefix, hint auto-fills `SB`) |
| `I A` Enter | ACC (unique prefix, hint auto-fills `CC`) |
| `I M` Enter | MIC (first match; Enter confirms) |
| `I M` `+` Enter | MIC+ACC (`+` after MIC hint extends to MIC+ACC) |

**Sticky behaviour**: MOD input set via this hotkey is *not* restored on
shutdown. kappanhang normally switches to LAN on connect and restores the
original setting on a clean exit. When the user explicitly sets a value
with `I`, that choice persists — even through a clean shutdown. This is
useful after a crash has left the radio on LAN: reconnect, press `I M`
Enter (or whichever source was originally in use), and it will stay set.

## Audio

| Key | Action |
|-----|--------|
| `l` | Toggle audio monitor (listen on/off) |
| `k` | Toggle RX audio source (rig <-> KiwiSDR) |
| Space | Toggle TX/RX (PTT) |

### KiwiSDR RX Source

When a KiwiSDR is configured via `--kiwi-host` (see COMMANDLINE.md),
pressing `k` switches the RX audio path between the rig's own RS-BA1
audio and a remote KiwiSDR receiver. The Kiwi is retuned automatically
to track the rig's frequency and mode whenever it is the active
source. TX/PTT always uses the rig — the Kiwi is RX-only and is not
affected by transmit.

### TX Speaker Mute (MONI)

By default, the local speaker is **silenced during transmit** to prevent
feedback and reduce distraction during remote operation. When PTT is
released, the speaker is automatically restored to its previous state.

To keep the local speaker active during TX (monitor your own
transmission), start kappanhang with `--moni`:

```bash
./kappanhang -a radio --moni
```

This is equivalent to the MONI (monitor) function found on physical
ICOM transceivers. Useful for confirming that TX audio is reaching
the radio, or when operating with headphones where feedback is not a
concern.

## CW Sending

| Key | Action |
|-----|--------|
| `cw` _text_ Enter | Send CW message. Type `c`, then `w`, then the message text, then Enter. Auto-switches to CW mode if not already in CW/CW-R. |

Valid characters: `A`–`Z`, `0`–`9`, space, `/ ? . - , : ' ( ) = + " @ ^`.
Maximum 30 characters per radio buffer; longer messages are automatically chunked.

## Break-in

| Key | Action |
|-----|--------|
| `bk` `o` | Break-in off (auto-completes "ff") |
| `bk` `s` | Semi break-in (auto-completes "emi") |
| `bk` `f` | Full break-in (auto-completes "ull") |

Type `b`, then `k`, then the first letter of the setting. The command
auto-completes and executes immediately on unique match. Press Escape to cancel.

## TX Power

| Key | Action |
|-----|--------|
| `+` / `-` | TX power +1% / -1% |
| `0`–`9` | TX power 0–90% (in steps of 10%) |
| `)` | TX power 100% |

## RF Gain

| Key | Action |
|-----|--------|
| `G +` / `G -` | RF gain +1% / -1%. Press `G`, then `+` or `-`. ESC to cancel. |

## Squelch

| Key | Action |
|-----|--------|
| `S +` / `S -` | Squelch +/-. Press `S`, then `+` or `-`. ESC to cancel. |

## Noise Control

| Key | Action |
|-----|--------|
| `N R` | Toggle noise reduction. Press `N`, then `R`. |
| `N R +` | Noise reduction ON. Press `N`, then `R`, then `+`. |
| `N R -` | Noise reduction OFF. Press `N`, then `R`, then `-`. |
| `N B` | Toggle noise blanker. Press `N`, then `B`. |
| `N B +` | Noise blanker ON. Press `N`, then `B`, then `+`. |
| `N B -` | Noise blanker OFF. Press `N`, then `B`, then `-`. |

## VFO & Receiver Selection

All VFO and dual receiver functions are under the `V` command mode:

| Key | Action |
|-----|--------|
| `V A` | Select VFO A (or Main receiver on dual RX radios) |
| `V B` | Select VFO B (or Sub receiver on dual RX radios) |
| `V M` | Select Main receiver (same as `V A` for now) |
| `V S` | Select Sub receiver (same as `V B` for now) |
| `V D` | Toggle dualwatch (sub receiver on/off) |
| `V T` | Toggle main/sub tracking (sub follows main with fixed offset) |
| `V X` | Exchange main/sub frequencies |
| `V =` | Set sub frequency = main frequency (software-side, resets tracking offset to 0) |
| `V E` | Equalize: radio copies main freq + mode + filter to sub (CI-V `0x07 0xB1`) |
| `V P` | Toggle split (off → on → dup- → dup+) |

**Note**: `V A/B` and `V M/S` are currently identical. Future versions will differentiate based on radio model (dual RX radios with Main/Sub vs VFO A/B radios).

## Receiver

| Key | Action |
|-----|--------|
| `p` | Toggle preamp (off / 1 / 2) |
| `a` | Toggle AGC (slow / mid / fast) |

## Antenna Tuner

| Key | Action |
|-----|--------|
| `t` | Toggle antenna tuner on/off |
| `T` | Enable tuner and start tune cycle |

## HF Propagation

kappanhang can display current HF propagation conditions and solar weather data by running the `hf-propagation.sh` script.

### Basic Usage

| Key | Action |
|-----|--------|
| `W` | Show all propagation data (default) |
| `W ?` | Show help |

### Section Selection

After pressing `W`, you can select specific sections to display:

| Second Key | Section |
|------------|---------|
| `U` | UTC Time |
| `G` | Geomagnetic Indices (Kp/A) |
| `N` | NOAA Space Weather Scales (R/S/G) |
| `I` | Solar Indices (SFI, sunspots) |
| `W` | Solar Wind (speed, density, Bt/Bz) |
| `H` | HF Band Conditions (N0NBH) |
| `S` | Ionosonde — Dourbes (DB049) |
| `P` | Propagation Spots (WSPR, PSKReporter, DXWatch) |
| `Q` | Quick HF Assessment |

### Combining Sections

Multiple sections can be combined by pressing multiple keys:

| Input | Result |
|-------|--------|
| `W` Space/Enter | All sections (same as `-A`) |
| `W U` Space/Enter | UTC time only |
| `W U H` Space/Enter | UTC time + HF band conditions |
| `W G N` Space/Enter | Geomagnetic indices + NOAA scales |
| `W P` Space/Enter | Propagation spots only |
| `W H P Q` Space/Enter | HF bands + spots + assessment |

Press **Space** or **Enter** to execute with the accumulated flags. Press **ESC** to cancel.

### Examples

```
W          → Shows all propagation data (executes immediately or after timeout)
W U        → Shows UTC time only
W U H      → Shows UTC time and HF band conditions
W P        → Shows propagation spots (WSPR, PSKReporter, DXWatch)
W H P      → Shows HF band conditions and propagation spots
W G N I    → Shows geomag indices, NOAA scales, and solar indices
W ?        → Shows help for hf-propagation.sh
```

### Data Sources

- **NOAA SWPC** — Solar flux, Kp index, A index, solar wind, geomagnetic scales
- **N0NBH (hamqsl.com)** — Real-time HF band conditions
- **GIRO DIDBase** — Dourbes ionosonde (DB049) foF2 and MUF(3000)
- **WSPR (wsprnet.org)** — Weak Signal Propagation Reporter beacon network
- **PSKReporter** — Real-time FT8/CW/digital mode reception reports
- **DXWatch** — DX cluster spots

### Requirements

The script requires:
- `curl` for fetching data
- `awk` for parsing
- Network access to NOAA SWPC, hamqsl.com, and lgdc.uml.edu

Script location: `/usr/local/bin/hf-propagation.sh` (installed alongside kappanhang)

## Standby Mode

When the radio is in standby (or audio has timed out), only these keys are active:

| Key | Action |
|-----|--------|
| `R` | Reconnect (try last known CI-V address) |
| `P` | Power on (send power-on command) |
| `q` / `Q` | Quit |
| `?` | Show help |

Use `R` first if the radio may still be on but stopped streaming audio (e.g. after idle timeout). Use `P` if the radio is actually powered off.

## Command Mode Summary

kappanhang uses command modes for grouped functionality. Press the command key, then the action key:

| Command | Actions |
|---------|---------|
| `F` | Frequency entry: `F 14.200` Enter → set MAIN frequency, `F S 14.201` Enter → set SUB frequency. `A`/`M` = MAIN, `S`/`B` = SUB. |
| `M` | Mode selection: `M USB` Enter → set mode |
| `I` | MOD input: `I LAN` Enter → set MOD source. `I M` Enter → MIC, `I M +` Enter → MIC+ACC. Sticky (survives shutdown). |
| `S` | Squelch: `S +` or `S -` → adjust squelch |
| `G` | RF Gain: `G +` or `G -` → adjust RF gain |
| `N` | Noise control: `N R` (toggle NR), `N R +` (NR on), `N R -` (NR off), `N B` (toggle NB), `N B +` (NB on), `N B -` (NB off) |
| `V` | VFO/Receiver: `V A/B/M/S` (select), `V D` (dualwatch), `V T` (tracking), `V X` (exchange), `V =` (set equal), `V E` (equalize), `V P` (split) |
| `cw` | CW sending: `cw PA3MET 5NN N4` Enter → send CW message. Max 30 chars per buffer; longer messages are chunked. Auto-switches to CW mode. |
| `bk` | Break-in: `bk o` → off, `bk s` → semi, `bk f` → full. Auto-completes on first unique letter. |
| `W` | HF propagation: `W` → all sections, `W U` → time, `W H` → bands, `W P` → spots, `W G N` → geomag+NOAA, `W ?` → help. Space/Enter executes, ESC cancels. |

All command modes can be cancelled with `ESC`.
