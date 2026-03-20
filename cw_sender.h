#ifndef KAPPANHANG_CW_SENDER_H
#define KAPPANHANG_CW_SENDER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

//
// CW message buffer limits
//

#define CW_MAX_MSG_LEN      30         // Radio CI-V buffer: 30 characters max
#define CW_SPEED_MIN         6         // Minimum keying speed (WPM)
#define CW_SPEED_MAX        48         // Maximum keying speed (WPM)
#define CW_SPEED_DEFAULT    30         // Default keying speed (WPM)
#define CW_BEACON_DEFAULT  120         // Default beacon interval (seconds)
#define CW_BEACON_MIN        5         // Minimum beacon interval (seconds)
#define CW_BEACON_MAX    86400         // Maximum beacon interval (1 day)

//
// CW sender state
//

typedef struct {
	bool     active;                   // CW sender thread running?
	bool     stop_requested;           // Stop requested?
	bool     beacon_mode;              // Beacon (repeat) mode?
	uint32_t beacon_interval_sec;      // Beacon interval in seconds
	uint8_t  speed;                    // CW speed in WPM (6-48)
	char     message[CW_MAX_MSG_LEN + 1]; // Message text (null-terminated)
	size_t   message_len;              // Message length
} cw_sender_state_t;

extern cw_sender_state_t g_cw_sender;

//
// Character validation
//

bool cw_is_valid_char(char c);
bool cw_validate_message(const char *msg, size_t len);

//
// Speed conversion (WPM to CI-V BCD value)
//

void cw_wpm_to_bcd(uint8_t wpm, uint8_t bcd_out[2]);

//
// CI-V CW commands
//

int cw_send_speed(uint8_t wpm);
int cw_send_message(const char *msg, size_t len);
int cw_send_stop(void);

//
// Beacon interval parsing (accepts plain seconds, or suffix m/h)
//

int cw_parse_interval(const char *str, uint32_t *out_seconds);

//
// One-shot CW send (CLI --cw mode, called from main after connect)
//

int cw_run_oneshot(void);

//
// Beacon loop (CLI --cw --beacon mode, runs until quit)
//

int cw_run_beacon(void);

#endif // KAPPANHANG_CW_SENDER_H
