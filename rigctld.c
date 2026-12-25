#include "rigctld.h"
#include <stdio.h>
#include "args.h"
#include "civ_control.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ctype.h>

//
// Rigctld compatibility server - Hamlib protocol implementation
//
// Provides Hamlib rigctld-compatible TCP interface for remote control apps.
// Implements a subset of the Hamlib rig control protocol on port 4532 (default).
//
// Supported clients:
// - grig (GUI for Hamlib)
// - flrig (amateur radio control)
// - WSJT-X / JS8Call (digital modes)
// - Other Hamlib-compatible applications
//
// Protocol:
// - Text-based command/response over TCP
// - Single client at a time (subsequent connections replace current)
// - Listens on 127.0.0.1 unless --bind gives another address (no authentication)
// - Commands can be short form (f, F, m, M) or long form (\get_freq, \set_freq)
// - Responses: data on success, "RPRT <code>" for status
//
// Implemented commands:
// - Frequency: f/F (\get_freq, \set_freq)
// - Mode: m/M (\get_mode, \set_mode) - always returns USB/3000
// - PTT: t/T (\get_ptt, \set_ptt)
// - VFO: V (\set_vfo) - VFOA/VFOB
// - Split: s/S (\get_split_vfo, \set_split_vfo)
// - Info: \chk_vfo, \dump_state, \get_info
// - Control: q (quit connection)
//
// Architecture:
// - Listen thread: accepts connections (port 4532)
// - Client thread: handles commands from connected client
// - Single global server instance (g_rigctld_server)
// - Thread-safe with mutex protection
//
// Error codes:
// - RIGCTLD_NO_ERROR (0): Success
// - RIGCTLD_INVALID_PARAM (-1): Invalid parameter
// - RIGCTLD_UNSUPPORTED_CMD (-11): Unsupported command
//
// Limitations:
// - No multi-client support (design choice for simplicity)
// - Mode always returns USB/3000 (not integrated with CI-V mode)
// - Some Hamlib commands not implemented (returns UNSUPPORTED)
//

//
// Global rigctld server
//

rigctld_server_t g_rigctld_server = {0};

//
// Send string to client
//

static int rigctld_send(rigctld_server_t* server, const char* str) {
	size_t len = strlen(str);
	ssize_t sent = write(server->client_fd, str, len);
	return (sent == (ssize_t)len) ? 0 : -1;
}

//
// Send RPRT (report) code to client
//
// Format: "RPRT <code>\n"
// Example: "RPRT 0\n" (success)
//

static int rigctld_send_reply_code(rigctld_server_t* server, int code) {
	char buf[32];
	snprintf(buf, sizeof(buf), "RPRT %d\n", code);
	return rigctld_send(server, buf);
}

//
// Parse a frequency in Hz, as Hamlib sends it ("14250000.000000")
//
// Returns false for anything that is not a number a uint32_t can hold.
//

static bool rigctld_parse_freq(const char* text, uint32_t* freq) {
	char* end;
	double value = strtod(text, &end);

	// Written so that NaN fails too
	if (end == text || !(value >= 0.0 && value <= (double)UINT32_MAX))
		return false;

	*freq = (uint32_t)value;
	return true;
}

//
// Process rigctld command
//
// Returns true if connection should close, false to continue.
//

static bool rigctld_process_cmd(rigctld_server_t* server, const char* cmd) {
	char response[4096];
	char* tokens[10];
	int token_count = 0;

	// Tokenize command (space/tab separated)
	char* cmd_copy = strdup(cmd);
	if (!cmd_copy) return true;
	char* token = strtok(cmd_copy, " \t");
	while (token && token_count < 10) {
		tokens[token_count++] = token;
		token = strtok(NULL, " \t");
	}

	if (token_count == 0) {
		free(cmd_copy);
		return false;
	}

	bool close_connection = false;

	//
	// VFO check
	//

	if (strcmp(cmd, "\\chk_vfo") == 0) {
		rigctld_send(server, "0\n");  // VFO OK

	//
	// Dump state (Hamlib initialization query)
	//

	} else if (strcmp(cmd, "\\dump_state") == 0) {
		// Return fake radio capabilities (model 3085 = Icom IC-7300)
		rigctld_send(server,
			"1\n3085\n0\n"  // Protocol version, model, ITU region
			"30000.000000 199999999.000000 0x1401dbf -1 -1 0x10000003 0x1\n"  // Freq range
			"0 0 0 0 0 0 0\n"  // RX/TX ranges
			"0x401dbf 100\n0x401dbf 500\n0x401dbf 1000\n"  // Tuning steps
			"0 0\n9999\n9999\n0\n0\n1 2\n20\n"  // Filters, etc.
			"vfo_ops=0x81f\nptt_type=0x1\ntargetable_vfo=0x0\ndone\n");

	//
	// Quit
	//

	} else if (strcmp(cmd, "q") == 0) {
		rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
		close_connection = true;

	//
	// Get frequency
	//

	} else if (strcmp(cmd, "f") == 0 || strcmp(cmd, "\\get_freq") == 0) {
		snprintf(response, sizeof(response), "%u\n", g_civ_control.freq);
		rigctld_send(server, response);

	//
	// Set frequency
	//

	} else if ((strcmp(tokens[0], "F") == 0 || strcmp(tokens[0], "\\set_freq") == 0) && token_count >= 2) {
		uint32_t freq;
		if (rigctld_parse_freq(tokens[1], &freq) && civ_control_set_main_vfo_freq(freq) == 0)
			rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
		else
			rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);

	//
	// Get mode
	//

	} else if (strcmp(cmd, "m") == 0 || strcmp(cmd, "\\get_mode") == 0) {
		// Always return USB with 3kHz bandwidth (not integrated with CI-V mode)
		rigctld_send(server, "USB\n3000\n");

	//
	// Set mode
	//

	} else if ((strcmp(tokens[0], "M") == 0 || strcmp(tokens[0], "\\set_mode") == 0) && token_count >= 3) {
		// Accept but ignore (not integrated with CI-V mode)
		rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);

	//
	// Get PTT
	//

	} else if (strcmp(cmd, "t") == 0 || strcmp(cmd, "\\get_ptt") == 0) {
		snprintf(response, sizeof(response), "%d\n", g_civ_control.ptt ? 1 : 0);
		rigctld_send(server, response);

	//
	// Set PTT
	//

	} else if ((strcmp(tokens[0], "T") == 0 || strcmp(tokens[0], "\\set_ptt") == 0) && token_count >= 2) {
		bool enable = (atoi(tokens[1]) != 0);
		if (civ_control_set_ptt(enable) == 0)
			rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
		else
			rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);

	//
	// Set VFO
	//

	} else if ((strcmp(tokens[0], "V") == 0 || strcmp(tokens[0], "\\set_vfo") == 0) && token_count >= 2) {
		civ_control_set_vfo(strcmp(tokens[1], "VFOB") == 0 ? 1 : 0);
		rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);

	//
	// Get split VFO
	//

	} else if (strcmp(cmd, "s") == 0 || strcmp(cmd, "\\get_split_vfo") == 0) {
		snprintf(response, sizeof(response), "%d\n%s\n",
		         g_civ_control.split_mode == SPLIT_MODE_ON ? 1 : 0,
		         g_civ_control.vfo_b_active ? "VFOA" : "VFOB");
		rigctld_send(server, response);

    } else if ((strcmp(tokens[0], "S") == 0 || strcmp(tokens[0], "\\set_split_vfo") == 0) && token_count >= 2) {
        civ_control_set_split(atoi(tokens[1]) ? SPLIT_MODE_ON : SPLIT_MODE_OFF);
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);

    } else if (strcmp(cmd, "i") == 0 || strcmp(cmd, "\\get_split_freq") == 0) {
        snprintf(response, sizeof(response), "%u\n", g_civ_control.sub_freq);
        rigctld_send(server, response);

    } else if ((strcmp(tokens[0], "I") == 0 || strcmp(tokens[0], "\\set_split_freq") == 0) && token_count >= 2) {
        uint32_t freq;
        if (rigctld_parse_freq(tokens[1], &freq)) {
            civ_control_set_sub_vfo_freq(freq);
            rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        } else {
            rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);
        }

    } else if (strcmp(cmd, "x") == 0 || strcmp(cmd, "\\get_split_mode") == 0) {
        rigctld_send(server, "USB\n3000\n");

    } else if (strcmp(cmd, "v") == 0) {
        rigctld_send_reply_code(server, RIGCTLD_UNSUPPORTED_CMD);

    } else {
        // From the network: no control characters into the terminal
        char shown[64];
        size_t n = 0;
        for (; cmd[n] && n < sizeof(shown) - 1; n++)
            shown[n] = (cmd[n] >= 0x20 && cmd[n] < 0x7f) ? cmd[n] : '?';
        shown[n] = '\0';
        log_error("unknown rigctld command: %s", shown);
        rigctld_send_reply_code(server, RIGCTLD_UNSUPPORTED_CMD);
    }

	free(cmd_copy);
	return close_connection;
}

//
// Client handler thread
//
// Reads commands from connected client line-by-line and dispatches to
// rigctld_process_cmd(). Terminates on disconnect or 'q' command.
//

static void* rigctld_client_handler(void* arg) {
	rigctld_server_t* server = (rigctld_server_t*)arg;

	// Get client address for logging
	struct sockaddr_in addr;
	socklen_t addr_len = sizeof(addr);
	getpeername(server->client_fd, (struct sockaddr*)&addr, &addr_len);

	char addr_str[INET_ADDRSTRLEN];
	inet_ntop(AF_INET, &addr.sin_addr, addr_str, sizeof(addr_str));
	log_print("rigctld client %s:%d connected", addr_str, ntohs(addr.sin_port));

	// Line buffering for command parsing
	char buffer[1024];
	char line_buffer[1024];
	size_t line_len = 0;
	bool line_too_long = false;

	// Read and process commands
	while (!server->stop_requested) {
		ssize_t n = read(server->client_fd, buffer, sizeof(buffer));
		if (n <= 0) {
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
				continue;  // Timeout, check stop_requested
			break;  // Disconnect or error
		}

		// Process byte-by-byte, accumulate lines
		for (ssize_t i = 0; i < n; i++) {
			char c = buffer[i];
			if (c == '\n' || c == '\r') {
				if (line_too_long) {
					// Not executed: what fits may be another command
					line_too_long = false;
					line_len = 0;
					rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);
				} else if (line_len > 0) {
					line_buffer[line_len] = '\0';
					bool close = rigctld_process_cmd(server, line_buffer);
					line_len = 0;
					if (close) goto cleanup;  // 'q' command
				}
			} else if (line_len < sizeof(line_buffer) - 1) {
				line_buffer[line_len++] = c;
			} else {
				line_too_long = true;
			}
		}
	}

cleanup:
	log_print("rigctld client %s:%d disconnected", addr_str, ntohs(addr.sin_port));

	// Clean up client state
	pthread_mutex_lock(&server->mutex);
	if (server->client_fd >= 0) {
		close(server->client_fd);
		server->client_fd = -1;
	}
	server->client_connected = false;
	server->client_thread_running = false;
	pthread_mutex_unlock(&server->mutex);

	return NULL;
}

//
// Listen loop thread
//
// Accepts incoming connections and spawns client handler threads.
// Single client at a time - new connection replaces old one.
//

static void* rigctld_listen_loop(void* arg) {
	rigctld_server_t* server = (rigctld_server_t*)arg;

	while (!server->stop_requested) {
		// Accept incoming connection
		struct sockaddr_in client_addr;
		socklen_t addr_len = sizeof(client_addr);

		int client_fd = accept(server->listen_fd,
		                       (struct sockaddr*)&client_addr, &addr_len);
		if (client_fd < 0) {
			if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
				continue;  // Timeout or interrupted, try again
			if (!server->stop_requested)
				log_error("rigctld accept error: %s", strerror(errno));
			break;
		}

		// Set read timeout on client socket (allows client_handler to check stop_requested)
		struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };  // 200ms
		setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

		pthread_mutex_lock(&server->mutex);

		// Single client at a time: the new connection replaces the old one.
		// Kick a still-running client (shutdown makes its read() return 0),
		// then always join the previous thread, even if it already exited
		// on its own, so its stack is released.
		if (server->client_thread_joinable) {
			if (server->client_thread_running && server->client_fd >= 0)
				shutdown(server->client_fd, SHUT_RDWR);
			pthread_mutex_unlock(&server->mutex);
			pthread_join(server->client_thread, NULL);
			pthread_mutex_lock(&server->mutex);
			server->client_thread_joinable = false;
			server->client_thread_running = false;
		}

		// Close previous client fd if still open (safety check)
		if (server->client_fd >= 0) {
			close(server->client_fd);
		}

		// Set new client
		server->client_fd = client_fd;
		server->client_connected = true;
		server->client_thread_running = true;

		// Start client handler thread (under the mutex, so the handler
		// cannot clear client_thread_running before joinable is set)
		if (pthread_create(&server->client_thread, NULL, rigctld_client_handler, server) != 0) {
			log_error("failed to create rigctld client thread");
			close(server->client_fd);
			server->client_fd = -1;
			server->client_connected = false;
			server->client_thread_running = false;
		} else {
			server->client_thread_joinable = true;
		}

		pthread_mutex_unlock(&server->mutex);
	}

	return NULL;
}

//
// Initialize rigctld server (if not already running)
//
// Creates TCP listen socket on args_rigctld_port (default 4532).
// Starts listen thread to accept connections.
//

int rigctld_init_if_needed(void) {
	rigctld_server_t* server = &g_rigctld_server;

	if (server->running) return 0;  // Already running

	// Create TCP socket
	server->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (server->listen_fd < 0) {
		log_error("rigctld socket creation failed: %s", strerror(errno));
		return -1;
	}

	// SO_REUSEADDR allows quick restart without TIME_WAIT
	int opt = 1;
	setsockopt(server->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

	// Bind to port
	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(args_rigctld_port);

	// Listen address: loopback by default (no authentication on this port)
	const char* bind_addr = args_bind_address ? args_bind_address : "127.0.0.1";
	if (inet_pton(AF_INET, bind_addr, &addr.sin_addr) != 1) {
		log_error("rigctld invalid bind address: %s", bind_addr);
		close(server->listen_fd);
		return -1;
	}

	if (bind(server->listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
		log_error("rigctld bind failed: %s", strerror(errno));
		close(server->listen_fd);
		return -1;
	}

	// Listen (backlog 1 = single client)
	if (listen(server->listen_fd, 1) < 0) {
		log_error("rigctld listen failed: %s", strerror(errno));
		close(server->listen_fd);
		return -1;
	}

	// Set accept() timeout (allows listen thread to check stop_requested periodically)
	struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };  // 200ms
	setsockopt(server->listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

	log_print("starting internal rigctld on %s TCP port %d", bind_addr, args_rigctld_port);

	pthread_mutex_init(&server->mutex, NULL);

	server->stop_requested = false;
	server->running = true;
	server->client_fd = -1;
	server->client_thread_running = false;
	server->client_thread_joinable = false;

	// Start listen thread
	if (pthread_create(&server->listen_thread, NULL, rigctld_listen_loop, server) != 0) {
		log_error("failed to create rigctld listen thread");
		close(server->listen_fd);
		server->running = false;
        return -1;
    }

	return 0;
}

//
// Deinitialize rigctld server
//
// Stops listen thread, disconnects client, cleans up resources.
//

void rigctld_deinit(void) {
	rigctld_server_t* server = &g_rigctld_server;

	if (!server->running) return;

	log_debug("rigctld_deinit: start");

	server->stop_requested = true;

	// Shut down and close listen socket (unblocks accept())
	if (server->listen_fd >= 0) {
		shutdown(server->listen_fd, SHUT_RDWR);
		close(server->listen_fd);
		server->listen_fd = -1;
	}

	// Wait for listen thread to exit
	pthread_join(server->listen_thread, NULL);
	log_debug("rigctld_deinit: listen thread joined");

	// Shut down client socket (unblocks read() in client handler); the
	// handler closes it, or we close it below after the join
	pthread_mutex_lock(&server->mutex);
	if (server->client_fd >= 0)
		shutdown(server->client_fd, SHUT_RDWR);
	bool need_join = server->client_thread_joinable;
	pthread_mutex_unlock(&server->mutex);

	// Join client thread if one was started and not yet joined
	if (need_join) {
		pthread_join(server->client_thread, NULL);
		log_debug("rigctld_deinit: client thread joined");
	}

	pthread_mutex_lock(&server->mutex);
	if (server->client_fd >= 0) {
		close(server->client_fd);
		server->client_fd = -1;
	}
	server->client_thread_joinable = false;
	server->client_thread_running = false;
	pthread_mutex_unlock(&server->mutex);

    pthread_mutex_destroy(&server->mutex);

    server->running = false;
    log_debug("rigctld_deinit: done");
}
