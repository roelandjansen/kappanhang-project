# Frequency Support by Model

**Reference**: kappanhang frequency validation ranges  
**Last Updated**: 2026-03-15

---

## HF/6m Transceivers

### IC-7610
- **TX Range**: 30 kHz - 60 MHz
- **RX Range**: 30 kHz - 74.8 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Features**: Dual receiver, real-time spectrum scope
- **Validation**: 30 kHz - 60 MHz

### IC-7851
- **TX Range**: 30 kHz - 60 MHz
- **RX Range**: 30 kHz - 75 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Features**: Dual receiver, high-end flagship
- **Validation**: 30 kHz - 60 MHz

### IC-7760
- **TX Range**: 30 kHz - 60 MHz
- **RX Range**: 30 kHz - 75 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Features**: RF deck + controller, remote operation
- **Validation**: 30 kHz - 60 MHz

### IC-7300
- **TX Range**: 30 kHz - 60 MHz
- **RX Range**: 30 kHz - 60 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m
- **Features**: Entry-level SDR, real-time spectrum scope
- **Validation**: 30 kHz - 60 MHz

### IC-7300 Mark II
- **TX Range**: 30 kHz - 74.8 MHz
- **RX Range**: 30 kHz - 74.8 MHz
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m + VHF RX
- **Features**: Extended frequency coverage vs. original IC-7300
- **Validation**: 30 kHz - 74.8 MHz
- **Note**: Currently not auto-detected separately from IC-7300

---

## VHF/UHF/SHF Transceivers

### IC-9700
- **TX Ranges**:
  - 2m: 144-146 MHz
  - 70cm: 430-450 MHz
  - 23cm: 1240-1300 MHz
- **RX Range**: 30 kHz - 1300 MHz (general coverage)
- **Bands**: 2m, 70cm, 23cm
- **Features**: Triple-band, D-STAR, satellite operation
- **Validation**: 144-146 / 430-450 / 1240-1300 MHz (separate bands)

---

## All-Band Portable

### IC-705
- **TX Range**: 30 kHz - 470 MHz
- **RX Range**: 30 kHz - 470 MHz + FM broadcast (74.8-107.9) + Airband (108-136.9)
- **Bands**: 160m, 80m, 40m, 30m, 20m, 17m, 15m, 12m, 10m, 6m, 2m, 70cm
- **Features**: Portable, battery operation, D-STAR, wide coverage
- **Validation**: 30 kHz - 470 MHz

---

## Satellite/SHF Transceiver

### IC-905
- **TX Ranges**:
  - HF through SHF: 30 kHz - 6 GHz
  - K-band: 10 GHz - 24 GHz
- **Gap**: 6-10 GHz (not covered)
- **Bands**: HF, 6m, 2m, 70cm, 23cm, SHF, K-band
- **Features**: Satellite operation, highest frequency support
- **Validation**: 30 kHz - 6 GHz + 10-24 GHz (gap rejected)

---

## Validation Behavior

### Unknown Models
- **Fallback**: Conservative HF range (30 kHz - 60 MHz)
- **Log Message**: "unknown radio model, using HF validation"
- **Applies To**: IC-7100, IC-7200, IC-7400, or other unlisted models

### Model Detection
Models are detected via:
1. Command-line override: `--model 7610` (or 7851, 7760, 7300, 9700, 705, 905)
2. Auto-detection from device name string (e.g., "IC-7610")
3. Fallback to HF validation if unknown

---

## Validation Examples

### IC-7610 (HF)
```
F 14200000 Enter  → ✅ 14.2 MHz (20m band)
F 70000000 Enter  → ❌ "out of range: 70 MHz (valid: 0.030-60 MHz)"
```

### IC-9700 (VHF/UHF)
```
F 145000000 Enter → ✅ 145 MHz (2m band)
F 150000000 Enter → ❌ "out of range: 150 MHz (valid: 144-146/430-450/1240-1300 MHz)"
```

### IC-705 (All-band)
```
F 14200000 Enter  → ✅ 14.2 MHz (HF)
F 145000000 Enter → ✅ 145 MHz (2m)
F 435000000 Enter → ✅ 435 MHz (70cm)
F 500000000 Enter → ❌ "out of range: 500 MHz (valid: 0.030-470 MHz)"
```

### IC-905 (Satellite)
```
F 5800000000 Enter  → ✅ 5.8 GHz (SHF)
F 10400000000 Enter → ✅ 10.4 GHz (K-band)
F 7000000000 Enter  → ❌ "out of range: 7 GHz (valid: 0.030 MHz-6 GHz or 10-24 GHz)"
```

---

## Notes

- **TX vs RX**: Validation enforces TX ranges. Many radios have wider RX capability.
- **Region-specific**: Actual allowed TX frequencies depend on your license and region.
- **RX-only**: Some frequencies may be RX-only on certain models (e.g., FM broadcast on IC-705).
- **IC-7300 variants**: Original IC-7300 and Mark II are not distinguished in auto-detection. Use `--model 7300` for both. Mark II's extended range (74.8 MHz) is not currently validated separately.

---

## Quick Reference Table

| Model | TX Low | TX High | Validation Range |
|-------|--------|---------|------------------|
| IC-7610 | 30 kHz | 60 MHz | 30 kHz - 60 MHz |
| IC-7851 | 30 kHz | 60 MHz | 30 kHz - 60 MHz |
| IC-7760 | 30 kHz | 60 MHz | 30 kHz - 60 MHz |
| IC-7300 | 30 kHz | 60 MHz | 30 kHz - 60 MHz |
| IC-7300 Mk2 | 30 kHz | 74.8 MHz | 30 kHz - 60 MHz* |
| IC-9700 | 144 MHz | 1300 MHz | Multi-band† |
| IC-705 | 30 kHz | 470 MHz | 30 kHz - 470 MHz |
| IC-905 | 30 kHz | 24 GHz | Dual-range‡ |
| Unknown | - | - | 30 kHz - 60 MHz |

\* Mark II extended range not yet implemented  
† Separate validation: 144-146, 430-450, 1240-1300 MHz  
‡ Dual ranges: 30 kHz-6 GHz + 10-24 GHz (gap 6-10 GHz rejected)

---

## Future Enhancements

**IC-7300 Mark II Distinction**:
- Add separate model detection for Mark II (if distinguishable via device name)
- Extend validation to 74.8 MHz for Mark II
- Current workaround: Both variants use HF validation (30-60 MHz)

**Additional Models**:
- IC-7100 (all-band mobile)
- IC-7200 (entry HF)
- IC-7400 (older HF flagship)

These are currently validated with the unknown model fallback (30-60 MHz HF range).
