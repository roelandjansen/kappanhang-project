# args.c — Code Analysis

## Overview

`args.c` handles command-line argument parsing for kappanhang using standard `getopt_long`. It defines all global configuration variables and populates them from argv, with defaults and validation.

---

## Global Variables

| Variable | Type | Default | Purpose |
|---|---|---|---|
| `args_verbose_log` | `bool` | `false` | Enable debug logging |
| `args_quiet_log` | `bool` | `false` | Suppress all logging |
| `args_connect_address` | `char*` | (required) | Radio hostname/IP |
| `args_username` | `char*` | `"beer"` | Login username |
| `args_password` | `char*` | `"beerbeer"` | Login password |
| `args_civ_address` | `uint8_t` | `0xa4` | CI-V address (IC-705 default) |
| `args_serial_tcp_port` | `uint16_t` | `4531` | TCP port for serial port exposure |
| `args_enable_serial_device` | `bool` | `false` | Create virtual serial device |
| `args_rigctld_port` | `uint16_t` | `4532` | Internal rigctld TCP port |
| `args_run_cmd` | `char*` | `NULL` | Command to run on connect |
| `args_run_cmd_on_serial_port_created` | `char*` | see below | Command when virtual serial port created |
| `args_status_log_interval_ms` | `uint32_t` | `100` | Status bar refresh interval |
| `args_set_data_mode_on_tx` | `bool` | `false` | Auto-enable data mode on TX |

Default for `args_run_cmd_on_serial_port_created`:
```
socat /tmp/kappanhang-IC-705.pty /tmp/vmware.pty
```
Pass `-o -` to disable it.

> **Note:** The hardcoded defaults in `parse_args()` are `"beer"` / `"beerbeer"` — the actual radio defaults are different`. These need to be aligned.

---

## CLI Options

| Short | Long | Arg | Description |
|---|---|---|---|
| `-h` | `--help` | — | Print usage and exit |
| `-v` | `--verbose` | — | Debug log level |
| `-q` | `--quiet` | — | Fatal-only log level |
| `-a` | `--address` | ADDR | Radio address (**required**) |
| `-u` | `--username` | USER | Login username |
| `-p` | `--password` | PASS | Login password |
| `-c` | `--civ-address` | HEX | CI-V address, accepts `0xa4` or `a4` format |
| `-t` | `--serial-tcp-port` | PORT | TCP port for serial exposure |
| `-s` | `--enable-serial-device` | — | Create virtual serial device (pty) |
| `-r` | `--rigctld-port` | PORT | rigctld listen port |
| `-e` | `--exec` | CMD | Run command on connect |
| `-o` | `--exec-serial` | CMD | Run command when serial port created; `-` to disable |
| `-i` | `--log-interval` | MS | Status log interval in ms |
| `-d` | `--set-data-tx` | — | Auto data mode on TX |

---

## Validation

- `--address` is the only required argument; missing it prints an error and returns 1
- `--quiet` and `--verbose` are mutually exclusive
- CI-V address: parsed as hex, must be 0x00–0xFF
- Ports: parsed as decimal, must be 1–65535
- Log interval: must be >= 1

---

## CI-V Address

Default `0xa4` is the IC-705 CI-V address. Other common ICOM radios:

| Radio | CI-V Address |
|---|---|
| IC-705 | `0xa4` |
| IC-7300 | `0x94` |
| IC-7851 | `0x8E` |
| IC-9700 | `0xa2` |

This will be needed when constructing CI-V command frames in the serial stream — it's the destination address byte in every CI-V frame.

---

## Notes for CI-V Development

- **`args_civ_address` is already wired up** — use this when building CI-V packet construction. It's the destination address byte in CI-V frames sent to the radio.
- **`args_serial_tcp_port` (4531)** — where the radio's CI-V data is exposed as a raw TCP stream, usable by logging tools or scripts directly.
- **`args_rigctld_port` (4532)** — where `rigctld` (hamlib) listens; CAT-capable software like WSJT-X, fldigi, and SDR# connect here.
- **`args_enable_serial_device`** — when set, a PTY (virtual serial port) is created. The `--exec-serial` socat command bridges it to another PTY for legacy software expecting a `/dev/ttyS*`-style device.
- **Default credentials need fixing** — `parse_args()` sets defaults to `"beer"` / `"beerbeer"` but the help text and actual radio defaults are different.
