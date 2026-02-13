#include "serial_support.h"
#include "keyboard.h"
#include "rigctld.h"
#include "serial_stream.h"
#include <stdbool.h>
#include <stdlib.h>


void keyboard_init(void) {
    keyboard_initialized = true;
}

void keyboard_deinit(void) {
    keyboard_initialized = false;
}

// Serial support stubs
void serial_tcp_srv_deinit(void) {
    // TODO: implement
}

void serial_port_deinit(void) {
    // TODO: implement
}





// Rigctld stubs
int rigctld_init_if_needed(void) {
    // TODO: implement
    return 0;
}

void rigctld_deinit(void) {
    // TODO: implement
}

// Serial stream stubs
int serial_stream_init(serial_stream_t* s, const char* device_name) {
    (void)s;
    (void)device_name;
    // TODO: implement
    return 0;
}

void serial_stream_deinit(serial_stream_t* s) {
    (void)s;
    // TODO: implement
}

// CIV control stubs (for hotkeys.c until civcontrol.c is implemented)
int civ_control_toggle_tune(void) { return -1; }
int civ_control_inc_pwr(void) { return -1; }
int civ_control_dec_pwr(void) { return -1; }
int civ_control_set_pwr(int percent) { (void)percent; return -1; }
int civ_control_set_rf_gain(int percent) { (void)percent; return -1; }
int civ_control_inc_rf_gain(void) { return -1; }
int civ_control_dec_rf_gain(void) { return -1; }
int civ_control_inc_sql(void) { return -1; }
int civ_control_dec_sql(void) { return -1; }
int civ_control_inc_nr(void) { return -1; }
int civ_control_dec_nr(void) { return -1; }
int civ_control_toggle_nr(void) { return -1; }
int civ_control_inc_freq(void) { return -1; }
int civ_control_dec_freq(void) { return -1; }
int civ_control_inc_ts(void) { return -1; }
int civ_control_dec_ts(void) { return -1; }
int civ_control_inc_operating_mode(void) { return -1; }
int civ_control_dec_operating_mode(void) { return -1; }
int civ_control_inc_filter(void) { return -1; }
int civ_control_dec_filter(void) { return -1; }
int civ_control_toggle_data_mode(void) { return -1; }
int civ_control_inc_band(void) { return -1; }
int civ_control_dec_band(void) { return -1; }
int civ_control_toggle_preamp(void) { return -1; }
int civ_control_toggle_agc(void) { return -1; }
int civ_control_toggle_vfo(void) { return -1; }
int civ_control_toggle_split(void) { return -1; }

// CI-V control stubs (for serial_stream.c until civcontrol.c is implemented)
int civ_control_init(void* stream) { (void)stream; return 0; }
void civ_control_deinit(void) { }
bool civ_control_decode(const uint8_t* data, size_t len) { 
    (void)data; (void)len; 
    return true;  // Accept all for now
}

// More CIV control stubs for rigctld
int civ_control_set_main_vfo_freq(uint32_t freq) { (void)freq; return 0; }
int civ_control_set_sub_vfo_freq(uint32_t freq) { (void)freq; return 0; }
int civ_control_set_vfo(uint8_t vfo) { (void)vfo; return 0; }
int civ_control_set_split(int mode) { (void)mode; return 0; }
