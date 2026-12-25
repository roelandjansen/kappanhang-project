#include "cw_sender.h"
#include "civ_control.h"
#include "args.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>

//
// CW sender - send CW messages via CI-V command 0x17
//
// The ICOM CI-V protocol supports sending CW text through command 0x17.
// The radio's internal keyer generates the Morse code at the configured
// speed (command 0x14 0x0C).
//
// Constraints:
//   - Maximum 30 characters per CI-V message
//   - Speed range: 6 to 48 WPM
//   - 0xFF stops CW transmission immediately
//   - Accepted characters: A-Z, 0-9, space, / ? . - , : ' ( ) = + " @ ^
//   - The radio must be in CW mode with break-in enabled for
//     automatic TX/RX switching
//
// Longer messages are split into 30-character chunks and sent
// sequentially with a delay between chunks.
//

//
// Global CW sender state
//

cw_sender_state_t g_cw_sender = {0};

extern volatile sig_atomic_t g_quit_requested;

//
// Forward declaration for CI-V address helper (from civ_control.c)
//

extern civ_control_t g_civ_control;

//
// Retry helper for CI-V commands
//
// send_cmd() has a 100ms rate limiter that silently rejects commands
// sent too quickly.  After mode switches or initial connect, the
// command queue may still be busy.  This retries with increasing
// back-off to ride out the rate limiter.
//

#define CW_RETRY_COUNT    5
#define CW_RETRY_BASE_MS  150

//
// Valid CW character set
//
// Characters accepted by the ICOM CI-V 0x17 command.
// Space (0x20) is a valid inter-word separator.
//

static const char CW_VALID_CHARS[] =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZ"
	"0123456789"
	" /?.,-:'()=+\"@^";

//
// Check if a single character is valid for CW transmission
//

bool cw_is_valid_char(char c) {
	char upper = (c >= 'a' && c <= 'z') ? c - 32 : c;
	return strchr(CW_VALID_CHARS, upper) != NULL;
}

//
// Validate an entire message string
//
// Returns true if all characters are valid and length is within bounds.
// Logs the first invalid character found.
//

bool cw_validate_message(const char *msg, size_t len) {
	if (len == 0) {
		log_error("cw: empty message");
		return false;
	}

	for (size_t i = 0; i < len; i++) {
		if (!cw_is_valid_char(msg[i])) {
			log_error("cw: invalid character '%c' (0x%02x) at position %zu",
			          msg[i], (uint8_t)msg[i], i);
			return false;
		}
	}

	return true;
}

//
// Convert WPM speed to CI-V BCD value
//
// The CI-V keying speed register (0x14 0x0C) uses BCD encoding:
//   0x00 0x00 = 6 WPM (minimum)
//   0x02 0x55 = 48 WPM (maximum)
//
// Linear interpolation: value = (wpm - 6) * 255 / 42
// BCD encoding: high nibbles = tens/ones, split across two bytes.
//

void cw_wpm_to_bcd(uint8_t wpm, uint8_t bcd_out[2]) {
	if (wpm < CW_SPEED_MIN) wpm = CW_SPEED_MIN;
	if (wpm > CW_SPEED_MAX) wpm = CW_SPEED_MAX;

	// Linear map: 6 WPM → 0, 48 WPM → 255
	int raw = ((int)(wpm - CW_SPEED_MIN) * 255) / (CW_SPEED_MAX - CW_SPEED_MIN);
	if (raw > 255) raw = 255;

	// Convert to ICOM BCD: value 0-255 → 0x0000-0x0255
	// High byte = hundreds digit in BCD
	// Low byte  = tens and ones in BCD
	int hundreds = raw / 100;
	int remainder = raw % 100;
	int tens = remainder / 10;
	int ones = remainder % 10;

	bcd_out[0] = (uint8_t)((hundreds / 10) << 4 | (hundreds % 10));
	bcd_out[1] = (uint8_t)((tens << 4) | ones);
}

//
// Send CW keying speed via CI-V (command 0x14, sub 0x0C)
//

int cw_send_speed(uint8_t wpm) {
	if (wpm < CW_SPEED_MIN || wpm > CW_SPEED_MAX) {
		log_error("cw: speed %d out of range (%d-%d WPM)",
		          wpm, CW_SPEED_MIN, CW_SPEED_MAX);
		return -1;
	}

	uint8_t bcd[2];
	cw_wpm_to_bcd(wpm, bcd);

	log_debug("cw: setting speed to %d WPM (BCD: %02x %02x)", wpm, bcd[0], bcd[1]);
	return civ_control_set_cw_speed(bcd);
}

//
// Send a CW message chunk via CI-V (command 0x17)
//
// The message is sent as ASCII bytes in the CI-V data field.
// Lowercase letters are converted to uppercase.
// Maximum 30 characters per packet.
//

int cw_send_message(const char *msg, size_t len) {
	if (len == 0 || len > CW_MAX_MSG_LEN) {
		log_error("cw: message length %zu out of range (1-%d)",
		          len, CW_MAX_MSG_LEN);
		return -1;
	}

	// Convert to uppercase for CI-V
	char upper[CW_MAX_MSG_LEN + 1];
	for (size_t i = 0; i < len; i++) {
		upper[i] = (msg[i] >= 'a' && msg[i] <= 'z') ? msg[i] - 32 : msg[i];
	}

	log_debug("cw: sending \"%.*s\" (%zu chars)", (int)len, upper, len);
	return civ_control_send_cw_message((const uint8_t *)upper, len);
}

//
// Stop CW transmission immediately (send 0xFF)
//

int cw_send_stop(void) {
	log_print("cw: stopping transmission");
	return civ_control_send_cw_stop();
}

//
// Parse beacon interval string
//
// Accepts:
//   "120"   → 120 seconds
//   "2m"    → 120 seconds
//   "1h"    → 3600 seconds
//
// Returns 0 on success, -1 on error.
//

int cw_parse_interval(const char *str, uint32_t *out_seconds) {
	if (!str || !str[0]) {
		log_error("cw: empty interval");
		return -1;
	}

	char *endptr;
	errno = 0;
	long val = strtol(str, &endptr, 10);

	// The upper limit first: val * multiplier must not wrap below
	if (errno != 0 || endptr == str || val < 1 || val > CW_BEACON_MAX) {
		log_error("cw: invalid interval: %s", str);
		return -1;
	}

	uint32_t multiplier = 1;

	if (*endptr == 'm' || *endptr == 'M') {
		multiplier = 60;
		endptr++;
	} else if (*endptr == 'h' || *endptr == 'H') {
		multiplier = 3600;
		endptr++;
	} else if (*endptr == 's' || *endptr == 'S') {
		multiplier = 1;
		endptr++;
	}

	if (*endptr != '\0') {
		log_error("cw: invalid interval suffix: %s", str);
		return -1;
	}

	uint32_t seconds = (uint32_t)val * multiplier;
	if (seconds < CW_BEACON_MIN || seconds > CW_BEACON_MAX) {
		log_error("cw: interval %u seconds out of range (%d-%d)",
		          seconds, CW_BEACON_MIN, CW_BEACON_MAX);
		return -1;
	}

	*out_seconds = seconds;
	return 0;
}

//
// Send a full message, splitting into 30-char chunks if needed
//
// Waits between chunks to allow the radio to process each one.
// The delay is a rough estimate based on WPM and message length.
//

static int cw_send_full_message(const char *msg, size_t len, uint8_t wpm) {
	size_t offset = 0;

	while (offset < len && !g_quit_requested) {
		size_t chunk_len = len - offset;
		if (chunk_len > CW_MAX_MSG_LEN)
			chunk_len = CW_MAX_MSG_LEN;

		// Retry each chunk to ride out rate limiter
		int rc = -1;
		for (int attempt = 0; attempt < CW_RETRY_COUNT && rc != 0; attempt++) {
			rc = cw_send_message(msg + offset, chunk_len);
			if (rc != 0) usleep(CW_RETRY_BASE_MS * (uint32_t)(attempt + 1) * 1000);
		}
		if (rc != 0) return rc;

		// Convert chunk to uppercase for log display
		char display[CW_MAX_MSG_LEN + 1];
		for (size_t i = 0; i < chunk_len; i++)
			display[i] = (msg[offset + i] >= 'a' && msg[offset + i] <= 'z')
			             ? msg[offset + i] - 32 : msg[offset + i];
		display[chunk_len] = '\0';
		log_print("cw: sent \"%s\" (%zu chars)", display, chunk_len);

		offset += chunk_len;

		// If more chunks follow, wait for the radio to finish keying
		// this chunk before sending the next one.
		//
		// The radio's 0x17 buffer does NOT queue: a new command while
		// keying replaces the current buffer and restarts.
		//
		// With break-in enabled, the radio asserts PTT during keying
		// and drops it when done. We watch for PTT to go high (keying
		// started), then wait for it to drop (keying finished).
		//
		// Fallback: if PTT doesn't go high within 2 seconds (break-in
		// might be off), fall back to a timing estimate.
		//
		if (offset < len) {
			// Wait for PTT to assert (keying started)
			bool ptt_seen = false;
			for (int i = 0; i < 20 && !g_quit_requested; i++) {
				usleep(100000);  // 100ms
				if (g_civ_control.ptt) {
					ptt_seen = true;
					break;
				}
			}

			if (ptt_seen) {
				// Wait for PTT to drop (keying finished)
				log_debug("cw: PTT active, waiting for keying to finish");
				uint32_t max_wait_ms = 60000;  // 60s absolute max
				uint32_t waited_ms = 0;
				while (g_civ_control.ptt && waited_ms < max_wait_ms && !g_quit_requested) {
					usleep(100000);  // 100ms
					waited_ms += 100;
				}
				if (g_civ_control.ptt) {
					log_print("cw: PTT still active after %u ms, sending next chunk anyway",
					          waited_ms);
				}
				// Small gap after PTT drops to let the radio settle
				usleep(300000);
			} else {
				// Break-in not active or PTT not detected — fall back
				// to timing estimate
				log_debug("cw: PTT not detected, using timing estimate");
				uint32_t ms_per_char = 14000 / (wpm > 0 ? wpm : CW_SPEED_DEFAULT);
				uint32_t wait_ms = (uint32_t)chunk_len * ms_per_char + 3000;
				usleep(wait_ms * 1000);
			}
		}
	}

	return 0;
}

//
// One-shot CW send (CLI --cw mode)
//
// Called from main() after connection is established and power-on
// is confirmed. Sets CW speed, sends the message, waits for
// completion, then signals exit.
//

int cw_run_oneshot(void) {
	const char *msg = args_cw_message;
	size_t len = strlen(msg);

	if (!cw_validate_message(msg, len)) return -1;

	//
	// Ensure CW mode and enable break-in (CLI one-shot only).
	// Break-in is forced only in CLI mode (--cw) where the intent is
	// to transmit immediately. The interactive cw hotkey command does
	// not touch break-in — the operator controls it via bk.
	//

	int rc = civ_control_ensure_cw_mode();
	if (rc != 0) {
		log_error("cw: failed to switch to CW mode");
		return rc;
	}
	usleep(500000);
	log_print("cw: enabling semi break-in");
	civ_control_set_breakin(1);
	usleep(500000);

	uint8_t speed = (uint8_t)args_cw_speed;

	// Set keying speed (retry to ride out rate limiter)
	rc = -1;
	for (int attempt = 0; attempt < CW_RETRY_COUNT && rc != 0; attempt++) {
		rc = cw_send_speed(speed);
		if (rc != 0) usleep(CW_RETRY_BASE_MS * (uint32_t)(attempt + 1) * 1000);
	}
	if (rc != 0) {
		log_error("cw: failed to set speed after retries");
		return rc;
	}
	log_print("cw: speed set to %d WPM", speed);

	// Let speed command take effect
	usleep(1000000);  // 1s — radio needs time after speed change

	// Send message (retry first chunk)
	rc = -1;
	for (int attempt = 0; attempt < CW_RETRY_COUNT && rc != 0; attempt++) {
		rc = cw_send_full_message(msg, len, speed);
		if (rc != 0) usleep(CW_RETRY_BASE_MS * (uint32_t)(attempt + 1) * 1000);
	}
	if (rc != 0) {
		log_error("cw: failed to send message after retries");
		return rc;
	}

	// Wait for transmission to complete (PTT drop)
	bool ptt_seen = false;
	for (int i = 0; i < 20 && !g_quit_requested; i++) {
		usleep(100000);
		if (g_civ_control.ptt) { ptt_seen = true; break; }
	}
	if (ptt_seen) {
		log_print("cw: waiting for keying to finish...");
		uint32_t max_wait_ms = 60000;
		uint32_t waited_ms = 0;
		while (g_civ_control.ptt && waited_ms < max_wait_ms && !g_quit_requested) {
			usleep(100000);
			waited_ms += 100;
		}
		log_print("cw: keying complete");
	} else {
		// Fallback timing estimate if PTT not detected
		uint32_t ms_per_char = 14000 / speed;
		uint32_t total_ms = (uint32_t)len * ms_per_char + 3000;
		log_print("cw: waiting ~%u ms for transmission to complete", total_ms);
		usleep(total_ms * 1000);
	}

	return 0;
}

//
// Beacon loop (CLI --cw --beacon mode)
//
// Sends the CW message repeatedly at the configured interval.
// Runs until quit is requested (Ctrl-C or signal).
//

int cw_run_beacon(void) {
	const char *msg = args_cw_message;
	size_t len = strlen(msg);

	if (!cw_validate_message(msg, len)) return -1;

	//
	// Ensure CW mode and enable break-in (CLI beacon only).
	// Same rationale as cw_run_oneshot — CLI implies transmit intent.
	//

	int rc = civ_control_ensure_cw_mode();
	if (rc != 0) {
		log_error("cw: failed to switch to CW mode");
		return rc;
	}
	usleep(500000);
	log_print("cw: enabling semi break-in");
	civ_control_set_breakin(1);
	usleep(500000);

	uint8_t speed = (uint8_t)args_cw_speed;

	// Set keying speed once (retry to ride out rate limiter)
	rc = -1;
	for (int attempt = 0; attempt < CW_RETRY_COUNT && rc != 0; attempt++) {
		rc = cw_send_speed(speed);
		if (rc != 0) usleep(CW_RETRY_BASE_MS * (uint32_t)(attempt + 1) * 1000);
	}
	if (rc != 0) {
		log_error("cw: failed to set speed after retries");
		return rc;
	}
	log_print("cw: speed set to %d WPM", speed);
	usleep(1000000);  // 1s — radio needs time after speed change before accepting CW text

	uint32_t interval = args_cw_beacon_interval;
	log_print("cw: beacon mode — \"%s\" every %u seconds at %d WPM",
	          msg, interval, speed);

	g_cw_sender.active = true;
	g_cw_sender.beacon_mode = true;

	while (!g_quit_requested) {
		rc = cw_send_full_message(msg, len, speed);
		if (rc != 0) {
			log_error("cw: beacon send failed");
			break;
		}

		// Wait for keying to finish (PTT drop), then wait beacon interval
		bool ptt_seen = false;
		for (int i = 0; i < 20 && !g_quit_requested; i++) {
			usleep(100000);
			if (g_civ_control.ptt) { ptt_seen = true; break; }
		}
		if (ptt_seen) {
			uint32_t max_wait_ms = 60000;
			uint32_t waited_ms = 0;
			while (g_civ_control.ptt && waited_ms < max_wait_ms && !g_quit_requested) {
				usleep(100000);
				waited_ms += 100;
			}
		}

		// Sleep beacon interval in 1-second increments to check quit flag
		uint32_t total_wait_ms = interval * 1000;
		uint32_t waited_ms = 0;

		while (waited_ms < total_wait_ms && !g_quit_requested) {
			uint32_t sleep_ms = total_wait_ms - waited_ms;
			if (sleep_ms > 1000) sleep_ms = 1000;
			usleep(sleep_ms * 1000);
			waited_ms += sleep_ms;
		}
	}

	g_cw_sender.active = false;
	g_cw_sender.beacon_mode = false;

	log_print("cw: beacon stopped");
	return 0;
}
