# CW Sending

kappanhang supports sending CW (Morse code) messages through the radio's
built-in keyer via the CI-V protocol (command `0x17`).

## Prerequisites

The radio's internal keyer generates the Morse code at the configured
speed — kappanhang sends the text, the radio does the keying.

kappanhang automatically switches the radio to CW mode if it is not
already in CW or CW-R. Break-in (semi or full) should be enabled for
the radio to automatically key the transmitter. Break-in can be set
interactively with the `bk` command.

## Break-in Control

The `bk` hotkey sets the CW break-in mode:

```
bk off       break-in off
bk semi      semi break-in (TX on keying, RX after delay)
bk full      full break-in (QSK — instant RX between elements)
```

Auto-completes after the first unique character: `bk o` → off,
`bk s` → semi, `bk f` → full. The corresponding CI-V command is
`0x16 0x47` with values 0, 1, or 2.

## Command-Line Usage

### One-shot: send a message and exit

```
kappanhang -a pa3met.com --power-on --cw "CQ CQ DE PA3MET K"
```

This connects to the radio, sends the power-on command, waits for the
radio to wake up, sets the keying speed, sends the CW message, waits
for transmission to complete, and exits.

### Full sequence: frequency, tune, and CW

Combine `--freq` and `--tune` to set the operating frequency and run
the antenna tuner before sending CW:

```
kappanhang -a pa3met.com --power-on --freq 14.007.003 --tune --speed 26 --cw cq de pa3met k
```

Execution order is always: power-on → set frequency → tune → CW.
See [COMMANDLINE.md](COMMANDLINE.md) for full frequency notation and
all command-line options.

### Unquoted form

Quoting the message is optional. Trailing words on the command line
are joined with spaces:

```
kappanhang -a pa3met.com --power-on --speed 26 --cw cq cq de pa3met k
```

When using the unquoted form, `--cw` must be the **last option** on
the command line. Place `--speed`, `--beacon`, and other options
before `--cw`. Misplaced options are detected and rejected:

```
Error: option '--speed' found after --cw message text
Place options before --cw, or quote the message: --cw "..."
```

### Beacon mode: repeat at an interval

```
kappanhang -a pa3met.com --power-on --speed 30 --beacon 120 --cw VVV DE PA3MET
```

Sends the message every 120 seconds at 30 WPM. The beacon runs until
interrupted with Ctrl-C.

### Options

| Option | Description | Default |
|--------|-------------|---------|
| `--cw TEXT` | CW message to send. Required for CW mode. | — |
| `--speed WPM` | Keying speed in words per minute. Range: 6–48. | 30 |
| `--beacon INTERVAL` | Repeat interval. Plain number = seconds, `m` suffix = minutes, `h` suffix = hours. Range: 5 seconds to 86400 seconds (1 day). | — (one-shot) |

The `--cw` option implies exit after sending (unless `--beacon` is used).
Combine with `--power-on` to wake the radio first.

### Interval examples

| Value | Seconds |
|-------|---------|
| `120` | 120 |
| `2m` | 120 |
| `1h` | 3600 |
| `30` | 30 |
| `5m` | 300 |

## Interactive Usage

While connected, type `cw` followed by the message text and press Enter:

```
cw PA3MET 5NN N4
```

This sends the message immediately. The `cw` command is a two-key
sequence: press `c`, then `w`, then type the message. Press Escape
to cancel.

## Character Set

The following characters are accepted by the ICOM CI-V CW command:

| Category | Characters |
|----------|-----------|
| Letters | A–Z (lowercase auto-converted to uppercase) |
| Digits | 0–9 |
| Space | word separator |
| Punctuation | `/ ? . - , : ' ( ) = + " @ ^` |

The `^` character transmits with no inter-character spacing (useful for
prosigns like AR, SK, BT).

## Buffer Limits

The radio accepts a maximum of 30 characters per CI-V CW message
packet. Messages longer than 30 characters are automatically split
into chunks and sent sequentially with timing delays between them.

To stop a CW transmission in progress, the radio can be sent a stop
command (`0xFF`). In interactive mode, pressing Escape during CW
command entry cancels before sending.

## CI-V Protocol Details

| Function | CI-V Command | Notes |
|----------|-------------|-------|
| Send CW | `0x17` + ASCII data | Max 30 bytes of message data |
| Stop CW | `0x17 0xFF` | Stops keying immediately |
| Set speed | `0x14 0x0C` + BCD value | `0x0000` = 6 WPM, `0x0255` = 48 WPM |
| Set break-in | `0x16 0x47` + value | `0x00` = off, `0x01` = semi, `0x02` = full |
| Set mode | `0x06` + mode + filter | CW = `0x03`, CW-R = `0x07` |

The speed register uses ICOM's standard BCD encoding where the decimal
value 0–255 is linearly mapped to 6–48 WPM.

## Supported Radios

All ICOM radios that support CI-V command `0x17` can use this feature.
This includes the IC-705, IC-7300, IC-7300 Mark II, IC-7610, IC-7760,
IC-7851, IC-9700, and IC-905.
