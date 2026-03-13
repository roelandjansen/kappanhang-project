# kappanhang Hotkey Reference

## General

| Key | Action |
|-----|--------|
| `?` | Show this help |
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
| `]` / `[` | Frequency +/- by current tuning step |
| `>` / `<` | Frequency +/- 1 MHz |
| `}` / `{` | Tuning step next / prev |
| `F` _freq_ Enter | Set frequency in Hz (e.g. `F 14200000` → 14.200.000 Hz). Use backspace to correct typos. Frequency must be within a valid band range. Press Esc to cancel. |
| `F ?` | Show current frequency |

Tuning steps (ICOM standard, selectable with `{`/`}`):\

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
| `b` / `v` | Band next / prev |

## Mode & Filter

| Key | Action |
|-----|--------|
| `M` _name_ Enter | Set mode by name prefix. Matches case-insensitively against: `LSB` `USB` `AM` `CW` `CW-R` `RTTY` `RTTY-R` `FM` `WFM` `DV`. Type enough letters to be unique and press Enter; the mode is auto-confirmed as soon as the input is unambiguous and complete. Examples: `M U` → USB, `M CW` → CW, `M CW-` → CW-R, `M R` → RTTY. Press Esc to cancel. |
| `f` | Cycle filter (FIL1 / FIL2 / FIL3) |
| `D` | Cycle data mode (off / D1 / D2 / D3) |

## Audio

| Key | Action |
|-----|--------|
| `l` | Toggle audio monitor (listen on/off) |
| Space | Toggle TX recording |

## TX Power

| Key | Action |
|-----|--------|
| `+` / `-` | TX power +1% / -1% |
| `0`–`9` | TX power 0–90% (in steps of 10%) |
| `)` | TX power 100% |

## RF Gain

| Key | Action |
|-----|--------|
| `'` / `;` | RF gain +1% / -1% |
| `!` `@` `#` `$` `%` `^` `&` `*` `(` | RF gain 10–90% |

## Squelch & Noise Reduction

| Key | Action |
|-----|--------|
| `"` / `:` | Squelch +/- |
| `r` | Toggle noise reduction (NR) on/off |
| `N` | Toggle noise blanker (NB) on/off |

## VFO & Split

| Key | Action |
|-----|--------|
| `o` | Toggle VFO A/B |
| `s` | Toggle split (off → on → dup- → dup+) |

## Sub Receiver (IC-7610 / IC-7851 / IC-7760 only)

| Key | Action |
|-----|--------|
| `w` | Toggle dualwatch on/off |
| `x` | Toggle focus between main and sub |
| `m` | Sub receiver mode next (only when dualwatch on) |
| `k` | Toggle main/sub tracking (sub follows main with fixed offset) |
| `=` | Set sub frequency = main (zero offset) |
| `e` | Equalize: radio copies main freq + mode + filter to sub (`0x07 0xB1`) |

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

## Standby Mode

When the radio is in standby, only these keys are active:

| Key | Action |
|-----|--------|
| `P` | Power on |
| `q` / `Q` | Quit |
| `?` | Show help |
