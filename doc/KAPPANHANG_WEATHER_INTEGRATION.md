# kappanhang Weather Hotkey Integration

This document describes the integration of `hf-propagation.sh` with kappanhang's hotkey system.

## Hotkey Mapping

The weather display is triggered by the `W` key in kappanhang. The behavior depends on what follows:

| Hotkey | Action | Script Args |
|--------|--------|-------------|
| `W` | Show all propagation data | `-A` |
| `W U` | UTC Time | `-U` |
| `W G` | Geomagnetic Indices | `-G` |
| `W N` | NOAA Space Weather Scales | `-N` |
| `W I` | Solar Indices | `-I` |
| `W W` | Solar Wind | `-W` |
| `W H` | HF Band Conditions (N0NBH) | `-H` |
| `W S` | Ionosonde — Dourbes (DB049) | `-S` |
| `W Q` | Quick HF Assessment | `-Q` |
| `W ?` | Show help | `-h` |

## Combination Examples

Multiple sections can be combined:

- `W U H` → Show UTC time and HF band conditions (`-UH`)
- `W G N` → Show geomagnetic indices and NOAA scales (`-GN`)
- `W I H Q` → Show solar indices, HF bands, and quick assessment (`-IHQ`)

## Implementation Notes

### State Machine

The hotkey handler should:

1. On first `W` press: enter "weather mode" and wait for next key
2. On subsequent key press:
   - If `?`: call script with `-h` and exit weather mode
   - If space or enter: call script with accumulated flags and exit weather mode
   - If valid flag letter (`U`, `G`, `N`, `I`, `W`, `H`, `S`, `Q`):
     - Accumulate the flag
     - Display visual feedback (e.g., show accumulated flags)
     - Remain in weather mode
   - If escape: cancel and exit weather mode
   - If any other key: exit weather mode without action

### Visual Feedback

While in weather mode, display the accumulated command, for example:

```
Weather: -UGH
```

This shows the user what sections will be displayed.

### Script Invocation

When the user completes the hotkey sequence (space/enter pressed, or single `W` followed by timeout), invoke:

```bash
/path/to/hf-propagation.sh -<accumulated_flags>
```

For single `W` press (no additional keys), invoke with `-A` (show all).

### Timeout Behavior

Optional: implement a timeout (e.g., 2 seconds) after the initial `W` press. If no additional key is pressed within the timeout:
- Treat as `W` alone → invoke with `-A`
- Exit weather mode

This allows quick "show all" without requiring a second keypress.

## Example Flow

User input sequence: `W` → `U` → `H` → Enter

1. User presses `W`: Enter weather mode, display "Weather: -"
2. User presses `U`: Accumulate `U`, display "Weather: -U"
3. User presses `H`: Accumulate `H`, display "Weather: -UH"
4. User presses Enter: Invoke `/path/to/hf-propagation.sh -UH`, exit weather mode

## Code Integration Points

The following code points in kappanhang need modification:

1. **Hotkey handler**: Add `W` key binding
2. **State tracking**: Add weather mode flag and accumulated flags buffer
3. **Display routine**: Show accumulated flags while in weather mode
4. **Script path configuration**: Add compile-time or config-file path to `hf-propagation.sh`
5. **Output display**: Capture script stdout/stderr and display in kappanhang UI (terminal pager, overlay, or dedicated window)

## Testing

Test cases:

- `W` alone → all sections
- `W ?` → help
- `W U` → UTC time only
- `W U H` → UTC time and HF bands
- `W G N I` → Three sections combined
- `W` followed by escape → cancel, no action
- Invalid key in weather mode → exit without action
