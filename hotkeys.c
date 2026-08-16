#include "hotkeys.h"
#include "civ_control.h"
#include "control_stream.h"
#include "log.h"
#include "audio_stream.h"
#include "status_log.h"
#include "freq_validation.h"
#include "cw_sender.h"
#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

//
// Hotkey dispatcher - keyboard command interface for radio control
//
// This module handles single-key commands for controlling the radio.
// Supports:
// - Immediate commands (single keypress executes action)
// - Escape sequences (arrow keys arrive as ESC [ A/B/C/D)
// - Frequency command mode (F <digits> Enter sets frequency)
// - Standby mode (limited commands when radio is off)
// - Not connected mode (limited commands before connection established)
//

extern volatile sig_atomic_t g_quit_requested;
extern control_stream_t g_control_stream;

//
// Path to HF propagation script (installed alongside kappanhang binary)
//

#ifndef HF_PROPAGATION_SCRIPT
#define HF_PROPAGATION_SCRIPT "/usr/local/bin/hf-propagation.sh"
#endif

//
// Run the HF propagation script with flags (no shell, no user input)
// flags: string like "-UH" or "-A" or NULL for show all
//

static void run_propagation(const char *flags) {
	pid_t pid = fork();
	if (pid < 0) {
		log_error("can't fork for propagation script");
		return;
	}
	if (pid == 0) {
		// Child: exec the script directly, no shell involved
		if (flags && flags[0]) {
			execl(HF_PROPAGATION_SCRIPT, "hf-propagation.sh", flags, (char *)NULL);
		} else {
			execl(HF_PROPAGATION_SCRIPT, "hf-propagation.sh", "-A", (char *)NULL);
		}
		// If execl returns, the script is missing
		_exit(127);
	}
	// Parent: wait for child to finish
	int status;
	waitpid(pid, &status, 0);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
		log_error("propagation script not found: %s", HF_PROPAGATION_SCRIPT);
	}
}

//
// Helper macro for hotkey commands with error logging
//

#define HOTKEY_CMD(call, errmsg) do { if ((call) != 0) log_error(errmsg); } while(0)

//
// Print hotkey help
//

static void print_hotkey_help(void) {
	printf("\n"
	       "Hotkeys:\n"
	       "  ?               This help\n"
	       "  i               Show status info (uptime, RTT, bandwidth, packet loss)\n"
	       "  q / Q           Quit\n"
	       "  P               Power on (wake from standby)\n"
	       "  X               Power off (send to standby)\n"
	       "  l               Toggle audio monitor (listen)\n"
	       "  k               Toggle RX audio source (rig <-> KiwiSDR)\n"
	       "  Space           Toggle TX/RX (PTT)\n"
	       "  t               Toggle antenna tuner on/off\n"
	       "  T               Start tune cycle\n"
	       "  M <name> Enter  Set mode by name prefix (LSB USB AM CW CW-R RTTY RTTY-R FM WFM DV)\n"
	       "  f               Cycle filter (FIL1/FIL2/FIL3)\n"
	       "  d               Cycle data mode (off/D1/D2/D3)\n"
	       "  I <n> Enter  Set MOD input by name prefix (MIC ACC MIC+ACC USB LAN) — sticky\n"
	       "  → / ←           Frequency +/- (by tuning step)\n"
	       "  ↑ / ↓           Band next / prev\n"
	       "  } / {           Tuning step next / prev\n"
	       "  > / <           Frequency +/- 1 MHz\n"
	       "  p               Toggle preamp\n"
	       "  a               Toggle AGC\n"
	       "  V A/B/M/S       Select VFO (A=VFO-A/Main, B=VFO-B/Sub, M=Main, S=Sub)\n"
	       "  V D             Toggle dualwatch (sub receiver on/off)\n"
	       "  V T             Toggle tracking (sub follows main)\n"
	       "  V X             Exchange main/sub\n"
	       "  V =             Set sub = main (zero offset)\n"
	       "  V E             Equalize main/sub (radio copies main to sub)\n"
	       "  V P             Toggle split\n"
	       "  + / -           TX power +/-\n"
	       "  0-9 )           TX power 0-100%%\n"
	       "  G + / G -       RF gain +/-\n"
	       "  S + / S -       Squelch +/-\n"
	       "  N R/B           Noise reduction/blanker (NR toggle, NR+/-, NB toggle, NB+/-)\n"
	       "  nf auto/man/off Notch filter (auto-completes after first letter)\n"
	       "  F <freq> Enter  Set frequency (e.g. F 14.200). A/M=main, S/B=sub\n"
	       "  F Enter         Show current frequency/mode/filter\n"
	       "  cw <text> Enter Send CW message (max 30 chars, auto-switches to CW mode)\n"
	       "  bk off/semi/full Set break-in mode (auto-completes after first letter)\n"
	       "  W <flags>       HF propagation (W=all, WA=all, WU=time, WG=geomag, WH=bands, WP=spots, W?=help)\n"
	       "\n");
}

//
// Escape sequence handling for arrow keys
//
// Arrow keys arrive as 3-byte sequences: ESC [ A/B/C/D
// - ESC [ A = Up arrow    (band next)
// - ESC [ B = Down arrow  (band prev)
// - ESC [ C = Right arrow (freq +)
// - ESC [ D = Left arrow  (freq -)
//
// We accumulate bytes in esc_buf and process when complete.
//

static char esc_buf[4] = {0};  // Escape sequence buffer
static int  esc_len    = 0;    // Current length of sequence

//
// Process complete escape sequence (3 bytes: ESC [ A/B/C/D)
//
// Arrow keys can generate many repeats when held down. We throttle them to
// prevent overwhelming the command queue (which causes "can't increase freq" errors).
//

static struct timespec last_arrow_time = {0};

static void handle_escape_sequence(void) {
	if (esc_len == 3 && esc_buf[0] == '\x1b' && esc_buf[1] == '[') {
		// Throttle: only process arrow key if 50ms has passed since last one
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		
		uint64_t elapsed_ms = (now.tv_sec - last_arrow_time.tv_sec) * 1000 +
		                      (now.tv_nsec - last_arrow_time.tv_nsec) / 1000000;
		
		if (elapsed_ms < 50 && last_arrow_time.tv_sec != 0) {
			// Too fast, skip this repeat
			esc_len = 0;
			memset(esc_buf, 0, sizeof(esc_buf));
			return;
		}
		
		last_arrow_time = now;
		
		switch (esc_buf[2]) {
		case 'A': HOTKEY_CMD(civ_control_inc_band(),  "can't change band");   break;  // Up arrow
		case 'B': HOTKEY_CMD(civ_control_dec_band(),  "can't change band");   break;  // Down arrow
		case 'C': HOTKEY_CMD(civ_control_inc_freq(),  "can't increase freq"); break;  // Right arrow
		case 'D': HOTKEY_CMD(civ_control_dec_freq(),  "can't decrease freq"); break;  // Left arrow
		default: break;
		}
	}
	// Reset buffer for next sequence
	esc_len = 0;
	memset(esc_buf, 0, sizeof(esc_buf));
}

//
// Frequency command mode
//
// 'F' enters frequency command mode where user types digits (and optional dots)
// followed by Enter.
// Examples:
//   F 14200000 Enter    → 14.200.000 Hz
//   F 14.200.000 Enter  → 14.200.000 Hz
//   F 14.2 Enter        → 14.200.000 Hz  (last group right-padded to 3 digits)
//   F 14. Enter             → 14.000.000 Hz  (missing groups filled with 000)
//   F 3.630 Enter           → 3.630.000 Hz
//   F 3.63 Enter            → 3.630.000 Hz
//   F 1.298.375.000 Enter   → 1298.375 MHz (IC-9700 23cm)
//   F 1.298.375. Enter      → 1298.375 MHz
//   F Enter                   → Show current frequency/mode/filter
//   F ESC                   → Cancel
//
// Backspace (DEL or BS) removes last character.
// Non-digit, non-dot keys are silently ignored.
//

static char freq_buf[20] = {0};  // Frequency input buffer (digits and dots)
static int  freq_len     = 0;    // Current buffer length
static bool freq_mode    = false; // Frequency command mode active?
static bool freq_target_sub = false; // Target SUB VFO instead of MAIN

//
// Reset frequency command mode
//

static void freq_cmd_reset(void) {
	freq_len  = 0;
	freq_mode = false;
	freq_target_sub = false;
	memset(freq_buf, 0, sizeof(freq_buf));
}

//
// Expand a dot-formatted or plain frequency string to a raw Hz value.
//
// Rules for dot notation:
//   Each dot separates a 3-digit group (MHz.kHz.Hz).
//   The last typed group is right-padded to 3 digits with zeros.
//   Missing trailing groups are filled with 000.
//
//   Examples:
//     "14200000"   → 14200000
//     "14.200.000" → 14200000
//     "14."        → 14000000
//     "14.2"       → 14200000
//     "3.630"      → 3630000
//     "3.63"       → 3630000
//
// Returns 0 on parse error.
//

//
// Handle keypress in frequency command mode
//

static void freq_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		freq_cmd_reset();
		return;
	}

	// Enter executes command
	if (key == '\n' || key == '\r') {
		printf("\n");
		if (freq_len == 0) {
			// Empty buffer: show current freq/mode/filter
			if (g_control_stream.common.connected)
				civ_control_print_freqmode();
			freq_cmd_reset();
			return;
		}
		if (freq_len > 0) {
			if (!g_control_stream.common.connected ||
			    g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
				// Not ready — discard silently
			} else {
				uint32_t freq = freq_parse(freq_buf);
				if (freq > 0) {
					// Validate frequency for radio model
					if (freq_validate((uint64_t)freq, (radio_model_t)g_civ_control.radio_model) == 0) {
						int result;
						if (freq_target_sub && g_civ_control.has_sub_rx) {
							result = civ_control_set_sub_vfo_freq(freq);
						} else {
							result = civ_control_set_main_vfo_freq(freq);
						}
						if (result == 0)
							civ_control_print_freqmode();
						else
							log_error("can't set freq");
					}
					// freq_validate() already logged the error with range info
				} else {
					log_print("invalid frequency: %s", freq_buf);
				}
			}
		}
		freq_cmd_reset();
		return;
	}

	// S/B at start of input targets SUB VFO
	if ((key == 'S' || key == 's' || key == 'B' || key == 'b') && freq_len == 0 && !freq_target_sub) {
		if (g_civ_control.has_sub_rx) {
			freq_target_sub = true;
			printf("%c ", toupper(key));
			fflush(stdout);
		} else {
			log_print("sub receiver not supported on this model");
			freq_cmd_reset();
		}
		return;
	}

	// A/M at start of input explicitly targets MAIN VFO (already the default)
	if ((key == 'A' || key == 'a' || key == 'M' || key == 'm') && freq_len == 0 && !freq_target_sub) {
		printf("%c ", toupper(key));
		fflush(stdout);
		return;
	}

	// Backspace removes last character (both DEL and BS)
	if ((key == 0x7F || key == 0x08) && freq_len > 0) {
		freq_len--;
		freq_buf[freq_len] = '\0';
		// Erase from screen: backspace, space (overwrite), backspace again
		printf("\b \b");
		fflush(stdout);
		return;
	}

	// Accumulate digits and dots
	if (freq_len < (int)sizeof(freq_buf) - 1) {
		if (key >= '0' && key <= '9') {
			freq_buf[freq_len++] = key;
			putchar(key);
			fflush(stdout);
		} else if (key == '.') {
			// Allow dot only if there's at least one digit already
			// and no more than 2 dots (MHz.kHz.Hz = max 2 separators)
			int ndots = 0;
			for (int i = 0; i < freq_len; i++)
				if (freq_buf[i] == '.') ndots++;
			if (freq_len > 0 && ndots < 3) {
				freq_buf[freq_len++] = key;
				putchar(key);
				fflush(stdout);
			}
		}
	}

	// All other keys silently ignored in frequency mode
}

//
// Mode command mode
//
// 'M' enters mode command mode where the user types a mode name prefix.
// Input is matched case-insensitively against the mode table:
//   LSB, USB, AM, CW, CW-R, RTTY, RTTY-R, FM, WFM, DV
//
// Examples:
//   M U Enter   → USB  (unique prefix)
//   M US        → USB  (auto-confirmed, unique)
//   M CW Enter  → CW
//   M CW-       → CW-R (auto-confirmed, unique)
//   M ESC       → cancel
//
// Backspace removes the last character.
// Non-alphanumeric keys (except '-') are silently ignored.
//

static char mode_buf[16] = {0};  // Mode name buffer
static int  mode_len     = 0;    // Current buffer length
static bool mode_mode    = false; // Mode command mode active?
static int  mode_hint_len = 0;   // Length of dimmed hint currently on screen (0=none)

//
// Reset mode command mode
//

static void mode_cmd_reset(void) {
	mode_len      = 0;
	mode_mode     = false;
	mode_hint_len = 0;
	memset(mode_buf, 0, sizeof(mode_buf));
}

//
// Count prefix matches via civ_control and return first match name
//

static int mode_cmd_count_matches(const char **first_name_out) {
	return civ_control_match_mode_prefix(mode_buf, first_name_out);
}

//
// Handle keypress in mode command mode
//

static void mode_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		if (mode_hint_len > 0) {
			for (int i = 0; i < mode_hint_len; i++)
				printf("\b \b");
			mode_hint_len = 0;
		}
		printf("\n");
		mode_cmd_reset();
		return;
	}

	// Enter executes command
	if (key == '\n' || key == '\r') {
		if (mode_hint_len > 0) {
			for (int i = 0; i < mode_hint_len; i++)
				printf("\b \b");
			mode_hint_len = 0;
		}
		printf("\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (mode_len == 0) {
			civ_control_print_freqmode();
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard set silently
		} else {
			const char *first_name;
			int matches = mode_cmd_count_matches(&first_name);
			if (matches == 0) {
				log_print("unknown mode: %s", mode_buf);
			} else {
				if (civ_control_set_operating_mode_by_name(mode_buf) != 0)
					log_error("can't set mode");
			}
		}
		mode_cmd_reset();
		return;
	}

	// Backspace removes last character
	if ((key == 0x7F || key == 0x08) && mode_len > 0) {
		// Erase hint first if cursor is at end of it
		if (mode_hint_len > 0) {
			for (int i = 0; i < mode_hint_len; i++)
				printf("\b \b");
			mode_hint_len = 0;
		}
		mode_len--;
		mode_buf[mode_len] = '\0';
		printf("\b \b");
		fflush(stdout);
		return;
	}

	// Accept alphanumeric and '-' (for CW-R, RTTY-R)
	if ((key >= 'A' && key <= 'Z') || (key >= 'a' && key <= 'z') || key == '-') {
		if (mode_len < (int)sizeof(mode_buf) - 1) {
			// Always store and echo uppercase
			char upper = (key >= 'a' && key <= 'z') ? key - 32 : key;

			// If a hint is showing with cursor at end (ambiguous case), the
			// hinted text is on screen but not yet in mode_buf. Accept it now
			// so the new character appends correctly.
			if (mode_hint_len > 0) {
				const char *full;
				mode_cmd_count_matches(&full);
				if (full) {
					// Copy the hinted suffix into mode_buf
					size_t hint_start = (size_t)mode_len;
					size_t full_len   = strlen(full);
					for (size_t i = hint_start; i < full_len && mode_len < (int)sizeof(mode_buf) - 1; i++)
						mode_buf[mode_len++] = full[i];
					mode_buf[mode_len] = '\0';
				}
				mode_hint_len = 0;
				// The hint text is already on screen — no need to reprint it.
			}

			mode_buf[mode_len++] = upper;
			mode_buf[mode_len]   = '\0';
			putchar(upper);
			fflush(stdout);

			// Auto-confirm when input uniquely identifies one mode
			// and the buffer length equals that mode's full name length.
			// For multiple matches, show the first match as a hint (Enter selects it).
			const char *full;
			int matches = mode_cmd_count_matches(&full);
			if (matches >= 1) {
				size_t full_len = strlen(full);
				if (matches == 1 && (size_t)mode_len == full_len) {
					// Unique exact match — auto-confirm immediately
					printf("\n");
					if (civ_control_set_operating_mode_by_name(mode_buf) != 0)
						log_error("can't set mode");
					mode_cmd_reset();
					return;
				}
				if ((size_t)mode_len < full_len) {
					// Show remaining suffix of first match dimmed.
					// Ambiguous (matches>1): leave cursor at end so '-' can be typed.
					// Unique but incomplete (matches==1): backspace to typed position.
					size_t hint_chars = full_len - (size_t)mode_len;
					printf("\x1b[2m%s\x1b[0m", full + mode_len);
					if (matches == 1) {
						for (size_t i = 0; i < hint_chars; i++)
							putchar('\b');
						mode_hint_len = 0;
					} else {
						mode_hint_len = (int)hint_chars;
					}
					fflush(stdout);
				}
			} else {
				// No match — reject the character
				mode_len--;
				mode_buf[mode_len] = '\0';
				printf("\b \b");
				fflush(stdout);
			}
		}
		return;
	}

	// All other keys silently ignored
}

//
// MOD input command mode
//
// 'I' enters MOD input command mode where the user types a source name prefix.
// Input is matched case-insensitively against the mod source table:
//   MIC, ACC, MIC+ACC, USB, LAN
//
// Examples:
//   I L          → LAN  (unique prefix, auto-confirmed)
//   I M Enter    → MIC  (ambiguous: MIC vs MIC+ACC, Enter selects first)
//   I M + Enter  → MIC+ACC ('+' disambiguates)
//   I U          → USB  (unique prefix, auto-confirmed)
//   I A          → ACC  (unique prefix, auto-confirmed)
//   I ESC        → cancel
//
// When set via this command, the MOD source is "user-sticky":
// it will NOT be restored to the original value on shutdown.
//

static char modin_buf[16] = {0};     // MOD input name buffer
static int  modin_len     = 0;       // Current buffer length
static bool modin_mode    = false;   // MOD input command mode active?
static int  modin_hint_len = 0;      // Length of dimmed hint on screen

//
// Reset MOD input command mode
//

static void modin_cmd_reset(void) {
	modin_len      = 0;
	modin_mode     = false;
	modin_hint_len = 0;
	memset(modin_buf, 0, sizeof(modin_buf));
}

//
// Count prefix matches via civ_control and return first match name
//

static int modin_cmd_count_matches(const char **first_name_out) {
	return civ_control_match_mod_source_prefix(modin_buf, first_name_out);
}

//
// Handle keypress in MOD input command mode
//

static void modin_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		if (modin_hint_len > 0) {
			for (int i = 0; i < modin_hint_len; i++)
				printf("\b \b");
			modin_hint_len = 0;
		}
		printf("\n");
		modin_cmd_reset();
		return;
	}

	// Enter executes command
	if (key == '\n' || key == '\r') {
		if (modin_hint_len > 0) {
			for (int i = 0; i < modin_hint_len; i++)
				printf("\b \b");
			modin_hint_len = 0;
		}
		printf("\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (modin_len == 0) {
			// Bare "I Enter" — show current MOD source
			civ_control_query_mod_source();
		} else {
			const char *first_name;
			int matches = modin_cmd_count_matches(&first_name);
			if (matches == 0) {
				log_print("unknown MOD input: %s", modin_buf);
			} else {
				if (civ_control_set_mod_source_by_name(modin_buf) != 0)
					log_error("can't set MOD input");
			}
		}
		modin_cmd_reset();
		return;
	}

	// Backspace removes last character
	if ((key == 0x7F || key == 0x08) && modin_len > 0) {
		if (modin_hint_len > 0) {
			for (int i = 0; i < modin_hint_len; i++)
				printf("\b \b");
			modin_hint_len = 0;
		}
		modin_len--;
		modin_buf[modin_len] = '\0';
		printf("\b \b");
		fflush(stdout);
		return;
	}

	// Accept alphanumeric and '+' (for MIC+ACC)
	if ((key >= 'A' && key <= 'Z') || (key >= 'a' && key <= 'z') || key == '+') {
		if (modin_len < (int)sizeof(modin_buf) - 1) {
			char upper = (key >= 'a' && key <= 'z') ? key - 32 : key;

			// Accept hinted text into buffer if hint is showing
			if (modin_hint_len > 0) {
				const char *full;
				modin_cmd_count_matches(&full);
				if (full) {
					size_t hint_start = (size_t)modin_len;
					size_t full_len   = strlen(full);
					for (size_t i = hint_start; i < full_len && modin_len < (int)sizeof(modin_buf) - 1; i++)
						modin_buf[modin_len++] = full[i];
					modin_buf[modin_len] = '\0';
				}
				modin_hint_len = 0;
			}

			modin_buf[modin_len++] = upper;
			modin_buf[modin_len]   = '\0';
			putchar(upper);
			fflush(stdout);

			// Auto-confirm or show hint
			const char *full;
			int matches = modin_cmd_count_matches(&full);
			if (matches >= 1) {
				size_t full_len = strlen(full);
				if (matches == 1 && (size_t)modin_len == full_len) {
					// Unique exact match — auto-confirm
					printf("\n");
					if (civ_control_set_mod_source_by_name(modin_buf) != 0)
						log_error("can't set MOD input");
					modin_cmd_reset();
					return;
				}
				if ((size_t)modin_len < full_len) {
					size_t hint_chars = full_len - (size_t)modin_len;
					printf("\x1b[2m%s\x1b[0m", full + modin_len);
					if (matches == 1) {
						for (size_t i = 0; i < hint_chars; i++)
							putchar('\b');
						modin_hint_len = 0;
					} else {
						modin_hint_len = (int)hint_chars;
					}
					fflush(stdout);
				}
			} else {
				// No match — reject the character
				modin_len--;
				modin_buf[modin_len] = '\0';
				printf("\b \b");
				fflush(stdout);
			}
		}
		return;
	}

	// All other keys silently ignored
}

//
// Squelch command mode
//
// 'S' enters squelch command mode where user presses + or -.
// Examples:
//   S +       → Squelch increase
//   S -       → Squelch decrease
//   S ESC     → Cancel
//
// This is simpler than frequency/mode modes (no buffer, just wait for +/-).
//

static bool squelch_mode = false; // Squelch command mode active?

//
// Reset squelch command mode
//

static void squelch_cmd_reset(void) {
	squelch_mode = false;
}

//
// Handle keypress in squelch command mode
//

static void squelch_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		squelch_cmd_reset();
		return;
	}

	// + increases squelch
	if (key == '+') {
		printf("+\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_inc_sql() != 0)
				log_error("can't increase squelch");
		}
		squelch_cmd_reset();
		return;
	}

	// - decreases squelch
	if (key == '-') {
		printf("-\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_dec_sql() != 0)
				log_error("can't decrease squelch");
		}
		squelch_cmd_reset();
		return;
	}

	// All other keys: show help and cancel
	printf("\n");
	log_print("press + or - after S, or ESC to cancel");
	squelch_cmd_reset();
}

//
// RF gain command mode
//
// 'G' enters RF gain command mode where user presses + or -.
// Examples:
//   G +       → RF gain increase
//   G -       → RF gain decrease
//   G ESC     → Cancel
//

static bool rfgain_mode = false; // RF gain command mode active?

//
// Reset RF gain command mode
//

static void rfgain_cmd_reset(void) {
	rfgain_mode = false;
}

//
// Handle keypress in RF gain command mode
//

static void rfgain_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		rfgain_cmd_reset();
		return;
	}

	// + increases RF gain
	if (key == '+') {
		printf("+\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_inc_rf_gain() != 0)
				log_error("can't increase rf gain");
		}
		rfgain_cmd_reset();
		return;
	}

	// - decreases RF gain
	if (key == '-') {
		printf("-\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_dec_rf_gain() != 0)
				log_error("can't decrease rf gain");
		}
		rfgain_cmd_reset();
		return;
	}

	// All other keys: show help and cancel
	printf("\n");
	log_print("press + or - after G, or ESC to cancel");
	rfgain_cmd_reset();
}

//
// VFO command mode
//
// 'V' enters VFO command mode for VFO/receiver selection and dual RX control.
// Examples:
//   V A       → VFO A (or Main on radios with Main/Sub)
//   V B       → VFO B (or Sub on radios with Main/Sub)
//   V M       → Main receiver (same as VA for now)
//   V S       → Sub receiver (same as VB for now)
//   V D       → Toggle dualwatch (sub receiver on/off)
//   V T       → Toggle tracking (sub follows main)
//   V X       → Exchange main/sub frequencies
//   V =       → Set sub = main (zero offset)
//   V E       → Equalize main/sub (radio copies main to sub)
//   V ESC     → Cancel
//
// Future: Split VA/VB vs VM/VS based on radio model (dual RX vs A/B VFOs)
//

static bool vfo_mode = false; // VFO command mode active?

//
// Reset VFO command mode
//

static void vfo_cmd_reset(void) {
	vfo_mode = false;
}

//
// Handle keypress in VFO command mode
//

static void vfo_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		vfo_cmd_reset();
		return;
	}

	// A or M = VFO A / Main
	if (key == 'A' || key == 'a' || key == 'M' || key == 'm') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			// For now, VA and VM both call set_vfo(0) = VFO A
			// Future: check radio model and use main/sub vs A/B accordingly
			if (civ_control_set_vfo(0) != 0)
				log_error("can't set VFO A");
		}
		vfo_cmd_reset();
		return;
	}

	// B or S = VFO B / Sub
	if (key == 'B' || key == 'b' || key == 'S' || key == 's') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			// For now, VB and VS both call set_vfo(1) = VFO B
			// Future: check radio model and use main/sub vs A/B accordingly
			if (civ_control_set_vfo(1) != 0)
				log_error("can't set VFO B");
		}
		vfo_cmd_reset();
		return;
	}

	// T = Toggle tracking (sub follows main)
	if (key == 'T' || key == 't') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_toggle_tracking() != 0)
				log_error("can't toggle tracking");
		}
		vfo_cmd_reset();
		return;
	}

	// X = Exchange main/sub
	if (key == 'X' || key == 'x') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_exchange_main_sub() != 0)
				log_error("can't exchange main/sub");
		}
		vfo_cmd_reset();
		return;
	}

	// = = Set sub = main (zero offset)
	if (key == '=') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_set_sub_equal_to_main() != 0)
				log_error("can't set sub = main");
		}
		vfo_cmd_reset();
		return;
	}

	// E = Equalize main/sub (radio copies main to sub)
	if (key == 'E' || key == 'e') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_equalize_main_sub() != 0)
				log_error("can't equalize main/sub");
		}
		vfo_cmd_reset();
		return;
	}

	// D = Toggle dualwatch (sub receiver on/off)
	if (key == 'D' || key == 'd') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_toggle_dualwatch() != 0)
				log_error("can't toggle dualwatch");
		}
		vfo_cmd_reset();
		return;
	}

	// P = Toggle split
	if (key == 'P' || key == 'p') {
		printf("%c\n", key);
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (civ_control_toggle_split() != 0)
				log_error("can't toggle split");
		}
		vfo_cmd_reset();
		return;
	}

	// All other keys: show help and cancel
	printf("\n");
	log_print("press A/B/M/S (select), T (tracking), X (exchange), = (equal), E (equalize), D (dualwatch), P (split), or ESC");
	vfo_cmd_reset();
}

//
// Noise command mode
//
// 'N' enters noise command mode for noise reduction/blanker control.
// Examples:
//   N R       → Toggle noise reduction
//   N R +     → Noise reduction ON
//   N R -     → Noise reduction OFF
//   N B       → Toggle noise blanker
//   N B +     → Noise blanker ON
//   N B -     → Noise blanker OFF
//   N ESC     → Cancel
//

static bool noise_mode = false; // Noise command mode active?
static char noise_type = 0;     // 'R' or 'B' after N is pressed

//
// Reset noise command mode
//

static void noise_cmd_reset(void) {
	noise_mode = false;
	noise_type = 0;
}

//
// Handle keypress in noise command mode
//

static void noise_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		noise_cmd_reset();
		return;
	}

	// If we haven't selected R or B yet
	if (noise_type == 0) {
		if (key == 'R' || key == 'r') {
			noise_type = 'R';
			printf("R");
			fflush(stdout);
			return;
		}
		if (key == 'B' || key == 'b') {
			noise_type = 'B';
			printf("B");
			fflush(stdout);
			return;
		}
		// Invalid key
		printf("\n");
		log_print("press R (reduction) or B (blanker) after N, or ESC");
		noise_cmd_reset();
		return;
	}

	// We have R or B, now check for +/- or just toggle
	if (key == '+') {
		printf("+\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (noise_type == 'R') {
				if (civ_control_set_nr(true) != 0)
					log_error("can't enable noise reduction");
			} else {
				if (civ_control_set_nb(true) != 0)
					log_error("can't enable noise blanker");
			}
		}
		noise_cmd_reset();
		return;
	}

	if (key == '-') {
		printf("-\n");
		fflush(stdout);
		if (!g_control_stream.common.connected) {
			// Not ready — discard silently
		} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
			// Waiting for initial state — discard silently
		} else {
			if (noise_type == 'R') {
				if (civ_control_set_nr(false) != 0)
					log_error("can't disable noise reduction");
			} else {
				if (civ_control_set_nb(false) != 0)
					log_error("can't disable noise blanker");
			}
		}
		noise_cmd_reset();
		return;
	}

	// Any other key = just toggle (for backwards compatibility)
	printf("\n");
	if (!g_control_stream.common.connected) {
		// Not ready — discard silently
	} else if (g_civ_control.waiting_freq || g_civ_control.waiting_mode) {
		// Waiting for initial state — discard silently
	} else {
		if (noise_type == 'R') {
			if (civ_control_toggle_nr() != 0)
				log_error("can't toggle noise reduction");
		} else {
			if (civ_control_toggle_nb() != 0)
				log_error("can't toggle noise blanker");
		}
	}
	noise_cmd_reset();
}


//
// CW command mode
//
// Triggered by typing 'c' then 'w' in sequence (not a single keypress).
// Once active, user types the CW message text followed by Enter.
//
// Examples:
//   cw pa3met 5nn n4 Enter   → Send "PA3MET 5NN N4" in CW
//   cw Enter                 → Cancel (empty message)
//   cw ESC                   → Cancel
//
// Valid characters: A-Z, 0-9, space, / ? . - , : ' ( ) = + " @ ^
// Maximum 30 characters per radio buffer; longer messages are chunked.
// Backspace removes last character.
//

static char cw_buf[256] = {0};   // CW message buffer (generous for multi-chunk)
static int  cw_len      = 0;     // Current buffer length
static bool cw_mode     = false; // CW command mode active?
static bool cw_prefix_c = false; // Saw 'c', waiting for 'w'

//
// Reset CW command mode
//

static void cw_cmd_reset(void) {
	cw_len      = 0;
	cw_mode     = false;
	cw_prefix_c = false;
	memset(cw_buf, 0, sizeof(cw_buf));
}

//
// Handle keypress in CW command mode
//

static void cw_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		cw_cmd_reset();
		return;
	}

	// Enter sends the message
	if (key == '\n' || key == '\r') {
		printf("\n");
		if (cw_len == 0) {
			// Empty buffer: cancel
			cw_cmd_reset();
			return;
		}

		if (!g_control_stream.common.connected) {
			log_print("not connected");
			cw_cmd_reset();
			return;
		}

		// Validate message
		if (!cw_validate_message(cw_buf, (size_t)cw_len)) {
			cw_cmd_reset();
			return;
		}

		// Ensure radio is in CW mode
		if (civ_control_ensure_cw_mode() != 0) {
			log_error("cw: failed to switch to CW mode");
			cw_cmd_reset();
			return;
		}
		usleep(200000);  // Let mode switch settle

		// Send in chunks of CW_MAX_MSG_LEN
		int offset = 0;
		while (offset < cw_len) {
			int chunk = cw_len - offset;
			if (chunk > CW_MAX_MSG_LEN) chunk = CW_MAX_MSG_LEN;

			if (cw_send_message(cw_buf + offset, (size_t)chunk) != 0) {
				log_error("cw: send failed");
				break;
			}
			offset += chunk;

			// If more chunks, brief pause to avoid overwhelming the radio
			if (offset < cw_len)
				usleep(100000);  // 100ms between chunks
		}

		cw_cmd_reset();
		return;
	}

	// Backspace removes last character (both DEL and BS)
	if ((key == 0x7F || key == 0x08) && cw_len > 0) {
		cw_len--;
		cw_buf[cw_len] = '\0';
		printf("\b \b");
		fflush(stdout);
		return;
	}

	// Accept valid CW characters
	if (cw_len < (int)sizeof(cw_buf) - 1 && cw_is_valid_char(key)) {
		char upper = (key >= 'a' && key <= 'z') ? key - 32 : key;
		cw_buf[cw_len++] = upper;
		cw_buf[cw_len]   = '\0';
		putchar(upper);
		fflush(stdout);
		return;
	}

	// Silently ignore invalid characters
}


//
// Break-in command mode
//
// Triggered by typing 'b' then 'k' in sequence.
// Once active, user types a break-in setting:
//   bk off        → Break-in off
//   bk semi       → Semi break-in
//   bk full       → Full break-in
//
// Auto-completes after the first unique character:
//   bk o  → auto-fills "ff", executes break-in off
//   bk s  → auto-fills "emi", executes semi break-in
//   bk f  → auto-fills "ull", executes full break-in
//
// Enter confirms, ESC cancels.
//

static bool bk_mode     = false;  // BK command mode active?
static bool bk_prefix_b = false;  // Saw 'b', waiting for 'k'

//
// Break-in option table
//

typedef struct {
	const char *name;       // Display name
	int         value;      // CI-V value (0=off, 1=semi, 2=full)
} bk_option_t;

static const bk_option_t bk_options[] = {
	{"off",  0},
	{"semi", 1},
	{"full", 2},
};
#define BK_OPTIONS_COUNT (sizeof(bk_options)/sizeof(bk_options[0]))

static char bk_buf[8] = {0};    // Input buffer
static int  bk_len    = 0;      // Current buffer length

//
// Reset break-in command mode
//

static void bk_cmd_reset(void) {
	bk_mode     = false;
	bk_prefix_b = false;
	bk_len      = 0;
	memset(bk_buf, 0, sizeof(bk_buf));
}

//
// Count prefix matches in bk_options, return first match
//

static int bk_count_matches(const bk_option_t **match_out) {
	int count = 0;
	if (match_out) *match_out = NULL;
	for (int i = 0; i < (int)BK_OPTIONS_COUNT; i++) {
		if (strncasecmp(bk_options[i].name, bk_buf, (size_t)bk_len) == 0) {
			if (count == 0 && match_out)
				*match_out = &bk_options[i];
			count++;
		}
	}
	return count;
}

//
// Handle keypress in break-in command mode
//

static void bk_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		bk_cmd_reset();
		return;
	}

	// Enter confirms
	if (key == '\n' || key == '\r') {
		printf("\n");
		if (bk_len == 0) {
			bk_cmd_reset();
			return;
		}
		if (!g_control_stream.common.connected) {
			log_print("not connected");
			bk_cmd_reset();
			return;
		}
		const bk_option_t *match;
		int matches = bk_count_matches(&match);
		if (matches == 1 && match) {
			log_print("break-in: %s", match->name);
			if (civ_control_set_breakin(match->value) != 0)
				log_error("can't set break-in");
		} else if (matches == 0) {
			log_print("unknown break-in mode: %s (use off, semi, full)", bk_buf);
		} else {
			log_print("ambiguous: %s (use off, semi, full)", bk_buf);
		}
		bk_cmd_reset();
		return;
	}

	// Backspace
	if ((key == 0x7F || key == 0x08) && bk_len > 0) {
		bk_len--;
		bk_buf[bk_len] = '\0';
		printf("\b \b");
		fflush(stdout);
		return;
	}

	// Accept letters
	if ((key >= 'a' && key <= 'z') || (key >= 'A' && key <= 'Z')) {
		if (bk_len >= (int)sizeof(bk_buf) - 1) return;

		char lower = (key >= 'A' && key <= 'Z') ? key + 32 : key;
		bk_buf[bk_len++] = lower;
		bk_buf[bk_len]   = '\0';
		putchar(lower);
		fflush(stdout);

		// Check for unique match → auto-complete and execute
		const bk_option_t *match;
		int matches = bk_count_matches(&match);
		if (matches == 1 && match) {
			// Print remaining suffix
			size_t name_len = strlen(match->name);
			if ((size_t)bk_len < name_len) {
				printf("%s", match->name + bk_len);
				fflush(stdout);
			}
			printf("\n");

			if (!g_control_stream.common.connected) {
				log_print("not connected");
			} else {
				log_print("break-in: %s", match->name);
				if (civ_control_set_breakin(match->value) != 0)
					log_error("can't set break-in");
			}
			bk_cmd_reset();
			return;
		} else if (matches == 0) {
			// No match — reject character
			bk_len--;
			bk_buf[bk_len] = '\0';
			printf("\b \b");
			fflush(stdout);
		}
		// Multiple matches: keep accumulating
		return;
	}

	// All other keys ignored
}

//
// Notch filter command mode
//
// Triggered by typing 'n' then 'f' in sequence.
// Once active, user types a notch setting:
//   nf auto       → Auto notch
//   nf man        → Manual notch
//   nf off        → Notch off
//
// Auto-completes after the first unique character:
//   nf a  → auto-fills "uto", executes auto notch
//   nf m  → auto-fills "an",  executes manual notch
//   nf o  → auto-fills "ff",  executes notch off
//
// Enter confirms, ESC cancels.
//

static bool nf_mode     = false;  // NF command mode active?
static bool nf_prefix_n = false;  // Saw 'n', waiting for 'f'
static char nf_buf[8]   = {0};    // Input buffer
static int  nf_len      = 0;      // Current buffer length

//
// Reset notch filter command mode
//

static void nf_cmd_reset(void) {
	nf_mode     = false;
	nf_prefix_n = false;
	nf_len      = 0;
	memset(nf_buf, 0, sizeof(nf_buf));
}

//
// Handle keypress in notch filter command mode
//

static void nf_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		nf_cmd_reset();
		return;
	}

	// Enter confirms
	if (key == '\n' || key == '\r') {
		printf("\n");
		if (nf_len == 0) {
			nf_cmd_reset();
			return;
		}
		if (!g_control_stream.common.connected) {
			log_print("not connected");
			nf_cmd_reset();
			return;
		}
		const char *first;
		int matches = civ_control_match_notch_prefix(nf_buf, &first);
		if (matches == 0) {
			log_print("unknown notch setting: %s (use auto, man, off)", nf_buf);
		} else if (matches > 1) {
			log_print("ambiguous: %s (use auto, man, off)", nf_buf);
		} else {
			if (civ_control_set_notch_by_name(nf_buf) != 0)
				log_error("can't set notch filter");
		}
		nf_cmd_reset();
		return;
	}

	// Backspace
	if ((key == 0x7F || key == 0x08) && nf_len > 0) {
		nf_len--;
		nf_buf[nf_len] = '\0';
		printf("\b \b");
		fflush(stdout);
		return;
	}

	// Accept letters
	if ((key >= 'a' && key <= 'z') || (key >= 'A' && key <= 'Z')) {
		if (nf_len >= (int)sizeof(nf_buf) - 1) return;

		char lower = (key >= 'A' && key <= 'Z') ? key + 32 : key;
		nf_buf[nf_len++] = lower;
		nf_buf[nf_len]   = '\0';
		putchar(lower);
		fflush(stdout);

		// Check for unique match → auto-complete and execute
		const char *match_name;
		int matches = civ_control_match_notch_prefix(nf_buf, &match_name);
		if (matches == 1 && match_name) {
			size_t name_len = strlen(match_name);
			if ((size_t)nf_len < name_len) {
				printf("%s", match_name + nf_len);
				fflush(stdout);
			}
			printf("\n");
			if (!g_control_stream.common.connected) {
				log_print("not connected");
			} else {
				if (civ_control_set_notch_by_name(nf_buf) != 0)
					log_error("can't set notch filter");
			}
			nf_cmd_reset();
			return;
		} else if (matches == 0) {
			// No match — reject character
			nf_len--;
			nf_buf[nf_len] = '\0';
			printf("\b \b");
			fflush(stdout);
		}
		// Multiple matches: keep accumulating
		return;
	}

	// All other keys ignored
}

//
// Weather mode — HF propagation display with selectable sections
//
// Triggered by typing 'W'.
// Subsequent keys select sections:
//   W         → Show all (or timeout after initial W)
//   W A       → Show all (explicit)
//   W U       → UTC Time
//   W G       → Geomagnetic Indices
//   W N       → NOAA Space Weather Scales
//   W I       → Solar Indices
//   W W       → Solar Wind
//   W H       → HF Band Conditions
//   W S       → Ionosonde
//   W P       → Propagation Spots (WSPR/PSKReporter/DXWatch)
//   W Q       → Quick HF Assessment
//   W ?       → Help
//
// Flags can be combined:
//   W U H     → UTC time + HF bands
//   W G N I   → Geomag + NOAA + Solar indices
//
// Space or Enter executes with accumulated flags.
// ESC cancels.
//

static bool weather_mode = false;  // Weather command mode active?
static char weather_flags[16] = {0};  // Accumulated flags (-UGHNISWQ)
static int  weather_len = 0;       // Length of accumulated flags

//
// Reset weather command mode
//

static void weather_cmd_reset(void) {
	weather_mode = false;
	weather_len = 0;
	memset(weather_flags, 0, sizeof(weather_flags));
}

//
// Handle keypress in weather command mode
//

static void weather_cmd_handle(char key) {
	// ESC cancels
	if (key == '\x1b') {
		printf("\n");
		weather_cmd_reset();
		return;
	}

	// Space or Enter executes with accumulated flags
	if (key == ' ' || key == '\n' || key == '\r') {
		printf("\n");
		// Build flag string: "-<flags>" or "-A" if none
		char flagstr[18];
		if (weather_len == 0) {
			snprintf(flagstr, sizeof(flagstr), "-A");
		} else {
			flagstr[0] = '-';
			memcpy(flagstr + 1, weather_flags, weather_len);
			flagstr[weather_len + 1] = '\0';
		}
		run_propagation(flagstr);
		weather_cmd_reset();
		return;
	}

	// ? shows help
	if (key == '?') {
		printf("?\n");
		run_propagation("-h");
		weather_cmd_reset();
		return;
	}

	// Valid flag letters: A U G N I W H S P Q
	if (key == 'A' || key == 'a' ||
	    key == 'U' || key == 'u' ||
	    key == 'G' || key == 'g' ||
	    key == 'N' || key == 'n' ||
	    key == 'I' || key == 'i' ||
	    key == 'W' || key == 'w' ||
	    key == 'H' || key == 'h' ||
	    key == 'S' || key == 's' ||
	    key == 'P' || key == 'p' ||
	    key == 'Q' || key == 'q') {
		
		if (weather_len >= (int)sizeof(weather_flags) - 1) {
			// Buffer full — execute with current flags
			printf("\n");
			char flagstr[18];
			flagstr[0] = '-';
			memcpy(flagstr + 1, weather_flags, weather_len);
			flagstr[weather_len + 1] = '\0';
			run_propagation(flagstr);
			weather_cmd_reset();
			return;
		}

		// Uppercase the flag
		char upper = (key >= 'a' && key <= 'z') ? key - 32 : key;
		weather_flags[weather_len++] = upper;
		printf("%c", upper);
		fflush(stdout);
		return;
	}

	// Any other key: show help and cancel
	printf("\n");
	log_print("valid W flags: A (all) U G N I W H S P Q, or ? for help");
	weather_cmd_reset();
}


// Called for each keypress from keyboard input thread.
// Handles three input modes:
// 1. Frequency command mode (F <digits> Enter)
// 2. Escape sequence accumulation (arrow keys)
// 3. Immediate commands (all other keys)
//
// Special handling:
// - Standby mode: Only P (power on), q/Q (quit), ? (help) available
// - Escape sequences: Must accumulate all 3 bytes before processing
// - Frequency mode: Accumulates digits until Enter
//

void handle_hotkey(char key) {
	//
	// Mode 1: Command modes active (mode-select, frequency-entry, squelch, rf-gain, vfo, or noise)
	//

	if (mode_mode) {
		mode_cmd_handle(key);
		return;
	}

	if (modin_mode) {
		modin_cmd_handle(key);
		return;
	}

	if (freq_mode) {
		freq_cmd_handle(key);
		return;
	}

	if (squelch_mode) {
		squelch_cmd_handle(key);
		return;
	}

	if (rfgain_mode) {
		rfgain_cmd_handle(key);
		return;
	}

	if (vfo_mode) {
		vfo_cmd_handle(key);
		return;
	}

	if (noise_mode) {
		noise_cmd_handle(key);
		return;
	}

	if (nf_mode) {
		nf_cmd_handle(key);
		return;
	}

	if (cw_mode) {
		cw_cmd_handle(key);
		return;
	}

	if (bk_mode) {
		bk_cmd_handle(key);
		return;
	}

	if (weather_mode) {
		weather_cmd_handle(key);
		return;
	}

	// 'c' prefix: waiting for 'w' to enter CW command mode
	if (cw_prefix_c) {
		cw_prefix_c = false;
		if (key == 'w' || key == 'W') {
			cw_mode = true;
			printf("w ");
			fflush(stdout);
			return;
		}
		// Not 'w' — cancel silently and re-process the key
		// (fall through to normal handling below)
	}

	// 'b' prefix: waiting for 'k' to enter break-in command mode
	if (bk_prefix_b) {
		bk_prefix_b = false;
		if (key == 'k' || key == 'K') {
			bk_mode = true;
			printf("k ");
			fflush(stdout);
			return;
		}
		// Not 'k' — cancel silently and re-process the key
		// (fall through to normal handling below)
	}

	// 'n' prefix: waiting for 'f' to enter notch filter command mode
	if (nf_prefix_n) {
		nf_prefix_n = false;
		if (key == 'f' || key == 'F') {
			nf_mode = true;
			printf("f ");
			fflush(stdout);
			return;
		}
		// Not 'f' — cancel silently and re-process the key
		// (fall through to normal handling below)
	}

	//
	// Mode 2: Accumulating escape sequence for arrow keys
	//

	if (esc_len > 0) {
		esc_buf[esc_len++] = key;

		// Validate second byte (must be '[' after ESC)
		if (esc_len == 2 && key != '[') {
			// Not a valid arrow sequence (ESC [), reset immediately
			log_debug("hotkey: invalid escape sequence, resetting (ESC + 0x%02x)", (uint8_t)key);
			esc_len = 0;
			memset(esc_buf, 0, sizeof(esc_buf));
			return;
		}

		// Process complete sequence (3 bytes)
		if (esc_len == 3) {
			handle_escape_sequence();
		} else if (esc_len >= (int)sizeof(esc_buf)) {
			// Safety: buffer overflow, reset
			esc_len = 0;
			memset(esc_buf, 0, sizeof(esc_buf));
		}
		return;
	}

	// ESC starts escape sequence
	if (key == '\x1b') {
		esc_buf[0] = key;
		esc_len    = 1;
		return;
	}

	//
	// Not connected yet OR waiting for initial state: Limited commands
	//

	if (!g_control_stream.common.connected) {
		switch (key) {
		case 'P':  HOTKEY_CMD(civ_control_power_on(),  "can't send power-on");  return;
		case 'X':  HOTKEY_CMD(civ_control_power_off(), "can't send power-off"); return;
		case 'q':
		case 'Q':  g_quit_requested = 1;                                        return;
		case '?':  print_hotkey_help();                                         return;
		case 'F':  freq_mode = true; printf("F "); fflush(stdout);              return;
		case 'M':  mode_mode = true; printf("M "); fflush(stdout);              return;
		default:
			log_print("press P to power on, X to power off, q to quit, ? for help");
			return;
		}
	}

	//
	// Standby mode: Limited commands when radio is powered off
	//

	if (g_civ_control.standby_wait) {
		switch (key) {
		case 'R':  HOTKEY_CMD(civ_control_try_recovery(), "can't start recovery"); return;
		case 'P':  HOTKEY_CMD(civ_control_power_on(), "can't send power-on"); return;
		case 'q':
		case 'Q':  g_quit_requested = 1; return;
		case '?':  print_hotkey_help(); return;
		default:
			log_print("radio not responding — R (reconnect), P (power on), q (quit)");
			return;
		}
	}

	//
	// Not settled yet: initial state not received from radio
	// Pass through only quit, help, and status — drop everything else
	//

	if (!civ_control_is_settled()) {
		switch (key) {
		case 'q':
		case 'Q':  g_quit_requested = 1;  return;
		case '?':  print_hotkey_help();   return;
		case 'i':  status_log_print();    return;
		default:
			log_print("not ready yet — waiting for radio state");
			return;
		}
	}

	//
	// Mode 3: Immediate commands
	//

	switch (key) {
	// Help and quit
	case '?':  print_hotkey_help();                                                         break;
	case 'q':
	case 'Q':  g_quit_requested = 1;                                                        break;

	// Status info
	case 'i':  status_log_print();                                                          break;

	// Audio control
	case 'l':  audio_stream_toggle_playback();                                              break;
	case 'k':  audio_stream_toggle_source();                                                break;
	case ' ':  audio_stream_toggle_recording();                                              break;

	// Power control
	case 'P':  HOTKEY_CMD(civ_control_power_on(),              "can't send power-on");      break;
	case 'X':  HOTKEY_CMD(civ_control_power_off(),             "can't send power-off");     break;

	// Antenna tuner
	case 't':  HOTKEY_CMD(civ_control_toggle_tune(),           "can't toggle tune");        break;
	case 'T':  HOTKEY_CMD(civ_control_start_tune_cycle(),      "can't start tune cycle");   break;

	// TX power (0-100% in 10% steps, + / - for fine adjust)
	case '+':  HOTKEY_CMD(civ_control_inc_pwr(),               "can't increase power");     break;
	case '-':  HOTKEY_CMD(civ_control_dec_pwr(),               "can't decrease power");     break;
	case '0':  HOTKEY_CMD(civ_control_set_pwr(0),              "can't set power");          break;
	case '1':  HOTKEY_CMD(civ_control_set_pwr(10),             "can't set power");          break;
	case '2':  HOTKEY_CMD(civ_control_set_pwr(20),             "can't set power");          break;
	case '3':  HOTKEY_CMD(civ_control_set_pwr(30),             "can't set power");          break;
	case '4':  HOTKEY_CMD(civ_control_set_pwr(40),             "can't set power");          break;
	case '5':  HOTKEY_CMD(civ_control_set_pwr(50),             "can't set power");          break;
	case '6':  HOTKEY_CMD(civ_control_set_pwr(60),             "can't set power");          break;
	case '7':  HOTKEY_CMD(civ_control_set_pwr(70),             "can't set power");          break;
	case '8':  HOTKEY_CMD(civ_control_set_pwr(80),             "can't set power");          break;
	case '9':  HOTKEY_CMD(civ_control_set_pwr(90),             "can't set power");          break;
	case ')':  HOTKEY_CMD(civ_control_set_pwr(100),            "can't set power");          break;

	// RF gain (G + / G -)
	case 'G':  rfgain_mode = true; printf("G"); fflush(stdout);                             break;

	// Squelch (S + / S -)
	case 'S':  squelch_mode = true; printf("S"); fflush(stdout);                            break;

	// Noise reduction / blanker command mode
	case 'N':  noise_mode = true; printf("N"); fflush(stdout);                              break;

	// Frequency control (arrow keys, > / <)
	case '>':  HOTKEY_CMD(civ_control_inc_freq_mhz(),          "can't increase freq");      break;
	case '<':  HOTKEY_CMD(civ_control_dec_freq_mhz(),          "can't decrease freq");      break;

	// Tuning step ({ / })
	case '}':  HOTKEY_CMD(civ_control_inc_ts(),                "can't increase ts");        break;
	case '{':  HOTKEY_CMD(civ_control_dec_ts(),                "can't decrease ts");        break;

	// Dual receiver control - all moved to V command mode (V D/T/X/=/E)

	// Mode / filter / data mode
	case 'M':
		mode_mode = true;
		printf("M ");
		fflush(stdout);
		break;
	case 'f':  HOTKEY_CMD(civ_control_inc_filter(),            "can't change filter");      break;
	case 'd':  HOTKEY_CMD(civ_control_toggle_data_mode(),      "can't change datamode");    break;
	case 'I':
		modin_mode = true;
		printf("I ");
		fflush(stdout);
		break;

	// Band control (arrow keys only - see escape sequence handler)

	// RX controls
	case 'p':  HOTKEY_CMD(civ_control_toggle_preamp(),         "can't change preamp");      break;
	case 'a':  HOTKEY_CMD(civ_control_toggle_agc(),            "can't change agc");         break;

	// VFO / split
	case 'V':  vfo_mode = true; printf("V "); fflush(stdout); break;

	// Frequency command mode
	case 'F':
		freq_mode = true;
		printf("F ");
		fflush(stdout);
		break;

	// CW command mode (two-key: c then w)
	case 'c':
		cw_prefix_c = true;
		printf("c");
		fflush(stdout);
		break;

	// Notch filter command mode (two-key: n then f)
	case 'n':
		nf_prefix_n = true;
		printf("n");
		fflush(stdout);
		break;

	// Break-in command mode (two-key: b then k)
	case 'b':
		bk_prefix_b = true;
		printf("b");
		fflush(stdout);
		break;

	// HF propagation & solar weather report (command mode)
	case 'W':
		weather_mode = true;
		printf("W ");
		fflush(stdout);
		break;

	default:
		break;
	}
}
