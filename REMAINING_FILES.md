# Remaining Files to Translate

## Status Check

### ✅ Already Complete

**controlstream.go** → **control_stream.c** ✅
- Already fully translated (~480 lines)
- Authentication protocol
- Connection management
- Reauth logic

### 🔲 Truly Remaining (5 files)

| File | Size | Est. Lines | Complexity | Priority |
|------|------|------------|------------|----------|
| **civcontrol.go** | 35KB | ~800 lines | High | 🔴 Critical |
| **rigctld.go** | 11KB | ~250 lines | Medium | 🟡 Important |
| **serialstream.go** | 7KB | ~150 lines | Medium | 🟡 Important |
| **serialtcpsrv.go** | 4KB | ~80 lines | Low | 🟢 Optional |
| **serial-linux.go** | 3KB | ~60 lines | Low | 🟢 Optional |

**Total Remaining: ~1,340 lines**

---

## Detailed Analysis

### 1. civcontrol.go (~800 lines) 🔴 CRITICAL

**Purpose:** CI-V radio control commands

**What it does:**
- Send CI-V commands to radio
- PTT control (on/off)
- Frequency tuning
- Mode selection (USB, LSB, FM, etc.)
- Power control (0-100%)
- RF Gain, SQL, NR controls
- Filter selection
- Band selection
- VFO, Split, Tune controls
- Status polling

**Functions (~30):**
```go
func (c *civControl) setPTT(on bool)
func (c *civControl) setFrequency(freq uint32)
func (c *civControl) setOperatingMode(mode operatingMode)
func (c *civControl) setPwr(pwr int)
func (c *civControl) setRFGain(gain int)
func (c *civControl) incPwr()
func (c *civControl) decPwr()
func (c *civControl) toggleTune()
func (c *civControl) toggleDataMode()
// ... 20+ more functions
```

**CI-V Protocol:**
```
Format: FE FE <radio_addr> <controller_addr> <command> <data> FD

Examples:
PTT On:    FE FE 94 E0 1C 00 01 FD
PTT Off:   FE FE 94 E0 1C 00 00 FD
Set Freq:  FE FE 94 E0 05 <freq_bcd> FD
Set Mode:  FE FE 94 E0 06 <mode> <filter> FD
```

**Complexity:** High
- Many commands to implement
- BCD encoding for frequency
- Mode enumeration
- Error handling
- Response parsing

**Estimated Time:** 4-5 hours

---

### 2. rigctld.go (~250 lines) 🟡 IMPORTANT

**Purpose:** Hamlib rigctld protocol server

**What it does:**
- TCP server (default port 4532)
- Implements hamlib protocol
- Allows external programs to control radio
- Used by: fldigi, WSJT-X, Log4OM, etc.

**Protocol Examples:**
```
Client → Server
F 14250000      # Set frequency
M USB 2400      # Set mode
T 1             # PTT on
T 0             # PTT off

Server → Client
RPRT 0          # Success
```

**Commands to Implement (~20):**
```
f / F - Get/Set frequency
m / M - Get/Set mode
t / T - Get/Set PTT
v / V - Get/Set VFO
l / L - Get/Set power level
s - Get status
q - Quit
```

**Complexity:** Medium
- Simple line-based protocol
- TCP server with accept loop
- Command parsing
- Calls civcontrol functions

**Estimated Time:** 2-3 hours

---

### 3. serialstream.go (~150 lines) 🟡 IMPORTANT

**Purpose:** Serial data tunneling

**What it does:**
- Receives serial packets from radio
- Sends serial commands to radio
- Creates virtual serial port (PTY)
- Allows external programs to access radio's serial port

**Components:**
- Packet receive handler
- Packet transmit handler
- PTY (pseudo-terminal) creation
- Data forwarding

**Use Case:**
```
Radio Serial Port
      ↓ (over network)
serialstream.go
      ↓ (via PTY)
/dev/pts/X
      ↓
External Program (hamlib, etc.)
```

**Complexity:** Medium
- PTY handling (POSIX)
- Packet encoding/decoding
- Bidirectional forwarding
- Buffer management

**Estimated Time:** 2-3 hours

---

### 4. serialtcpsrv.go (~80 lines) 🟢 OPTIONAL

**Purpose:** Serial over TCP server

**What it does:**
- TCP server for serial data
- Alternative to PTY
- Simpler for network clients

**Why Optional:**
- PTY (serialstream) is more flexible
- Most tools prefer PTY
- Can be added later if needed

**Complexity:** Low
- Simple TCP accept loop
- Forward data to/from serial stream

**Estimated Time:** 1 hour

---

### 5. serial-linux.go (~60 lines) 🟢 OPTIONAL

**Purpose:** Linux-specific serial port handling

**What it does:**
- Open serial port device
- Set baud rate, parity, etc.
- Read/write operations

**Why Optional:**
- Only needed if connecting to local serial port
- Most use cases are network-only
- Can use system serial tools instead

**Complexity:** Low
- Standard termios operations
- Similar to keyboard terminal handling

**Estimated Time:** 1 hour

---

## Prioritized Implementation Order

### Phase 1: Core Radio Control (Essential)
1. **civcontrol.go** → civcontrol.c (~800 lines, 4-5 hours)
   - Enables all radio control
   - Required for hotkeys to work
   - Most complex but well-documented protocol

### Phase 2: External Integration (Important)
2. **rigctld.go** → rigctld.c (~250 lines, 2-3 hours)
   - Enables hamlib integration
   - Allows external programs to control radio
   - Simple protocol

3. **serialstream.go** → serialstream.c (~150 lines, 2-3 hours)
   - Enables serial port access
   - Required for advanced features
   - PTY handling

### Phase 3: Optional Enhancements
4. **serialtcpsrv.go** → serialtcpsrv.c (~80 lines, 1 hour)
   - Alternative serial access method
   - Nice to have

5. **serial-linux.go** → serial-linux.c (~60 lines, 1 hour)
   - Local serial port support
   - Edge case

---

## Effort Summary

**Must Have (Phase 1+2):**
- civcontrol.go: 4-5 hours
- rigctld.go: 2-3 hours
- serialstream.go: 2-3 hours
- **Total: 8-11 hours**

**Nice to Have (Phase 3):**
- serialtcpsrv.go: 1 hour
- serial-linux.go: 1 hour
- **Total: 2 hours**

**Grand Total: 10-13 hours to 100% completion**

---

## Current Completion Status

**Lines Translated:**
- Already done: ~5,100 lines (79%)
- Remaining critical: ~1,200 lines (19%)
- Remaining optional: ~140 lines (2%)

**Functional Completion:**
- Network protocol: 100% ✅
- Audio streaming: 95% ✅
- User interface: 100% ✅
- System integration: 100% ✅
- **Radio control: 0%** ❌ ← civcontrol.go needed
- **External integration: 0%** ❌ ← rigctld.go + serialstream.go needed

---

## Recommendation

### Minimum Viable Product (MVP)
Implement **Phase 1+2** to get a fully functional radio control app:

1. **civcontrol.c** - Enables all radio control features
2. **rigctld.c** - Enables external program integration
3. **serialstream.c** - Enables serial port access

**Result:** Complete, production-ready application in 8-11 hours

### Optional Enhancement
Add **Phase 3** for complete feature parity:
- serialtcpsrv.c
- serial-linux.c

**Result:** 100% feature-complete in 10-13 hours

---

## Next Steps

**Immediate Priority:**
1. Start with **civcontrol.go** (most critical, most complex)
2. Follow with **rigctld.go** (enables external tools)
3. Complete with **serialstream.go** (rounds out features)

**The foundation is rock-solid.** What remains is straightforward protocol implementation with well-documented standards (CI-V, hamlib, PTY).

---

**Current Status: ~79% complete (by line count)**
**Current Status: ~85% complete (by functionality - core done)**
**Time to MVP: 8-11 hours**
**Time to 100%: 10-13 hours**
