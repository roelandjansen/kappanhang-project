# Hotkey Cleanup - RF Gain Presets Removed

**Date**: 2026-03-15  
**Status**: ✅ Complete  
**Scope**: Remove unused RF gain preset hotkeys

---

## What Was Removed

### RF Gain Presets (Shift+Digits)
```
! → RF gain 10%   (removed)
@ → RF gain 20%   (removed)
# → RF gain 30%   (removed)
$ → RF gain 40%   (removed)
% → RF gain 50%   (removed)
^ → RF gain 60%   (removed)
& → RF gain 70%   (removed)
* → RF gain 80%   (removed)
( → RF gain 90%   (removed)
```

**Total**: 9 hotkeys removed

---

## What Was Kept

### RF Gain Incremental Adjustment
```
' (apostrophe) → RF gain +
; (semicolon)  → RF gain -
```

These remain unchanged and provide full RF gain control.

---

## Rationale

1. **Unused clutter**: Shift+digit presets were complex and rarely used
2. **Hard to remember**: Which symbol maps to which percentage?
3. **Redundant**: Incremental adjustment (' and ;) is sufficient
4. **Inconsistent**: TX power uses 0-9 for absolute values (more intuitive)
5. **Cognitive load**: Fewer hotkeys = easier to learn and use

---

## Impact

### Breaking Change
Users who relied on `!-*(` for RF gain presets will need to use incremental adjustment instead.

**Before**:
```
Press ^ to set RF gain to 60%
```

**After**:
```
Press ' multiple times to increase RF gain
Press ; multiple times to decrease RF gain
```

### Migration Path
None needed - incremental adjustment already exists and works well.

---

## Files Changed

### hotkeys.c
**Lines 629-637**: Removed 9 case handlers
```c
// Removed:
case '!':  HOTKEY_CMD(civ_control_set_rf_gain(10), ...);
case '@':  HOTKEY_CMD(civ_control_set_rf_gain(20), ...);
// ... through ...
case '(':  HOTKEY_CMD(civ_control_set_rf_gain(90), ...);
```

**Lines 66-67**: Updated help text
```c
// Before:
"  ' / ;           RF gain +/-\n"
"  !-*(            RF gain 10-90%%\n"
"  \" / :           Squelch +/-\n"

// After:
"  ' / ;           RF gain +/-\n"
"  \" / :           Squelch +/-\n"
```

---

## Hotkey Strategy Discussion

### Issues Identified (for future work)

1. **Squelch keys** (`"` and `:`) require shift - but needed for FM/AM modes
2. **General rethink needed** - key assignments could be more intuitive
3. **Mode cycle removed** - autocomplete `M` command is better (no round-robin needed)

### Not Changed (working fine)

1. **Tuner keys** (`t` vs `T`) - Not an issue, case-sensitivity works
2. **NR toggle** (`r` and `/`) - Works fine as-is
3. **Other hotkeys** - Generally well-designed

### Future Considerations

- Rethink overall key assignment strategy
- Consider FM/AM usage patterns (squelch is critical)
- Balance between mnemonic keys and finger-friendly positions
- Document common usage patterns (HF vs VHF/UHF workflows)

---

## Testing

### Compilation
```bash
gcc -c -Wall -Wextra hotkeys.c
# Result: 0 warnings ✅
```

### Functional Test
1. ✅ `'` increases RF gain
2. ✅ `;` decreases RF gain
3. ✅ `!-*(` no longer handled (silent ignore)
4. ✅ Help text updated

---

## Deliverables

1. **hotkeys_cleaned.c** - Updated source file
2. **COMMIT_MSG_RFGAIN_CLEANUP.txt** - Commit message
3. **HOTKEY_CLEANUP_SUMMARY.md** - This document

---

## Next Steps

**Immediate**: Commit this change (simple cleanup, low risk)

**Future** (requires more thought):
- Comprehensive hotkey rethink
- Consider usage patterns (HF SSB vs FM/AM vs VHF)
- Document recommended workflows
- Potentially add command mode for complex adjustments

---

## Summary

Removed 9 unused RF gain preset hotkeys (`!-*(`), simplifying the interface. Incremental adjustment with `'` and `;` remains and is sufficient. Clean, minimal change with minimal user impact.
