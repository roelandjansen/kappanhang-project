# Supported Models

**Reference**: kappanhang compatible ICOM transceivers  
**Last Updated**: 2026-03-15

---

## Overview

kappanhang supports ICOM transceivers with RS-BA1 network remote control capability. Currently, only network-connected models are supported. USB-connected models (including IC-7300 original) are not supported at this time.

---

## Supported Models

### Command-Line Override (`--model`)

All models can be explicitly specified:

| Model | Command | Frequency Validation |
|-------|---------|---------------------|
| IC-705 | `--model 705` | 30 kHz - 470 MHz |
| IC-7300 Mark II | `--model 73002` | 30 kHz - 74.8 MHz |
| IC-7610 | `--model 7610` | 30 kHz - 60 MHz |
| IC-7760 | `--model 7760` | 30 kHz - 60 MHz |
| IC-7851 | `--model 7851` | 30 kHz - 60 MHz |
| IC-9700 | `--model 9700` | 144-146/430-450/1240-1300 MHz |
| IC-905 | `--model 905` | 30 kHz-6 GHz + 10-24 GHz |

---

### Auto-Detection (from device name)

Models detected via device name string reported by the radio:

| Device Name Contains | Detected Model | Band Table | Sub RX | Notes |
|---------------------|----------------|------------|--------|-------|
| "IC-705" | 705 | IC-705 (HF+VHF+UHF) | No | WFM + D-STAR |
| "IC-905" | 905 | IC-705 (reused) | No | D-STAR, satellite |
| "IC-9700" | 9700 | VHF/UHF | No | D-STAR |
| "IC-7610" | 7610 | HF | Yes | Dual RX flagship |
| "IC-7851" | 7851 | HF | Yes | Premium flagship |
| "IC-7760" | 7760 | HF | Yes | RF deck + controller |
| "IC-7300" | 7300 | HF | No | Mark II only (network) |
| Other HF | 0 (unknown) | HF | No | Conservative HF validation |

**Note**: The IC-7300 Mark II cannot be auto-distinguished from the original IC-7300 (same device name). Use `--model 73002` for Mark II extended range validation.

---

## Model Details

### IC-705 (All-Band Portable)
- **TX Range**: 30 kHz - 470 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m, 2m, 70cm
- **Features**: Portable, battery operation, D-STAR, wide coverage
- **Network**: RS-BA1 compatible

### IC-7300 Mark II (HF/6m Extended)
- **TX Range**: 30 kHz - 74.8 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m + VHF RX
- **Features**: Extended frequency coverage vs. original IC-7300
- **Network**: RS-BA1 compatible
- **Note**: Original IC-7300 (USB-only) is NOT supported

### IC-7610 (HF/6m Flagship)
- **TX Range**: 30 kHz - 60 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Features**: Dual receiver, real-time spectrum scope
- **Network**: RS-BA1 compatible

### IC-7760 (HF/6m RF Deck)
- **TX Range**: 30 kHz - 60 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Features**: RF deck + controller architecture, remote operation
- **Network**: RS-BA1 compatible

### IC-7851 (HF/6m Premium)
- **TX Range**: 30 kHz - 60 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Features**: Dual receiver, high-end flagship
- **Network**: RS-BA1 compatible

### IC-9700 (VHF/UHF/SHF)
- **TX Ranges**:
  - 2m: 144-146 MHz
  - 70cm: 430-450 MHz
  - 23cm: 1240-1300 MHz
- **Bands**: 2m, 70cm, 23cm
- **Features**: Triple-band, D-STAR, satellite operation
- **Network**: RS-BA1 compatible

### IC-905 (Satellite/SHF)
- **TX Ranges**:
  - HF through SHF: 30 kHz - 6 GHz
  - K-band: 10 GHz - 24 GHz
- **Gap**: 6-10 GHz (not covered)
- **Bands**: HF, 6m, 2m, 70cm, 23cm, SHF, K-band
- **Features**: Satellite operation, highest frequency support (24 GHz)
- **Network**: RS-BA1 compatible

---

## Not Supported

### IC-7300 Original (USB-Only)
- **Status**: NOT SUPPORTED
- **Reason**: USB-only connection, no RS-BA1 network capability
- **Alternative**: IC-7300 Mark II has RS-BA1 network support

### Other USB-Only Models
Models without RS-BA1 network remote control capability are not supported. This includes:
- IC-7100 (USB-only)
- IC-7200 (USB-only)
- IC-7400 (USB-only)
- Older models without network capability

---

## Frequency Validation Examples

**IC-7610 (HF)**:
```
F 14200000 Enter  → ✅ 14.2 MHz (20m band)
F 70000000 Enter  → ❌ "out of range: 70 MHz (valid: 0.030-60 MHz)"
```

**IC-9700 (VHF/UHF)**:
```
F 145000000 Enter → ✅ 145 MHz (2m band)
F 150000000 Enter → ❌ "out of range: 150 MHz (valid: 144-146/430-450/1240-1300 MHz)"
```

**IC-7300 Mark II (Extended HF)**:
```
F 14200000 Enter  → ✅ 14.2 MHz (HF)
F 70000000 Enter  → ✅ 70 MHz (extended range)
F 75000000 Enter  → ❌ "out of range: 75 MHz (valid: 0.030-74.8 MHz)"
```

**IC-905 (Satellite)**:
```
F 5800000000 Enter  → ✅ 5.8 GHz (SHF)
F 10400000000 Enter → ✅ 10.4 GHz (K-band)
F 7000000000 Enter  → ❌ "out of range: 7 GHz (valid: 0.030 MHz-6 GHz or 10-24 GHz)"
```

---

## Band Tables

### HF Band Table (civ_bands_hf)
- **Used by**: IC-7610, IC-7851, IC-7760, IC-7300 Mark II, unknown HF models
- **Coverage**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Tuning Steps**: Standard (1 Hz - 100 kHz) + extended (probed automatically)

### IC-705 Band Table (civ_bands_705)
- **Used by**: IC-705, IC-905
- **Coverage**: HF + FM broadcast + Airband + VHF + UHF
- **Tuning Steps**: Wide range for multi-band operation

### VHF/UHF Band Table (civ_bands_vhfuhf)
- **Used by**: IC-9700
- **Coverage**: 2m (144-146), 70cm (430-450), 23cm (1240-1300)
- **Tuning Steps**: Includes 1 MHz step for 23cm operation

---

## Notes

- **RS-BA1 Network Protocol**: All supported models use ICOM's RS-BA1 network remote control protocol
- **CI-V Address**: Auto-detected on connection; manual override available via `-c` flag
- **Tuning Steps**: Extended tuning steps (14-19) are probed automatically; radios that don't support them skip silently
- **IC-9700 Special**: Supports 1 MHz tuning step (index 16), useful for 23cm band (1240-1300 MHz)
- **Unknown Models**: Radios not explicitly listed will use conservative HF validation (30-60 MHz)
- **IC-905 Band Table**: Currently reuses IC-705 band table (adequate for HF/VHF/UHF coverage)

---

## Quick Reference

| Model | Network | TX Low | TX High | Validation | Sub RX |
|-------|---------|--------|---------|------------|--------|
| IC-705 | ✅ | 30 kHz | 470 MHz | 30 kHz - 470 MHz | No |
| IC-7300 Mk2 | ✅ | 30 kHz | 74.8 MHz | 30 kHz - 74.8 MHz | No |
| IC-7610 | ✅ | 30 kHz | 60 MHz | 30 kHz - 60 MHz | Yes |
| IC-7760 | ✅ | 30 kHz | 60 MHz | 30 kHz - 60 MHz | Yes |
| IC-7851 | ✅ | 30 kHz | 60 MHz | 30 kHz - 60 MHz | Yes |
| IC-9700 | ✅ | 144 MHz | 1300 MHz | Multi-band† | No |
| IC-905 | ✅ | 30 kHz | 24 GHz | Dual-range‡ | No |
| IC-7300* | ❌ | - | - | NOT SUPPORTED | - |

\* IC-7300 original (USB-only) is NOT supported  
† IC-9700 validation: 144-146, 430-450, 1240-1300 MHz (separate bands)  
‡ IC-905 validation: 30 kHz-6 GHz + 10-24 GHz (gap 6-10 GHz rejected)
