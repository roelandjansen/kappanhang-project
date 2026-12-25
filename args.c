#include "args.h"
#include "log.h"
#include "utils.h"
#include "freq_validation.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <getopt.h>
#include <errno.h>
#include <arpa/inet.h>

//
// Command-line argument parser
//
// Parses all command-line options and stores them in global variables.
// Uses getopt_long for both short (-a) and long (--address) option forms.
//
// Key features:
// - Required: --address (radio hostname/IP)
// - Defaults: beer/beerbeer credentials, port 50001, auto-detect CI-V address
// - Power management: --power-on / --power-off for remote power control
// - Audio backends: --rtaudio for low-latency RtAudio, --stereo for dual receiver
// - Serial port: --enable-serial-device, --serial-tcp-port
// - Radio model override: --model (for radios without model in device name)
// - Command execution hooks: --exec, --exec-serial
//
// Memory safety:
// - All dynamically allocated strings freed in args_cleanup()
// - Password strings zeroized before freeing (security)
//

//
// Global argument variables
//

bool     args_verbose_log = false;              // Enable debug logging (-v)
bool     args_quiet_log = false;                // Disable all logging (-q)
bool     args_feedback = false;                 // Show operational feedback with --quiet (-f)
char*    args_connect_address = NULL;           // Radio hostname/IP (-a, required)
char*    args_username = NULL;                  // RS-BA1 username (-u, default: "beer")
char*    args_password = NULL;                  // RS-BA1 password (-p, default: "beerbeer")
uint8_t  args_civ_address = 0x00;               // CI-V address (-c, 0x00 = auto-detect)
uint16_t args_base_port = 50001;                // UDP base port (-P, control/serial/audio use base+0/1/2)
uint16_t args_serial_tcp_port = 4533;           // Serial TCP server port (-t)
bool     args_enable_serial_device = false;     // Expose virtual serial device (-s)
uint16_t args_rigctld_port = 4532;              // Rigctld TCP port (-r)
char*    args_bind_address = NULL;              // Listen address for rigctld / serial TCP (--bind)
char*    args_run_cmd = NULL;                   // Command to run on connect (-e)
char*    args_run_cmd_on_serial_port_created = NULL; // Command to run on serial port ready (-o)
uint32_t args_status_log_interval_ms = 5000;    // Status bar update interval (-i)
bool     args_set_data_mode_on_tx = false;      // Auto-enable data mode on TX (-d)
int      args_radio_model = 0;                  // Radio model override (-m, 0 = auto-detect)
bool     args_power_on = false;                 // Connect, power on, exit (--power-on)
bool     args_power_off = false;                // Connect, power off, exit (--power-off)
bool     args_exit = false;                     // Exit after power command (--exit)
uint32_t args_freq = 0;                        // Target frequency in Hz (--freq, 0=none)
bool     args_tune = false;                    // Run antenna tuner (--tune)
bool     args_stereo = false;                   // Request stereo audio (--stereo, L=Main R=Sub)
bool     args_rtaudio = false;                  // Use RtAudio backend (--rtaudio)
uint32_t args_rtaudio_buffer = 2048;            // RtAudio playback buffer frames (--buffer)
bool     args_silent = false;                   // Start with audio monitor off (--silent)
bool     args_moni = false;                     // Keep local speaker active during TX (--moni)
char*    args_kiwi_host = NULL;                 // Kiwi hostname (--kiwi-host, default set below)
uint16_t args_kiwi_port = 443;                  // Kiwi TLS port (--kiwi-port)
char*    args_kiwi_password = NULL;             // Kiwi auth password (--kiwi-password)
char*    args_kiwi_user = NULL;                 // Kiwi ident_user (--kiwi-user, default: roeland-k)
bool     args_kiwi_notls = false;               // Disable TLS, plain ws:// (--kiwi-notls)
char*    args_cw_message = NULL;               // CW message text (--cw "text")
int      args_cw_speed = 30;                   // CW speed in WPM (--speed, default: 30)
uint32_t args_cw_beacon_interval = 0;          // Beacon interval in sec (--beacon, 0=off)

extern const char* get_about_str(void);

//
// Print usage help
//

void print_usage(const char* program_name) {
	printf("%s\n\n", get_about_str());
	printf("Usage: %s [OPTIONS]\n\n", program_name);
	printf("Options:\n");
	printf("  -h, --help                  Display this help message\n");
	printf("  -v, --verbose               Enable verbose (debug) logging\n");
	printf("  -q, --quiet                 Disable logging\n");
	printf("  -f, --feedback              Show operational feedback even with --quiet\n");
	printf("                              Prints freq/mode changes, connect, and PTT events\n");
	printf("  -a, --address ADDR          Connect to address (ip/hostname)\n");
	printf("  -u, --username USER         Username (default: beer)\n");
	printf("  -p, --password PASS         Password (default: beerbeer)\n");
	printf("  -c, --civ-address ADDR      CI-V address in hex (default: auto-detect)\n");
	printf("  -P, --port PORT             Base UDP port (default: 50001)\n");
	printf("                              Control=PORT, Serial=PORT+1, Audio=PORT+2\n");
	printf("  -t, --serial-tcp-port PORT  Expose serial port on TCP (default: 4533)\n");
	printf("  -s, --enable-serial-device  Expose serial port as virtual serial device\n");
	printf("  -r, --rigctld-port PORT     TCP port for rigctld (default: 4532)\n");
	printf("      --bind ADDR             IPv4 listen address for rigctld and serial TCP\n");
	printf("                              (default: 127.0.0.1; 0.0.0.0 = all interfaces)\n");
	printf("                              These ports have no authentication\n");
	printf("  -e, --exec CMD              Execute command when connected\n");
	printf("  -o, --exec-serial CMD       Execute command when virtual serial port created\n");
	printf("                              Set to '-' to disable\n");
	printf("  -i, --log-interval MS       Status bar interval in ms (default: 100)\n");
	printf("  -d, --set-data-tx           Automatically enable data mode on TX\n");
	printf("  -m, --model MODEL           Radio model override (705, 7300, 7610, 7760, 7851, 9700, 905)\n");
	printf("                              Used if device name doesn't contain model number\n");
	printf("                              Use 73002 for IC-7300 Mark II (extended to 74.8 MHz)\n");
	printf("      --power-on              Connect, send power-on command, then exit\n");
	printf("      --power-off             Connect, send power-off/standby command\n");
	printf("                              Without --exit: stays connected (press P to wake, q to quit)\n");
	printf("                              With --exit: disconnects and exits after sending command\n");
	printf("      --exit                  Exit after --power-on / --power-off command\n");
	printf("      --freq FREQ             Set frequency before other actions\n");
	printf("                              Same notation as F command: 14.007.003, 14.007, 14007003\n");
	printf("      --tune                  Run antenna tuner cycle after setting frequency\n");
	printf("      --stereo                Request stereo audio (L=Main, R=Sub; requires Dual Watch)\n");
	printf("      --rtaudio               Use RtAudio backend (lower latency, fixes jitter)\n");
	printf("      --buffer FRAMES         RtAudio playback buffer size (default: 2048)\n");
	printf("                              Range: 256-8192.  Lower=less latency, higher=more\n");
	printf("                              jitter tolerance.  See AUDIO_BACKENDS.md for tuning.\n");
	printf("      --silent                Start with audio monitor off (toggle with 'l')\n");
	printf("      --moni                  Keep local speaker active during TX (monitor)\n");
	printf("                              Default: speaker is silenced during transmit\n");
	printf("      --kiwi-host HOST        KiwiSDR hostname for RX audio source (toggle with 'k')\n");
	printf("                              Accepts a bare hostname or a pasted http(s):// URL\n");
	printf("                              (scheme, path, and any embedded :port are stripped)\n");
	printf("                              Default: kiwisdr.kixs.org\n");
	printf("      --kiwi-port PORT        KiwiSDR TLS port (default: 443)\n");
	printf("      --kiwi-password PASS    KiwiSDR auth password (default: none)\n");
	printf("      --kiwi-user NAME        KiwiSDR ident_user shown in the user list (default: roeland-k)\n");
	printf("      --kiwi-notls            Connect plain ws:// instead of wss:// (TLS)\n");
	printf("                              Use for Kiwis exposed directly on a custom port\n");
	printf("                              without a TLS front-end (e.g. plain :8073/:8077)\n");
	printf("      --cw TEXT               Send CW message, then exit\n");
	printf("                              Use with --power-on to wake radio first\n");
	printf("                              Quoting optional: --cw \"cq de pa3met\" or --cw cq de pa3met\n");
	printf("                              Unquoted form: --cw must be last option on the command line\n");
	printf("                              Max 30 chars per buffer; longer messages are chunked\n");
	printf("                              Valid: A-Z 0-9 space / ? . - , : ' ( ) = + @ ^\n");
	printf("      --speed WPM             CW keying speed in WPM (default: 30, range: 6-48)\n");
	printf("      --beacon INTERVAL       Repeat CW message at interval (requires --cw)\n");
	printf("                              Plain number=seconds, suffix m=minutes, h=hours\n");
	printf("                              Examples: 120, 2m, 1h (range: 5s-86400s)\n");
	printf("\n");
}

//
// sanitize_kiwi_host
//
// Users naturally paste a Kiwi's URL straight from a browser address
// bar (e.g. "http://sdr.example.com:8073/"), but tcp_connect() needs a
// bare hostname -- an "http://" prefix left in place fails DNS
// resolution outright. Strips a leading http:// or https:// scheme,
// any trailing path, and any embedded ":port" (--kiwi-port is the
// single source of truth for the port, so an embedded one is dropped
// rather than silently overriding it). Returns a newly strdup'd
// sanitized copy; caller owns it.
//

static char* sanitize_kiwi_host(const char* raw) {

	const char* host_start = raw;

	if (strncmp(host_start, "http://", 7) == 0) {
		host_start += 7;
	} else if (strncmp(host_start, "https://", 8) == 0) {
		host_start += 8;
	}

	char* sanitized = strdup(host_start);
	if (sanitized == NULL) return NULL;

	char* slash = strchr(sanitized, '/');
	if (slash != NULL) *slash = '\0';

	char* colon = strchr(sanitized, ':');
	if (colon != NULL) *colon = '\0';

	return sanitized;
}

//
// Parse command-line arguments
//
// Returns:
//   0 on success
//   1 on error (invalid arguments, missing required options, help displayed)
//

int parse_args(int argc, char** argv) {
	//
	// Long option definitions
	//

	static struct option long_options[] = {
		{"help",                 no_argument,       0, 'h'},
		{"verbose",              no_argument,       0, 'v'},
		{"quiet",                no_argument,       0, 'q'},
		{"feedback",             no_argument,       0, 'f'},
		{"address",              required_argument, 0, 'a'},
		{"username",             required_argument, 0, 'u'},
		{"password",             required_argument, 0, 'p'},
		{"civ-address",          required_argument, 0, 'c'},
		{"port",                 required_argument, 0, 'P'},
		{"serial-tcp-port",      required_argument, 0, 't'},
		{"enable-serial-device", no_argument,       0, 's'},
		{"rigctld-port",         required_argument, 0, 'r'},
		{"exec",                 required_argument, 0, 'e'},
		{"exec-serial",          required_argument, 0, 'o'},
		{"log-interval",         required_argument, 0, 'i'},
		{"set-data-tx",          no_argument,       0, 'd'},
		{"model",                required_argument, 0, 'm'},
		{"power-on",             no_argument,       0,  1 },  // Long-only options use numeric IDs
		{"power-off",            no_argument,       0,  2 },
		{"stereo",               no_argument,       0,  3 },
		{"rtaudio",              no_argument,       0,  4 },
		{"buffer",               required_argument, 0, 13 },
		{"silent",               no_argument,       0,  5 },
		{"moni",                 no_argument,       0, 12 },
		{"exit",                 no_argument,       0,  6 },
		{"cw",                   required_argument, 0,  7 },
		{"speed",                required_argument, 0,  8 },
		{"beacon",               required_argument, 0,  9 },
		{"freq",                 required_argument, 0, 10 },
		{"tune",                 no_argument,       0, 11 },
		{"kiwi-host",            required_argument, 0, 14 },
		{"kiwi-port",            required_argument, 0, 15 },
		{"kiwi-password",        required_argument, 0, 16 },
		{"kiwi-user",            required_argument, 0, 17 },
		{"kiwi-notls",           no_argument,       0, 18 },
		{"bind",                 required_argument, 0, 19 },
		{0, 0, 0, 0}
	};

	//
	// Set default values
	//

	args_username = strdup("beer");
	args_password = strdup("beerbeer");
	// args_run_cmd_on_serial_port_created: no default, built dynamically from device name
	args_kiwi_host = strdup("kiwisdr.kixs.org");  // Overridable via --kiwi-host
	args_kiwi_user = strdup("roeland-k");          // Overridable via --kiwi-user
	args_bind_address = strdup("127.0.0.1");       // Overridable via --bind

	//
	// Parse options
	//

	int option_index = 0;
	int c;

	while ((c = getopt_long(argc, argv, "hvqfa:u:p:c:P:t:sr:e:o:i:dm:",
	                        long_options, &option_index)) != -1) {
		switch (c) {
		case 'h':  // Help
			print_usage(argv[0]);
			exit(0);

		case 'v': args_verbose_log = true; break;  // Verbose logging
		case 'q': args_quiet_log = true;   break;  // Quiet mode
		case 'f': args_feedback = true;    break;  // Feedback mode

		case 'a':  // Address (hostname/IP)
			free(args_connect_address);
			args_connect_address = strdup(optarg);
			break;

		case 'u':  // Username
			free(args_username);
			args_username = strdup(optarg);
			break;

		case 'p':  // Password
			free(args_password);
			args_password = strdup(optarg);
			break;

		case 'c': {  // CI-V address (hex)
			char* s = optarg;
			// Strip optional "0x" prefix
			if (strncmp(s, "0x", 2) == 0 || strncmp(s, "0X", 2) == 0) s += 2;

			char* endptr;
			long val = strtol(s, &endptr, 16);
			if (*endptr != '\0' || val < 0 || val > 0xFF) {
				fprintf(stderr, "Error: invalid CI-V address: %s\n", optarg);
				return 1;
			}
			args_civ_address = (uint8_t)val;
			break;
		}

		case 'P': {  // Base port (UDP)
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 1 || val > 65533) {  // Need room for +2
				fprintf(stderr, "Error: invalid base port: %s\n", optarg);
				return 1;
			}
			args_base_port = (uint16_t)val;
			break;
		}

		case 't': {  // Serial TCP port
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 1 || val > 65535) {
				fprintf(stderr, "Error: invalid serial TCP port: %s\n", optarg);
				return 1;
			}
			args_serial_tcp_port = (uint16_t)val;
			break;
		}

		case 's': args_enable_serial_device = true; break;  // Serial device

		case 'r': {  // Rigctld port
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 1 || val > 65535) {
				fprintf(stderr, "Error: invalid rigctld port: %s\n", optarg);
				return 1;
			}
			args_rigctld_port = (uint16_t)val;
			break;
		}

		case 'e':  // Execute command on connect
			free(args_run_cmd);
			args_run_cmd = strdup(optarg);
			break;

		case 'o':  // Execute command on serial port created
			free(args_run_cmd_on_serial_port_created);
			if (strcmp(optarg, "-") == 0)
				args_run_cmd_on_serial_port_created = NULL;  // "-" disables
			else
				args_run_cmd_on_serial_port_created = strdup(optarg);
			break;

		case 'i': {  // Status log interval
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 1 || val > 3600000) {  // at most an hour
				fprintf(stderr, "Error: invalid log interval: %s\n", optarg);
				return 1;
			}
			args_status_log_interval_ms = (uint32_t)val;
			break;
		}

		case 'd': args_set_data_mode_on_tx = true; break;  // Auto data mode on TX

		case 'm': {  // Radio model override
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 1 || val > 99999) {
				fprintf(stderr, "Error: invalid radio model: %s (use 705, 7300, 73002, 7610, 7760, 7851, 9700, 905)\n", optarg);
				return 1;
			}
			args_radio_model = (int)val;
			break;
		}

		// Long-only options (no short form)
		case  1 : args_power_on  = true; break;  // --power-on
		case  2 : args_power_off = true; break;  // --power-off
		case  3 : args_stereo    = true; break;  // --stereo
		case  4 : args_rtaudio   = true; break;  // --rtaudio

		case 13 : {  // --buffer FRAMES
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 256 || val > 8192) {
				fprintf(stderr, "Error: invalid buffer size: %s (range: 256-8192 frames)\n", optarg);
				return 1;
			}
			args_rtaudio_buffer = (uint32_t)val;
			break;
		}

		case  5 : args_silent    = true; break;  // --silent
		case 12 : args_moni      = true; break;  // --moni
		case  6 : args_exit      = true; break;  // --exit

		case  7 :  // --cw TEXT
			free(args_cw_message);
			args_cw_message = strdup(optarg);
			break;

		case  8 : {  // --speed WPM
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 6 || val > 48) {
				fprintf(stderr, "Error: invalid CW speed: %s (range: 6-48 WPM)\n", optarg);
				return 1;
			}
			args_cw_speed = (int)val;
			break;
		}

		case  9 : {  // --beacon INTERVAL
			// Parsing is deferred to cw_parse_interval() for suffix support.
			// Store raw string temporarily, parse after all args are processed.
			// For now, do inline parsing here.
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (val < 1) {
				fprintf(stderr, "Error: invalid beacon interval: %s\n", optarg);
				return 1;
			}
			uint32_t multiplier = 1;
			if (*endptr == 'm' || *endptr == 'M') { multiplier = 60; endptr++; }
			else if (*endptr == 'h' || *endptr == 'H') { multiplier = 3600; endptr++; }
			else if (*endptr == 's' || *endptr == 'S') { multiplier = 1; endptr++; }
			if (*endptr != '\0') {
				fprintf(stderr, "Error: invalid beacon interval suffix: %s\n", optarg);
				return 1;
			}
			uint32_t seconds = (uint32_t)val * multiplier;
			if (seconds < 5 || seconds > 86400) {
				fprintf(stderr, "Error: beacon interval %u seconds out of range (5-86400)\n", seconds);
				return 1;
			}
			args_cw_beacon_interval = seconds;
			break;
		}

		case 10: {  // --freq FREQ
			uint32_t freq = freq_parse(optarg);
			if (freq == 0) {
				fprintf(stderr, "Error: invalid frequency: %s\n", optarg);
				fprintf(stderr, "Examples: 14.007.003, 14.007, 14., 14007003\n");
				return 1;
			}
			args_freq = freq;
			break;
		}

		case 11:  // --tune
			args_tune = true;
			break;

		case 14:  // --kiwi-host HOST
			free(args_kiwi_host);
			args_kiwi_host = sanitize_kiwi_host(optarg);
			break;

		case 15: {  // --kiwi-port PORT
			char* endptr;
			long val = strtol(optarg, &endptr, 10);
			if (*endptr != '\0' || val < 1 || val > 65535) {
				fprintf(stderr, "Error: invalid kiwi port: %s\n", optarg);
				return 1;
			}
			args_kiwi_port = (uint16_t)val;
			break;
		}

		case 16:  // --kiwi-password PASSWORD
			free(args_kiwi_password);
			args_kiwi_password = strdup(optarg);
			break;

		case 17:  // --kiwi-user NAME
			free(args_kiwi_user);
			args_kiwi_user = strdup(optarg);
			break;

		case 18:  // --kiwi-notls
			args_kiwi_notls = true;
			break;

		case 19: {  // --bind ADDR
			struct in_addr tmp;
			if (inet_pton(AF_INET, optarg, &tmp) != 1) {
				fprintf(stderr, "Error: invalid bind address (IPv4 expected): %s\n", optarg);
				return 1;
			}
			free(args_bind_address);
			args_bind_address = strdup(optarg);
			break;
		}

		case '?': return 1;  // getopt_long already printed error
		default:
			print_usage(argv[0]);
			return 1;
		}
	}

	//
	// Append remaining arguments to --cw message
	//
	// Allows unquoted usage:  --cw cq test pa3met
	// Same result as:         --cw "cq test pa3met"
	//
	// When using the unquoted form, --cw must be the last option
	// on the command line. Place --speed, --beacon etc. before --cw.
	//

	if (args_cw_message && optind < argc) {
		// Check for misplaced options mixed into CW text
		for (int i = optind; i < argc; i++) {
			if (argv[i][0] == '-' && argv[i][1] == '-') {
				fprintf(stderr, "Error: option '%s' found after --cw message text\n", argv[i]);
				fprintf(stderr, "Place options before --cw, or quote the message: --cw \"...\"\n");
				return 1;
			}
		}

		// Calculate total length: existing + space + each trailing arg
		size_t total = strlen(args_cw_message);
		for (int i = optind; i < argc; i++)
			total += 1 + strlen(argv[i]);

		char *joined = malloc(total + 1);
		if (!joined) {
			fprintf(stderr, "Error: out of memory\n");
			return 1;
		}

		size_t pos = 0;
		size_t existing = strlen(args_cw_message);
		memcpy(joined, args_cw_message, existing);
		pos = existing;

		for (int i = optind; i < argc; i++) {
			joined[pos++] = ' ';
			size_t arglen = strlen(argv[i]);
			memcpy(joined + pos, argv[i], arglen);
			pos += arglen;
		}
		joined[pos] = '\0';

		free(args_cw_message);
		args_cw_message = joined;
	} else if (optind < argc) {
		fprintf(stderr, "Error: unexpected arguments:");
		for (int i = optind; i < argc; i++)
			fprintf(stderr, " %s", argv[i]);
		fprintf(stderr, "\n");
		return 1;
	}

	//
	// Strip trailing whitespace and newlines from CW message
	//

	if (args_cw_message) {
		size_t len = strlen(args_cw_message);
		while (len > 0 && (args_cw_message[len - 1] == '\n' ||
		                    args_cw_message[len - 1] == '\r' ||
		                    args_cw_message[len - 1] == ' '  ||
		                    args_cw_message[len - 1] == '\t')) {
			args_cw_message[--len] = '\0';
		}
		if (len == 0) {
			fprintf(stderr, "Error: --cw message is empty\n");
			return 1;
		}
	}

	//
	// Validate required arguments and conflicting options
	//

	if (!args_connect_address) {
		fprintf(stderr, "Error: --address is required\n\n");
		return 1;
	}

	if (args_quiet_log && args_verbose_log) {
		fprintf(stderr, "Error: cannot use both --quiet and --verbose\n");
		return 1;
	}

	if (args_verbose_log && args_feedback) {
		fprintf(stderr, "Error: cannot use both --verbose and --feedback\n");
		return 1;
	}

	if (args_power_on && args_power_off) {
		fprintf(stderr, "Error: cannot use both --power-on and --power-off\n");
		return 1;
	}

	if (args_exit && !args_power_on && !args_power_off && !args_cw_message) {
		fprintf(stderr, "Error: --exit requires --power-on, --power-off, or --cw\n");
		return 1;
	}

	if (args_cw_beacon_interval > 0 && !args_cw_message) {
		fprintf(stderr, "Error: --beacon requires --cw\n");
		return 1;
	}

	if (args_tune && args_freq == 0) {
		fprintf(stderr, "Error: --tune requires --freq\n");
		return 1;
	}

	if (args_rtaudio_buffer != 2048 && !args_rtaudio) {
		fprintf(stderr, "Warning: --buffer has no effect without --rtaudio\n");
	}

	//
	// Set log level based on verbosity flags
	//

	if (args_verbose_log)
		log_set_level(LOG_LEVEL_DEBUG);
	else if (args_quiet_log && args_feedback)
		log_set_level(LOG_LEVEL_FEEDBACK);  // -q -f: only feedback events get through
	else if (args_quiet_log)
		log_set_level(LOG_LEVEL_FATAL);     // -q alone: truly silent
	else
		log_set_level(LOG_LEVEL_INFO);

	return 0;
}

//
// Cleanup dynamically allocated argument strings
//
// Zeroizes password before freeing (security best practice).
//

void args_cleanup(void) {
	free(args_connect_address); args_connect_address = NULL;
	zeroize_string(args_username); free(args_username); args_username = NULL;
	zeroize_string(args_password); free(args_password); args_password = NULL;
	free(args_run_cmd);         args_run_cmd = NULL;
	free(args_run_cmd_on_serial_port_created);
	args_run_cmd_on_serial_port_created = NULL;
	free(args_cw_message); args_cw_message = NULL;
	free(args_kiwi_user); args_kiwi_user = NULL;
	free(args_bind_address); args_bind_address = NULL;
}
