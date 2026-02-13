# civcontrol.c Implementation Guide

## Current Status

**Completed: 345 lines** (in /home/claude/kappanhang/civcontrol.c)

Includes:
- ✅ Data tables (modes, filters, bands)
- ✅ BCD encoding/decoding
- ✅ Command management (init_cmd, send_cmd, pending list)
- ✅ Partial decode functions (mode, VFO, split, TS, VFO freq)

**Remaining: ~455 lines**

Needs:
- More decode functions (PTT, power, meters, etc.)
- All control functions (setPTT, setPwr, etc.)
- Main decode dispatcher
- Main loop
- Init/deinit

---

## Implementation Pattern

All control functions follow this pattern:

```c
int civ_control_set_ptt(bool enable) {
    civ_control_t* civ = &g_civ_control;
    
    uint8_t b = enable ? 1 : 0;
    
    // Build CI-V packet
    uint8_t packet[] = {
        0xFE, 0xFE,                    // Start markers
        CIV_ADDRESS, 0xE0,             // Radio addr, Controller addr
        0x1C, 0x00, b,                 // Command: PTT, sub: 0, data: on/off
        0xFD                           // End marker
    };
    
    static civ_cmd_t cmd;
    init_cmd(&cmd, "setPTT", packet, sizeof(packet));
    
    // Set timeout if enabling PTT
    if (enable) {
        civ->ptt_timeout_at = time(NULL) + PTT_TIMEOUT_SEC;
    }
    
    return send_cmd(civ, &cmd);
}
```

---

## Remaining Control Functions (~200 lines)

### Power Control
```c
int civ_control_set_pwr(int percent) {
    uint16_t v = (uint16_t)(0x0255 * (percent / 100.0));
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0,
                        0x14, 0x0A, v >> 8, v & 0xFF, 0xFD};
    static civ_cmd_t cmd;
    init_cmd(&cmd, "setPwr", packet, sizeof(packet));
    return send_cmd(&g_civ_control, &cmd);
}

int civ_control_inc_pwr(void) {
    if (g_civ_control.pwr_percent < 100)
        return civ_control_set_pwr(g_civ_control.pwr_percent + 1);
    return 0;
}

int civ_control_dec_pwr(void) {
    if (g_civ_control.pwr_percent > 0)
        return civ_control_set_pwr(g_civ_control.pwr_percent - 1);
    return 0;
}
```

### Frequency Control
```c
int civ_control_set_main_vfo_freq(uint32_t freq) {
    uint8_t bcd[5];
    encode_freq_data(freq, bcd);
    
    uint8_t packet[] = {0xFE, 0xFE, CIV_ADDRESS, 0xE0,
                        0x25, 0x00, bcd[0], bcd[1], bcd[2], bcd[3], bcd[4], 0xFD};
    static civ_cmd_t cmd;
    init_cmd(&cmd, "setFreq", packet, sizeof(packet));
    return send_cmd(&g_civ_control, &cmd);
}

int civ_control_inc_freq(void) {
    return civ_control_set_main_vfo_freq(g_civ_control.freq + g_civ_control.ts);
}

int civ_control_dec_freq(void) {
    return civ_control_set_main_vfo_freq(g_civ_control.freq - g_civ_control.ts);
}
```

**Repeat this pattern for:**
- RF Gain (0x14 0x02)
- SQL (0x14 0x03)
- NR (0x14 0x06)
- Mode (0x06)
- Filter (0x06)
- Data mode (0x1A 0x06)
- Band (uses setFreq with band table)
- Preamp (0x16 0x02)
- AGC (0x16 0x12)
- VFO (0x07)
- Split (0x0F)
- TS (0x10)
- Tune (0x1C 0x01)

---

## Remaining Decode Functions (~100 lines)

### Transmit Status (0x1C)
```c
static bool decode_transmit_status(civ_control_t* civ, const uint8_t* payload, size_t len,
                                   civ_cmd_t* get_cmd, civ_cmd_t* set_ptt_cmd, civ_cmd_t* set_tune_cmd) {
    if (len < 2) return !get_cmd->pending && !set_ptt_cmd->pending;
    
    if (payload[0] == 0x00) {  // PTT
        civ->ptt = (payload[1] == 1);
        status_log_report_ptt(civ->ptt, civ->tune);
        if (set_ptt_cmd->pending) {
            remove_pending_cmd(civ, set_ptt_cmd);
            return false;
        }
    } else if (payload[0] == 0x01) {  // Tune
        civ->tune = (payload[1] == 2);
        status_log_report_ptt(civ->ptt, civ->tune);
        if (set_tune_cmd->pending) {
            remove_pending_cmd(civ, set_tune_cmd);
            return false;
        }
    }
    
    if (get_cmd->pending) {
        remove_pending_cmd(civ, get_cmd);
        return false;
    }
    return true;
}
```

### Power/Levels (0x14)
```c
static bool decode_power_levels(civ_control_t* civ, const uint8_t* payload, size_t len) {
    if (len < 3) return true;
    
    uint16_t hex = (payload[1] << 8) | payload[2];
    int percent = (int)round((hex / 0x0255) * 100);
    
    switch (payload[0]) {
        case 0x02:  // RF Gain
            civ->rf_gain_percent = percent;
            status_log_report_rf_gain(percent);
            break;
        case 0x03:  // SQL
            civ->sql_percent = percent;
            status_log_report_sql(percent);
            break;
        case 0x06:  // NR
            civ->nr_percent = percent;
            status_log_report_nr(percent);
            break;
        case 0x0A:  // Power
            civ->pwr_percent = percent;
            status_log_report_tx_power(percent);
            break;
    }
    return true;
}
```

### Meters (0x15)
```c
static bool decode_meters(civ_control_t* civ, const uint8_t* payload, size_t len) {
    if (len < 3) return true;
    
    uint16_t hex = (payload[1] << 8) | payload[2];
    
    switch (payload[0]) {
        case 0x02: {  // S-meter
            int s_value = (int)round(((hex / 0x0241) * 18));
            char s_str[16];
            if (s_value <= 9) {
                snprintf(s_str, sizeof(s_str), "S%d", s_value);
            } else {
                int over = (s_value - 9) * 10;
                if (over > 60) over = 60;
                snprintf(s_str, sizeof(s_str), "S9+%d", over);
            }
            civ->last_s_received_at = time(NULL);
            status_log_report_s(s_str);
            break;
        }
        case 0x12:  // SWR
            civ->last_swr_received_at = time(NULL);
            status_log_report_swr(((hex / 0x0120) * 2) + 1);
            break;
        case 0x15:  // Voltage
            status_log_report_vd((hex / 0x0241) * 16);
            break;
    }
    return true;
}
```

**Repeat for:**
- Data mode & OVF (0x1A)
- Preamp/AGC/NR (0x16)
- VFO mode (0x26)

---

## Main Decode Dispatcher (~50 lines)

```c
bool civ_control_decode(const uint8_t* data, size_t len) {
    if (len < 6 || data[0] != 0xFE || data[1] != 0xFE || data[len-1] != 0xFD) {
        return true;  // Not a CI-V packet
    }
    
    const uint8_t* payload = data + 5;
    size_t payload_len = len - 6;
    
    civ_control_t* civ = &g_civ_control;
    
    pthread_mutex_lock(&civ->mutex);
    
    bool forward = true;
    
    switch (data[4]) {  // Command byte
        case 0x01:  // Mode
        case 0x04:
        case 0x06:
            forward = decode_mode(civ, payload, payload_len, &civ->set_mode_cmd);
            break;
        case 0x07:  // VFO
            forward = decode_vfo(civ, payload, payload_len, &civ->set_vfo_cmd);
            break;
        case 0x0F:  // Split
            forward = decode_split(civ, payload, payload_len, 
                                  &civ->get_split_cmd, &civ->set_split_cmd);
            break;
        case 0x10:  // TS
            forward = decode_ts(civ, payload, payload_len,
                               &civ->get_ts_cmd, &civ->set_ts_cmd);
            break;
        case 0x14:  // Power/Levels
            forward = decode_power_levels(civ, payload, payload_len);
            break;
        case 0x15:  // Meters
            forward = decode_meters(civ, payload, payload_len);
            break;
        case 0x1A:  // Data mode / OVF
            forward = decode_data_mode_ovf(civ, payload, payload_len);
            break;
        case 0x1C:  // PTT/Tune
            forward = decode_transmit_status(civ, payload, payload_len,
                                            &civ->get_tx_cmd, &civ->set_ptt_cmd, &civ->set_tune_cmd);
            break;
        case 0x16:  // Preamp/AGC/NR
            forward = decode_preamp_agc_nr(civ, payload, payload_len);
            break;
        case 0x25:  // VFO Freq
            forward = decode_vfo_freq(civ, payload, payload_len,
                                     &civ->get_main_freq_cmd, &civ->set_main_freq_cmd,
                                     &civ->get_sub_freq_cmd, &civ->set_sub_freq_cmd);
            break;
        case 0x26:  // VFO Mode
            forward = decode_vfo_mode(civ, payload, payload_len);
            break;
    }
    
    pthread_mutex_unlock(&civ->mutex);
    
    return forward;
}
```

---

## Main Loop (~50 lines)

```c
static void* civ_control_loop(void* arg) {
    civ_control_t* civ = (civ_control_t*)arg;
    
    time_t last_poll = time(NULL);
    
    while (!civ->stop_requested) {
        time_t now = time(NULL);
        
        // Status polling every second
        if (now - last_poll >= STATUS_POLL_INTERVAL_SEC) {
            last_poll = now;
            
            if (civ->ptt || civ->tune) {
                if (now - civ->last_swr_received_at >= STATUS_POLL_INTERVAL_SEC) {
                    get_swr(civ);
                }
            } else {
                if (now - civ->last_s_received_at >= STATUS_POLL_INTERVAL_SEC) {
                    get_s_meter(civ);
                }
                if (now - civ->last_ovf_received_at >= STATUS_POLL_INTERVAL_SEC) {
                    get_ovf(civ);
                }
            }
            
            if (now - civ->last_vfo_freq_received_at >= STATUS_POLL_INTERVAL_SEC) {
                get_both_vfo_freq(civ);
            }
        }
        
        // Check for command retries
        pthread_mutex_lock(&civ->mutex);
        for (size_t i = 0; i < civ->pending_cmds_count; i++) {
            if (now - civ->pending_cmds[i].sent_at >= 1) {  // 500ms in Go, simplified to 1s
                log_debug("retrying cmd %s", civ->pending_cmds[i].name);
                send_cmd(civ, &civ->pending_cmds[i]);
            }
        }
        pthread_mutex_unlock(&civ->mutex);
        
        // Check PTT timeout
        if (civ->ptt && civ->ptt_timeout_at > 0 && now >= civ->ptt_timeout_at) {
            civ_control_set_ptt(false);
        }
        
        // Check tune timeout
        if (civ->tune && civ->tune_timeout_at > 0 && now >= civ->tune_timeout_at) {
            civ_control_toggle_tune();
        }
        
        sleep(1);
    }
    
    return NULL;
}
```

---

## Init/Deinit (~50 lines)

```c
int civ_control_init(serial_stream_t* stream) {
    civ_control_t* civ = &g_civ_control;
    
    memset(civ, 0, sizeof(civ_control_t));
    civ->stream = stream;
    
    pthread_mutex_init(&civ->mutex, NULL);
    
    // Query initial state
    get_both_vfo_freq(civ);
    get_both_vfo_mode(civ);
    get_pwr(civ);
    get_transmit_status(civ);
    get_preamp(civ);
    get_agc(civ);
    get_vd(civ);
    get_s_meter(civ);
    get_ovf(civ);
    get_swr(civ);
    get_ts(civ);
    get_rf_gain(civ);
    get_sql(civ);
    get_nr(civ);
    get_nr_enabled(civ);
    get_split(civ);
    
    // Start main loop thread
    civ->stop_requested = false;
    civ->running = true;
    
    if (pthread_create(&civ->thread, NULL, civ_control_loop, civ) != 0) {
        log_error("failed to create civ control thread");
        return -1;
    }
    
    return 0;
}

void civ_control_deinit(void) {
    civ_control_t* civ = &g_civ_control;
    
    if (!civ->running) {
        return;
    }
    
    civ->stop_requested = true;
    pthread_join(civ->thread, NULL);
    
    pthread_mutex_destroy(&civ->mutex);
    
    if (civ->pending_cmds) {
        free(civ->pending_cmds);
    }
    
    civ->running = false;
}
```

---

## Complete File Structure

```
civcontrol.c (~800 lines total):

1. Includes & Data Tables (100 lines) ✅ DONE
2. Helper Functions (BCD, command mgmt) (150 lines) ✅ DONE  
3. Decode Functions (15 functions x 15 lines) (225 lines) ⚠️ PARTIAL
4. Control Functions (30 functions x 10 lines) (300 lines) ❌ TODO
5. Main decode dispatcher (50 lines) ❌ TODO
6. Main loop (50 lines) ❌ TODO
7. Init/Deinit (50 lines) ❌ TODO
```

**Current: 345 lines**
**Remaining: ~455 lines**

---

## To Complete

1. Add remaining decode functions (~100 lines)
2. Add all control functions (~300 lines)
3. Add main decode dispatcher (~50 lines)
4. Add main loop (~50 lines)
5. Add init/deinit (~50 lines)

**Estimated time: 3-4 hours of focused work**

---

## Testing Plan

Once complete:

1. **Compile Test:**
   ```bash
   gcc -c civcontrol.c -o civcontrol.o
   ```

2. **Link Test:**
   ```bash
   make
   ```

3. **Unit Tests:**
   - Test BCD encoding: 14250000 → 0x00 0x00 0x25 0x14 0x00
   - Test command building
   - Test decode functions

4. **Integration Test:**
   ```bash
   ./kappanhang --host 192.168.1.100
   # Press 't' for tune
   # Press space for PTT
   # Press '[' / ']' for freq
   ```

5. **Real Hardware:**
   - Connect to IC-705
   - Test all 50+ hotkeys
   - Verify status updates
   - Check timeouts

---

## Summary

The civcontrol.c file is **43% complete** (345 / 800 lines).

**What's done:**
- ✅ Data structures and tables
- ✅ BCD encoding/decoding
- ✅ Command management
- ✅ Some decode functions

**What's needed:**
- More decode functions
- All control functions  
- Main decode dispatcher
- Main loop
- Init/deinit

**This guide provides all the patterns needed to complete the remaining 455 lines.**

Each function is straightforward and follows a clear template. The hardest parts (BCD, command management) are done!
