#include "hotkeys.h"
#include "log.h"
#include "audio.h"
#include "status_log.h"
#include <signal.h>
#include <stdio.h>

// Forward declarations for civ_control functions (will be in civcontrol.c)
extern int civ_control_toggle_tune(void);
extern int civ_control_inc_pwr(void);
extern int civ_control_dec_pwr(void);
extern int civ_control_set_pwr(int percent);
extern int civ_control_set_rf_gain(int percent);
extern int civ_control_inc_rf_gain(void);
extern int civ_control_dec_rf_gain(void);
extern int civ_control_inc_sql(void);
extern int civ_control_dec_sql(void);
extern int civ_control_inc_nr(void);
extern int civ_control_dec_nr(void);
extern int civ_control_toggle_nr(void);
extern int civ_control_inc_freq(void);
extern int civ_control_dec_freq(void);
extern int civ_control_inc_ts(void);
extern int civ_control_dec_ts(void);
extern int civ_control_inc_operating_mode(void);
extern int civ_control_dec_operating_mode(void);
extern int civ_control_inc_filter(void);
extern int civ_control_dec_filter(void);
extern int civ_control_toggle_data_mode(void);
extern int civ_control_inc_band(void);
extern int civ_control_dec_band(void);
extern int civ_control_toggle_preamp(void);
extern int civ_control_toggle_agc(void);
extern int civ_control_toggle_vfo(void);
extern int civ_control_toggle_split(void);

// External quit channel flag
extern volatile sig_atomic_t g_quit_requested;

void handle_hotkey(char key) {
    log_debug("hotkey: got key 0x%02x '%c'", (uint8_t)key, key >= 32 ? key : '.');
    int result;
    
    switch (key) {
    case 'l':
        audio_toggle_playback();
        break;
        
    case ' ':  // Space
        audio_toggle_recording();
        break;
        
    case 't':
        if ((result = civ_control_toggle_tune()) != 0) {
            log_error("can't toggle tune");
        }
        break;
        
    case '+':
        if ((result = civ_control_inc_pwr()) != 0) {
            log_error("can't increase power");
        }
        break;
        
    case '-':
        if ((result = civ_control_dec_pwr()) != 0) {
            log_error("can't decrease power");
        }
        break;
        
    // Power levels 0-100%
    case '0':
        if ((result = civ_control_set_pwr(0)) != 0) {
            log_error("can't set power");
        }
        break;
    case '1':
        if ((result = civ_control_set_pwr(10)) != 0) {
            log_error("can't set power");
        }
        break;
    case '2':
        if ((result = civ_control_set_pwr(20)) != 0) {
            log_error("can't set power");
        }
        break;
    case '3':
        if ((result = civ_control_set_pwr(30)) != 0) {
            log_error("can't set power");
        }
        break;
    case '4':
        if ((result = civ_control_set_pwr(40)) != 0) {
            log_error("can't set power");
        }
        break;
    case '5':
        if ((result = civ_control_set_pwr(50)) != 0) {
            log_error("can't set power");
        }
        break;
    case '6':
        if ((result = civ_control_set_pwr(60)) != 0) {
            log_error("can't set power");
        }
        break;
    case '7':
        if ((result = civ_control_set_pwr(70)) != 0) {
            log_error("can't set power");
        }
        break;
    case '8':
        if ((result = civ_control_set_pwr(80)) != 0) {
            log_error("can't set power");
        }
        break;
    case '9':
        if ((result = civ_control_set_pwr(90)) != 0) {
            log_error("can't set power");
        }
        break;
    case ')':
        if ((result = civ_control_set_pwr(100)) != 0) {
            log_error("can't set power");
        }
        break;
        
    // RF Gain levels with special characters
    case '!':
        if ((result = civ_control_set_rf_gain(10)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '@':
        if ((result = civ_control_set_rf_gain(20)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '#':
        if ((result = civ_control_set_rf_gain(30)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '$':
        if ((result = civ_control_set_rf_gain(40)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '%':
        if ((result = civ_control_set_rf_gain(50)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '^':
        if ((result = civ_control_set_rf_gain(60)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '&':
        if ((result = civ_control_set_rf_gain(70)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '*':
        if ((result = civ_control_set_rf_gain(80)) != 0) {
            log_error("can't set rfgain");
        }
        break;
    case '(':
        if ((result = civ_control_set_rf_gain(90)) != 0) {
            log_error("can't set rfgain");
        }
        break;
        
    // RF Gain inc/dec
    case '\'':
        if ((result = civ_control_inc_rf_gain()) != 0) {
            log_error("can't increase rf gain");
        }
        break;
    case ';':
        if ((result = civ_control_dec_rf_gain()) != 0) {
            log_error("can't decrease rf gain");
        }
        break;
        
    // SQL inc/dec
    case '"':
        if ((result = civ_control_inc_sql()) != 0) {
            log_error("can't increase sql");
        }
        break;
    case ':':
        if ((result = civ_control_dec_sql()) != 0) {
            log_error("can't decrease sql");
        }
        break;
        
    // Noise reduction
    case '.':
        if ((result = civ_control_inc_nr()) != 0) {
            log_error("can't increase nr");
        }
        break;
    case ',':
        if ((result = civ_control_dec_nr()) != 0) {
            log_error("can't decrease nr");
        }
        break;
    case '/':
        if ((result = civ_control_toggle_nr()) != 0) {
            log_error("can't toggle nr");
        }
        break;
        
    // Frequency
    case ']':
        if ((result = civ_control_inc_freq()) != 0) {
            log_error("can't increase freq");
        }
        break;
    case '[':
        if ((result = civ_control_dec_freq()) != 0) {
            log_error("can't decrease freq");
        }
        break;
        
    // Tuning step
    case '}':
        if ((result = civ_control_inc_ts()) != 0) {
            log_error("can't increase ts");
        }
        break;
    case '{':
        if ((result = civ_control_dec_ts()) != 0) {
            log_error("can't decrease ts");
        }
        break;
        
    // Operating mode
    case 'm':
        if ((result = civ_control_inc_operating_mode()) != 0) {
            log_error("can't change mode");
        }
        break;
    case 'n':
        if ((result = civ_control_dec_operating_mode()) != 0) {
            log_error("can't change mode");
        }
        break;
        
    // Filter
    case 'f':
        if ((result = civ_control_inc_filter()) != 0) {
            log_error("can't change filter");
        }
        break;
    case 'd':
        if ((result = civ_control_dec_filter()) != 0) {
            log_error("can't change filter");
        }
        break;
        
    case 'D':
        if ((result = civ_control_toggle_data_mode()) != 0) {
            log_error("can't change datamode");
        }
        break;
        
    // Band
    case 'b':
        if ((result = civ_control_inc_band()) != 0) {
            log_error("can't change band");
        }
        break;
    case 'v':
        if ((result = civ_control_dec_band()) != 0) {
            log_error("can't change band");
        }
        break;
        
    // Preamp
    case 'p':
        if ((result = civ_control_toggle_preamp()) != 0) {
            log_error("can't change preamp");
        }
        break;
        
    // AGC
    case 'a':
        if ((result = civ_control_toggle_agc()) != 0) {
            log_error("can't change agc");
        }
        break;
        
    // VFO
    case 'o':
        if ((result = civ_control_toggle_vfo()) != 0) {
            log_error("can't change vfo");
        }
        break;
        
    // Split
    case 's':
        if ((result = civ_control_toggle_split()) != 0) {
            log_error("can't change split");
        }
        break;
        
    // Clear screen (Enter key)
    case '\n':
    case '\r':
        if (status_log_is_realtime()) {
            status_log_clear_internal();
            printf("\n");
            status_log_print();
        }
        break;
        
    // Quit
    case 'q':
    case 'Q':
        g_quit_requested = 1;
        break;
        
    default:
        // Ignore unknown keys
        break;
    }
}
