#include "hotkeys.h"
#include "audio_stream.h"
#include "log.h"
#include "status_log.h"
#include <signal.h>
#include <stdio.h>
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
extern int civ_control_power_on(void);
extern int civ_control_power_off(void);
extern volatile sig_atomic_t g_quit_requested;
#define HOTKEY_CMD(call, errmsg) do { if ((call) != 0) log_error(errmsg); } while(0)
void handle_hotkey(char key) {
    log_debug("hotkey: got key 0x%02x '%c'", (uint8_t)key, key >= 32 ? key : '.');
    switch (key) {
    case 'l':   audio_stream_toggle_playback();  break;
    case ' ':   audio_stream_toggle_recording(); break;
    case 't':   HOTKEY_CMD(civ_control_toggle_tune(),           "can't toggle tune");    break;
    case '+':   HOTKEY_CMD(civ_control_inc_pwr(),               "can't increase power"); break;
    case '-':   HOTKEY_CMD(civ_control_dec_pwr(),               "can't decrease power"); break;
    case '0':   HOTKEY_CMD(civ_control_set_pwr(0),              "can't set power"); break;
    case '1':   HOTKEY_CMD(civ_control_set_pwr(10),             "can't set power"); break;
    case '2':   HOTKEY_CMD(civ_control_set_pwr(20),             "can't set power"); break;
    case '3':   HOTKEY_CMD(civ_control_set_pwr(30),             "can't set power"); break;
    case '4':   HOTKEY_CMD(civ_control_set_pwr(40),             "can't set power"); break;
    case '5':   HOTKEY_CMD(civ_control_set_pwr(50),             "can't set power"); break;
    case '6':   HOTKEY_CMD(civ_control_set_pwr(60),             "can't set power"); break;
    case '7':   HOTKEY_CMD(civ_control_set_pwr(70),             "can't set power"); break;
    case '8':   HOTKEY_CMD(civ_control_set_pwr(80),             "can't set power"); break;
    case '9':   HOTKEY_CMD(civ_control_set_pwr(90),             "can't set power"); break;
    case ')':   HOTKEY_CMD(civ_control_set_pwr(100),            "can't set power"); break;
    case '!':   HOTKEY_CMD(civ_control_set_rf_gain(10),         "can't set rfgain"); break;
    case '@':   HOTKEY_CMD(civ_control_set_rf_gain(20),         "can't set rfgain"); break;
    case '#':   HOTKEY_CMD(civ_control_set_rf_gain(30),         "can't set rfgain"); break;
    case '$':   HOTKEY_CMD(civ_control_set_rf_gain(40),         "can't set rfgain"); break;
    case '%':   HOTKEY_CMD(civ_control_set_rf_gain(50),         "can't set rfgain"); break;
    case '^':   HOTKEY_CMD(civ_control_set_rf_gain(60),         "can't set rfgain"); break;
    case '&':   HOTKEY_CMD(civ_control_set_rf_gain(70),         "can't set rfgain"); break;
    case '*':   HOTKEY_CMD(civ_control_set_rf_gain(80),         "can't set rfgain"); break;
    case '(':   HOTKEY_CMD(civ_control_set_rf_gain(90),         "can't set rfgain"); break;
    case '\'':  HOTKEY_CMD(civ_control_inc_rf_gain(),           "can't increase rf gain"); break;
    case ';':   HOTKEY_CMD(civ_control_dec_rf_gain(),           "can't decrease rf gain"); break;
    case '"':   HOTKEY_CMD(civ_control_inc_sql(),               "can't increase sql"); break;
    case ':':   HOTKEY_CMD(civ_control_dec_sql(),               "can't decrease sql"); break;
    case '.':   HOTKEY_CMD(civ_control_inc_nr(),                "can't increase nr");  break;
    case ',':   HOTKEY_CMD(civ_control_dec_nr(),                "can't decrease nr");  break;
    case '/':   HOTKEY_CMD(civ_control_toggle_nr(),             "can't toggle nr");    break;
    case ']':   HOTKEY_CMD(civ_control_inc_freq(),              "can't increase freq"); break;
    case '[':   HOTKEY_CMD(civ_control_dec_freq(),              "can't decrease freq"); break;
    case '}':   HOTKEY_CMD(civ_control_inc_ts(),                "can't increase ts"); break;
    case '{':   HOTKEY_CMD(civ_control_dec_ts(),                "can't decrease ts"); break;
    case 'm':   HOTKEY_CMD(civ_control_inc_operating_mode(),    "can't change mode"); break;
    case 'n':   HOTKEY_CMD(civ_control_dec_operating_mode(),    "can't change mode"); break;
    case 'f':   HOTKEY_CMD(civ_control_inc_filter(),            "can't change filter");  break;
    case 'd':   HOTKEY_CMD(civ_control_dec_filter(),            "can't change filter");  break;
    case 'D':   HOTKEY_CMD(civ_control_toggle_data_mode(),      "can't change datamode"); break;
    case 'b':   HOTKEY_CMD(civ_control_inc_band(),              "can't change band"); break;
    case 'v':   HOTKEY_CMD(civ_control_dec_band(),              "can't change band"); break;
    case 'p':   HOTKEY_CMD(civ_control_toggle_preamp(),         "can't change preamp"); break;
    case 'a':   HOTKEY_CMD(civ_control_toggle_agc(),            "can't change agc");   break;
    case 'o':   HOTKEY_CMD(civ_control_toggle_vfo(),            "can't change vfo");   break;
    case 's':   HOTKEY_CMD(civ_control_toggle_split(),          "can't change split"); break;
    // Power control hotkeys
    // 'P' = power on (wake from standby)
    // 'X' = power off (send to standby)
    case 'P':   HOTKEY_CMD(civ_control_power_on(),              "can't send power-on");  break;
    case 'X':   HOTKEY_CMD(civ_control_power_off(),             "can't send power-off"); break;
    case '\n':
    case '\r':
        if (status_log_is_realtime()) {
            status_log_clear_internal();
            printf("\n");
            status_log_print();
        }
        break;
    case 'q':
    case 'Q':
        g_quit_requested = 1;
        break;
    default:
        break;
    }
}
