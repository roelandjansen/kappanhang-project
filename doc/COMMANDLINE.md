# Command-Line Reference

kappanhang supports both interactive operation (connect and control
via hotkeys) and one-shot command-line operation (connect, execute
a sequence of actions, exit).

## Connection

Every invocation requires `--address` (or `-a`):

```
kappanhang -a 192.168.1.100
kappanhang -a ic7851.local
kappanhang -a pa3met.com
```

### Lost connection

When the radio stops answering for 15 seconds, or ends the session itself,
kappanhang reconnects: up to 10 attempts in about 4 minutes, waiting 2, 4,
8, 16 and then 30 seconds. Press `q` to stop.

- TX is released, also on the new connection. It is never resumed.
- `--power-on` and `--power-off` are not sent again.
- The MOD source is restored at exit to what it was before the first connection.

It exits without reconnecting when another client takes the session over,
when the login is refused, or after the radio was switched off from kappanhang.

## One-Shot Operations

One-shot options connect to the radio, execute the requested actions
in order, and exit. They can be combined freely:

```
kappanhang -a host --power-on --freq 14.007.003 --tune --speed 26 --cw cq de pa3met k
```

Execution order is always: **power-on → set frequency → tune → send CW**.
Options can appear in any order on the command line, except that the
unquoted form of `--cw` must be last (see below).

### Power Control

| Option | Description |
|--------|-------------|
| `--power-on` | Send power-on command, wait for radio to wake |
| `--power-off` | Send power-off/standby command |
| `--exit` | Disconnect immediately after power command |

Without `--exit`, `--power-off` stays connected (the radio enters
standby and the status line shows "press P to power on, q to quit").

### Frequency

| Option | Description |
|--------|-------------|
| `--freq FREQ` | Set the main VFO frequency |

The frequency uses the same notation as the interactive `F` command.
Each dot separates a 3-digit group. The last group is right-padded
with zeros. Missing trailing groups are filled with `000`.

| Input | Result |
|-------|--------|
| `14.007.003` | 14 007 003 Hz |
| `14.007` | 14 007 000 Hz |
| `14.` | 14 000 000 Hz |
| `14007003` | 14 007 003 Hz (plain integer, no dots) |
| `3.630` | 3 630 000 Hz |
| `1.298.375.000` | 1 298 375 000 Hz (IC-9700 23cm) |

The frequency is validated against the detected radio model. If it
falls outside the radio's TX range, the command aborts with an error.

### Antenna Tuner

| Option | Description |
|--------|-------------|
| `--tune` | Run a full antenna tuner cycle |

Requires `--freq` (the tuner needs to know the operating frequency).
kappanhang starts the tuner cycle and waits up to 30 seconds for it
to complete before proceeding.

### CW Sending

| Option | Description | Default |
|--------|-------------|---------|
| `--cw TEXT` | CW message to send | — |
| `--speed WPM` | Keying speed (6–48 WPM) | 30 |
| `--beacon INTERVAL` | Repeat at interval | — (one-shot) |

The radio is automatically switched to CW mode if not already in
CW or CW-R. See [CW_SENDING.md](CW_SENDING.md) for character set,
buffer limits, break-in control, and interactive usage.

#### Unquoted messages

Quoting the `--cw` argument is optional. Trailing words are joined
with spaces:

```
kappanhang -a host --cw cq cq de pa3met k
```

is equivalent to:

```
kappanhang -a host --cw "cq cq de pa3met k"
```

When using the unquoted form, `--cw` **must be the last option** on
the command line. Place `--speed`, `--beacon`, `--freq`, `--tune`,
and other options before `--cw`. Misplaced options are detected:

```
Error: option '--speed' found after --cw message text
Place options before --cw, or quote the message: --cw "..."
```

#### Beacon interval

The `--beacon` option accepts plain seconds or a suffix:

| Value | Seconds |
|-------|---------|
| `120` | 120 |
| `2m` | 120 |
| `1h` | 3600 |
| `5m` | 300 |

Range: 5 seconds to 86400 seconds (1 day). The beacon runs until
interrupted with Ctrl-C.

## Examples

```bash
# Power on the radio and exit
kappanhang -a radio --power-on --exit

# Set frequency only (no TX)
kappanhang -a radio --freq 14.007.003

# Set frequency and tune
kappanhang -a radio --freq 14.007.003 --tune

# Full sequence: power on, set freq, tune, send CW
kappanhang -a radio --power-on --freq 14.007.003 --tune --speed 26 --cw cq de pa3met k

# Beacon: power on, set freq, repeat CW every 2 minutes
kappanhang -a radio --power-on --freq 14.007 --speed 30 --beacon 2m --cw vvv de pa3met

# Send CW on current frequency (no freq change, no tune)
kappanhang -a radio --power-on --cw "pa3met test"

# Just tune on current frequency (--tune requires --freq)
kappanhang -a radio --freq 14.007 --tune
```

## Error Handling

Each step in the one-shot sequence validates before proceeding:

| Step | Error condition | Behaviour |
|------|----------------|-----------|
| Frequency | Out of range for radio model | Prints range, aborts |
| Frequency | CI-V command fails after retries | Prints error, aborts |
| Tune | CI-V command fails after retries | Prints error, aborts |
| Tune | Tuner still running after 30s | Prints warning, continues |
| CW | Invalid characters in message | Prints first bad char, aborts |
| CW | CI-V speed/send fails after retries | Prints error, aborts |

## Interactive Options

These options affect the interactive session (no auto-exit):

| Option | Description |
|--------|-------------|
| `-v`, `--verbose` | Debug logging |
| `-q`, `--quiet` | Suppress all but fatal errors |
| `-u`, `--username` | RS-BA1 username (default: beer) |
| `-p`, `--password` | RS-BA1 password (default: beerbeer) |
| `-c`, `--civ-address` | CI-V address in hex (default: auto-detect) |
| `-P`, `--port` | Base UDP port (default: 50001) |
| `-t`, `--serial-tcp-port` | Serial TCP port (default: 4533) |
| `-s`, `--enable-serial-device` | Expose virtual serial device |
| `-r`, `--rigctld-port` | Rigctld TCP port (default: 4532) |
| `--bind ADDR` | IPv4 listen address for rigctld (4532) and serial TCP (4533). Default: `127.0.0.1` (local only). Use `0.0.0.0` for all interfaces. These ports have no authentication: anyone who can reach them can change frequency and key the transmitter, so only widen this on a trusted network, and restrict the ports in the host firewall or VLAN ACL. |
| `-e`, `--exec` | Run command on connect |
| `-o`, `--exec-serial` | Run command when serial port created |
| `-i`, `--log-interval` | Status bar interval in ms |
| `-d`, `--set-data-tx` | Auto-enable data mode on TX |
| `-m`, `--model` | Radio model override |
| `--stereo` | Stereo audio (L=Main, R=Sub) |
| `--rtaudio` | RtAudio backend |
| `--buffer FRAMES` | RtAudio playback buffer size in frames (default: 2048, range: 256–8192) |
| `--silent` | Start with audio monitor off |
| `--moni` | Keep local speaker active during TX (monitor) |
| `--kiwi-host HOST` | KiwiSDR hostname for RX audio source (toggle with `k`). Accepts a bare hostname or a pasted `http(s)://` URL -- scheme, path, and any embedded `:port` are stripped, so paste the browser address bar directly. Default: `kiwisdr.kixs.org` |
| `--kiwi-port PORT` | KiwiSDR TLS port (default: 443) |
| `--kiwi-password PASS` | KiwiSDR auth password (default: none) |
| `--kiwi-user NAME` | KiwiSDR ident_user shown in the Kiwi's user list (default: `roeland-k`) |
| `--kiwi-notls` | Connect plain `ws://` instead of `wss://` (TLS). Needed for Kiwis exposed directly on a custom port without a TLS front-end -- e.g. plain HTTP on `:8073`/`:8077`. A TLS handshake against those fails immediately with `unexpected eof while reading`. |
