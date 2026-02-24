# civcontrol.go - CI-V Radio Control (~800 lines)

## Summary

This is the **largest remaining file** - implements the complete CI-V protocol for controlling ICOM radios.

**Size:** ~800 lines (vs ~200-300 for other files)
**Complexity:** Medium (well-documented protocol)
**Status:** Header created, implementation needed

---

## What It Does

Sends CI-V commands to control every aspect of the radio:
- PTT (transmit on/off)
- Frequency tuning
- Operating mode (LSB, USB, FM, etc.)
- Power level (0-100%)
- RF Gain, SQL, NR controls
- Filters (FIL1, FIL2, FIL3)
- Band selection
- VFO A/B switching
- Split mode
- Preamp, AGC settings
- Tuning step
- Status polling (S-meter, SWR, etc.)

---

## CI-V Protocol

### Packet Format
```
FE FE <radio_addr> <controller_addr> <command> <data...> FD

Example PTT On:
FE FE 94 E0 1C 00 01 FD
│  │  │  │  │  │  │  └─ End marker
│  │  │  │  │  │  └──── PTT enable
│  │  │  │  │  └─────── PTT command
│  │  │  │  └────────── CI-V command byte
│  │  │  └───────────── Controller address (0xE0)
│  │  └──────────────── Radio address (0x94 = IC-705)
│  └─────────────────── Start marker
└────────────────────── Start marker
```

### Commands

**Frequency Control:**
```
Set Freq:  FE FE 94 E0 05 <5-byte BCD freq> FD
Get Freq:  FE FE 94 E0 03 FD
Inc/Dec:   Use tuning step
```

**Mode Control:**
```
Set Mode:  FE FE 94 E0 06 <mode> <filter> FD
Modes: 00=LSB, 01=USB, 02=AM, 03=CW, 04=RTTY,
       05=FM, 06=WFM, 07=CW-R, 08=RTTY-R, 17=DV
```

**Power Control:**
```
Set Power: FE FE 94 E0 14 0A <2-byte hex> FD
Value = 0x0255 * (percent / 100)
```

**PTT Control:**
```
PTT On:  FE FE 94 E0 1C 00 01 FD
PTT Off: FE FE 94 E0 1C 00 00 FD
```

**Tune:**
```
Tune On:  FE FE 94 E0 1C 01 02 FD
Tune Off: FE FE 94 E0 1C 01 01 FD
```

---

## Data Structures

### Operating Modes (10 modes)
```c
LSB (0x00), USB (0x01), AM (0x02), CW (0x03),
RTTY (0x04), FM (0x05), WFM (0x06), CW-R (0x07),
RTTY-R (0x08), DV (0x17)
```

### Filters (3 filters)
```c
FIL1 (0x01), FIL2 (0x02), FIL3 (0x03)
```

### Bands (15 bands)
```c
1.9 MHz, 3.5 MHz, 7 MHz, 10 MHz, 14 MHz, 18 MHz,
21 MHz, 24 MHz, 28 MHz, 50 MHz, WFM, AIR, 144 MHz,
430 MHz, GENE (general coverage)
```

### State Variables
```c
- freq, sub_freq (main/sub VFO frequencies)
- ptt, tune (transmit states)
- pwr_percent, rf_gain_percent, sql_percent, nr_percent
- operating_mode_idx, data_mode, filter_idx
- band_idx, preamp, agc, ts (tuning step)
- vfo_b_active, split_mode
```

---

## Key Functions

### Control Functions (30+)
Called by hotkeys.c:
```c
civ_control_set_ptt(bool enable)
civ_control_toggle_tune()
civ_control_set_pwr(int percent)
civ_control_inc_pwr() / dec_pwr()
civ_control_set_rf_gain(int percent)
civ_control_inc_rf_gain() / dec_rf_gain()
civ_control_inc_sql() / dec_sql()
civ_control_inc_nr() / dec_nr()
civ_control_toggle_nr()
civ_control_inc_freq() / dec_freq()
civ_control_inc_ts() / dec_ts()
civ_control_inc_operating_mode() / dec_operating_mode()
civ_control_inc_filter() / dec_filter()
civ_control_toggle_data_mode()
civ_control_inc_band() / dec_band()
civ_control_toggle_preamp()
civ_control_toggle_agc()
civ_control_toggle_vfo()
civ_control_toggle_split()
```

### Decode Functions (15+)
Parse responses from radio:
```c
decode_freq() - Extract BCD-encoded frequency
decode_mode() - Parse operating mode
decode_vfo() - VFO A/B status
decode_split() - Split mode status
decode_ts() - Tuning step
decode_data_mode_and_ovf() - Data mode & overload
decode_power_rf_gain_sql_nr() - Level controls
decode_transmit_status() - PTT/tune status
decode_vd_swr_s() - Voltage, SWR, S-meter
decode_preamp_agc_nr_enabled() - Settings
decode_vfo_freq() - VFO frequencies
decode_vfo_mode() - VFO modes
```

### Helper Functions
```c
encode_freq_data() - Convert Hz to BCD
decode_freq_data() - Convert BCD to Hz
init_cmd() - Initialize command structure
send_cmd() - Send command via serial_stream
remove_pending_cmd() - Remove from retry queue
```

---

## BCD Encoding

Frequencies are encoded in BCD (Binary Coded Decimal):

**Example: 14.250.000 Hz**
```
Decimal: 14,250,000
BCD: 00 00 25 14 00
     └┬┘ └┬┘ └┬┘ └┬┘ └┬┘
      0   0  25 14  0
```

Each byte contains two digits (nibbles):
```c
byte = (tens << 4) | ones
```

**Encoding Algorithm:**
```c
uint8_t get_digit(uint32_t value, int position) {
    for (int i = 0; i < position; i++) {
        value /= 10;
    }
    return value % 10;
}

void encode_freq_data(uint32_t freq, uint8_t output[5]) {
    for (int i = 0; i < 5; i++) {
        uint8_t d0 = get_digit(freq, i * 2);
        uint8_t d1 = get_digit(freq, i * 2 + 1);
        output[i] = (d1 << 4) | d0;
    }
}
```

---

## Command Retry Logic

Commands may be lost, so retry with timeout:

```
Send Command
    ↓
Add to pending list
    ↓
Wait for response (500ms timeout)
    ↓
    ├─ Response received → Remove from pending
    └─ Timeout → Resend command
```

**Implementation:**
```c
typedef struct {
    bool pending;
    time_t sent_at;
    char name[32];
    uint8_t cmd[32];
    size_t cmd_len;
} civ_cmd_t;

// Send command
int send_cmd(civ_cmd_t* cmd) {
    cmd->pending = true;
    cmd->sent_at = time(NULL);
    add_to_pending_list(cmd);
    return serial_stream_send(stream, cmd->cmd, cmd->cmd_len);
}

// Main loop checks for timeouts
void loop() {
    for (each pending command) {
        if (time(NULL) - cmd->sent_at > 0.5) {
            // Retry
            send_cmd(cmd);
        }
    }
}
```

---

## Status Polling

Continuously poll radio for status updates:

**Every 1 second:**
- S-meter (when receiving)
- SWR (when transmitting)
- Overload indicator
- VFO frequencies

**On PTT/Tune change:**
- Voltage reading
- Transmit status

```c
void status_poll_loop() {
    while (running) {
        sleep(1);
        
        if (ptt || tune) {
            get_swr();
        } else {
            get_s_meter();
            get_ovf();
        }
        
        get_vfo_freq();
    }
}
```

---

## Safety Features

**PTT Timeout:**
```c
// Auto-release PTT after 3 minutes
if (set_ptt(true)) {
    ptt_timeout_at = time(NULL) + 180;
}

// In main loop:
if (ptt && time(NULL) > ptt_timeout_at) {
    set_ptt(false);
    log_error("PTT timeout");
}
```

**Tune Timeout:**
```c
// Auto-stop tune after 30 seconds
if (set_tune(true)) {
    tune_timeout_at = time(NULL) + 30;
}
```

---

## Integration Points

**Called by:**
- hotkeys.c - User keyboard commands
- rigctld.c - Hamlib commands

**Calls:**
- serial_stream.c - Send CI-V packets
- status_log.c - Update display

**Data Flow:**
```
User presses 't' key
    ↓
hotkeys.c: handle_hotkey('t')
    ↓
civcontrol.c: civ_control_toggle_tune()
    ↓
Build packet: FE FE 94 E0 1C 01 02 FD
    ↓
serial_stream.c: serial_stream_send()
    ↓
Network → Radio → Tunes
    ↓
Radio response: FE FE E0 94 1C 01 02 FD
    ↓
serial_stream.c: received packet
    ↓
civcontrol.c: civ_control_decode()
    ↓
Parse: tune = true
    ↓
status_log.c: status_log_report_ptt(false, true)
    ↓
Display: "TUNE" indicator
```

---

## Implementation Strategy

### Phase 1: Core Structure (~200 lines)
```c
- civ_control_t structure
- init/deinit
- Command send/retry logic
- Pending command management
- Main loop
```

### Phase 2: Encode/Decode (~200 lines)
```c
- BCD frequency encoding/decoding
- Response parsers for each command type
- State updates
```

### Phase 3: Control Functions (~300 lines)
```c
- All set_* functions
- All toggle_* functions
- All inc/dec_* functions
- Get (poll) functions
```

### Phase 4: Integration (~100 lines)
```c
- Connect to serial_stream
- Connect to status_log
- Error handling
- Testing
```

**Total: ~800 lines** (matches Go version)

---

## Estimated Implementation Time

| Phase | Lines | Time | Difficulty |
|-------|-------|------|------------|
| 1. Core | 200 | 1.5h | Medium |
| 2. Encode/Decode | 200 | 1.5h | Medium |
| 3. Control Functions | 300 | 1.5h | Easy (repetitive) |
| 4. Integration | 100 | 0.5h | Easy |
| **Total** | **800** | **5h** | **Medium** |

---

## Testing Plan

1. **Unit Tests:**
   - BCD encoding/decoding
   - Command packet formatting
   - Response parsing

2. **Integration Tests:**
   - Send PTT command
   - Receive frequency
   - Mode changes
   - Power adjustments

3. **Real Hardware:**
   - Connect to IC-705
   - Test each hotkey
   - Verify status updates
   - Check timeouts

---

## Reference Documentation

**ICOM CI-V Protocol:**
- https://www.icomeurope.com/wp-content/uploads/2020/08/IC-705_ENG_CI-V_1_20200721.pdf

**Commands Used:**
- 0x00: Transfer transmit frequency
- 0x01: Transfer transmit mode
- 0x03: Read operating frequency
- 0x04: Read operating mode
- 0x05: Set operating frequency
- 0x06: Set operating mode
- 0x07: Select VFO
- 0x0F: Split control
- 0x10: Set tuning step
- 0x14: Levels (power, RF gain, SQL, NR)
- 0x15: Meters (S, SWR, voltage)
- 0x16: Settings (preamp, AGC, NR)
- 0x1A: Data mode, OVF
- 0x1C: PTT, tune
- 0x25: Read/write VFO frequency
- 0x26: Read/write VFO mode

---

## Conclusion

This is the **last major file** to translate. It's large but straightforward:
- Well-documented protocol
- Repetitive structure (30+ similar functions)
- Clear encode/decode logic
- No complex algorithms

**Once this is done, only rigctld.go remains (~250 lines)!**

The implementation pattern is very mechanical - each control function follows the same template, and each decode function parses a specific response format.

---

**Status:** Ready for implementation
**Priority:** High (needed for radio control)
**Estimated completion:** 5 hours
**Difficulty:** Medium (size, not complexity)
