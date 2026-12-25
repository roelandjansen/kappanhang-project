#include <stdio.h>
#include "control_stream.h"
#include "log.h"
#include "args.h"
#include "utils.h"
#include "rigctld.h"
#include "cmdrunner.h"
#include "serial_support.h"
#include "status_log.h"
#include "civ_control.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>

extern void report_error(const char* error_msg, bool need_wait);

//
// Global timestamp for last auth timeout (for audio_stream to check)
//

time_t g_last_auth_timeout = 0;

#define TX_SEQ_BUF_LENGTH_MS 100

//
// Reverse-lookup an IPv4 address to a hostname.
// Returns true and fills host_buf on success, false on failure.
//

static bool reverse_lookup_ip(const uint8_t* ip, char* host_buf, size_t host_len) {
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = ((uint32_t)ip[0])       |
	                      ((uint32_t)ip[1] << 8)  |
	                      ((uint32_t)ip[2] << 16) |
	                      ((uint32_t)ip[3] << 24);

	if (getnameinfo((struct sockaddr*)&sa, sizeof(sa),
	                host_buf, host_len,
	                NULL, 0, NI_NAMEREQD) == 0) {
		return true;
	}
	return false;
}

//
// Controlling client info — parsed from 0x90 session packet.
// Offset 0x64: client name (16 bytes, null-padded)
// Offset 0x84: client IP  (4 bytes in 16-byte field)
// Both zero = no client currently controlling.
// If the IP has a PTR record, the resolved hostname is shown.
//

static void log_controlling_client(const uint8_t* response, size_t len,
                                   const char* prefix) {
	if (len < 0x88) return;

	const char* name = (const char*)&response[0x64];
	const uint8_t* ip = &response[0x84];

	bool has_name = (name[0] != '\0');
	bool has_ip   = (ip[0] || ip[1] || ip[2] || ip[3]);

	if (!has_name && !has_ip) {
		log_print("%s: none", prefix);
		return;
	}

	char ip_str[INET_ADDRSTRLEN] = {0};
	char host_str[256] = {0};
	bool has_ptr = false;

	if (has_ip) {
		snprintf(ip_str, sizeof(ip_str), "%u.%u.%u.%u",
		         ip[0], ip[1], ip[2], ip[3]);
		has_ptr = reverse_lookup_ip(ip, host_str, sizeof(host_str));
	}

	char name_buf[17] = {0};
	strncpy(name_buf, name, 16);

	// Name comes from the network: replace control and non-ASCII bytes so
	// it cannot inject terminal escape sequences into the log
	for (char* p = name_buf; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 0x20 || c > 0x7e)
			*p = '?';
	}

	if (has_name && has_ip && has_ptr)
		log_print("%s: %s (%s / %s)", prefix, name_buf, host_str, ip_str);
	else if (has_name && has_ip)
		log_print("%s: %s (%s)", prefix, name_buf, ip_str);
	else if (has_name)
		log_print("%s: %s", prefix, name_buf);
	else if (has_ptr)
		log_print("%s: %s (%s)", prefix, host_str, ip_str);
	else
		log_print("%s: %s", prefix, ip_str);
}

//
// Create / destroy
//

control_stream_t* control_stream_create(void) {
	control_stream_t* s = calloc(1, sizeof(control_stream_t));
	if (!s) return NULL;
	pthread_mutex_init(&s->mutex, NULL);
	s->serial = calloc(1, sizeof(serial_stream_t));
	s->audio  = calloc(1, sizeof(audio_stream_t));
	if (!s->serial || !s->audio) {
		control_stream_destroy(s);
		return NULL;
	}
	return s;
}

void control_stream_destroy(control_stream_t* s) {
	if (!s) return;
	if (s->serial) free(s->serial);
	if (s->audio)  free(s->audio);
	pthread_mutex_destroy(&s->mutex);
	free(s);
}

//
// Login packet (0x80)
//

int control_stream_send_pkt_login(control_stream_t* s) {
	uint8_t auth_start_id[2];
	if (get_random_bytes(auth_start_id, 2) != 0) return -1;

	uint8_t username_encoded[16];
	uint8_t password_encoded[16];
	passcode_encode(args_username, username_encoded);
	passcode_encode(args_password, password_encoded);

	uint8_t pkt[128] = {
		0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
		(s->common.local_sid >> 24) & 0xff, (s->common.local_sid >> 16) & 0xff,
		(s->common.local_sid >> 8)  & 0xff,  s->common.local_sid & 0xff,
		(s->common.remote_sid >> 24) & 0xff, (s->common.remote_sid >> 16) & 0xff,
		(s->common.remote_sid >> 8)  & 0xff,  s->common.remote_sid & 0xff,
		0x00, 0x00, 0x00, 0x70, 0x01, 0x00, 0x30,
		s->auth_inner_send_seq & 0xff, (s->auth_inner_send_seq >> 8) & 0xff,
		0x00,
		auth_start_id[0], auth_start_id[1],
	};
	memset(&pkt[28], 0, 36);
	memcpy(&pkt[64], username_encoded, 16);
	memcpy(&pkt[80], password_encoded, 16);
	memcpy(&pkt[96], "icom-pc", 7);
	memset(&pkt[103], 0, 25);

	if (stream_common_send(&s->common, pkt, sizeof(pkt)) != 0) return -1;
	s->auth_inner_send_seq++;
	return 0;
}

//
// Auth packet (0x40)
//

int control_stream_send_pkt_auth(control_stream_t* s, uint8_t magic) {
	log_debug("sending auth: magic=0x%02x seq=%d", magic, s->auth_inner_send_seq);

	uint8_t pkt[64] = {
		0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00,
		(s->common.local_sid >> 24) & 0xff, (s->common.local_sid >> 16) & 0xff,
		(s->common.local_sid >> 8)  & 0xff,  s->common.local_sid & 0xff,
		(s->common.remote_sid >> 24) & 0xff, (s->common.remote_sid >> 16) & 0xff,
		(s->common.remote_sid >> 8)  & 0xff,  s->common.remote_sid & 0xff,
		0x00, 0x00, 0x00, 0x30,
		0x01, magic, 0x00,
		s->auth_inner_send_seq & 0xff, (s->auth_inner_send_seq >> 8) & 0xff,
		0x00,
		s->auth_id[0], s->auth_id[1], s->auth_id[2],
		s->auth_id[3], s->auth_id[4], s->auth_id[5],
	};
	memset(&pkt[32], 0, 32);

	if (stream_common_send(&s->common, pkt, sizeof(pkt)) != 0) return -1;
	s->auth_inner_send_seq++;
	return 0;
}

//
// Serial and audio stream request (0x90)
//

int control_stream_send_request_serial_and_audio(control_stream_t* s) {
	log_debug("requesting serial and audio stream");

	uint16_t tx_seq_buf_length_ms = TX_SEQ_BUF_LENGTH_MS;
	uint8_t username_encoded[16];
	passcode_encode(args_username, username_encoded);

	uint8_t pkt[144];
	memset(pkt, 0, sizeof(pkt));
	pkt[0]  = 0x90;
	pkt[8]  = (s->common.local_sid >> 24) & 0xff;
	pkt[9]  = (s->common.local_sid >> 16) & 0xff;
	pkt[10] = (s->common.local_sid >> 8)  & 0xff;
	pkt[11] =  s->common.local_sid & 0xff;
	pkt[12] = (s->common.remote_sid >> 24) & 0xff;
	pkt[13] = (s->common.remote_sid >> 16) & 0xff;
	pkt[14] = (s->common.remote_sid >> 8)  & 0xff;
	pkt[15] =  s->common.remote_sid & 0xff;
	pkt[19] = 0x80;
	pkt[20] = 0x01;
	pkt[21] = 0x03;
	pkt[23] = s->auth_inner_send_seq & 0xff;
	pkt[24] = (s->auth_inner_send_seq >> 8) & 0xff;
	pkt[26] = s->auth_id[0]; pkt[27] = s->auth_id[1]; pkt[28] = s->auth_id[2];
	pkt[29] = s->auth_id[3]; pkt[30] = s->auth_id[4]; pkt[31] = s->auth_id[5];
	memcpy(&pkt[32], s->a8_reply_id, 16);

	// Use discovered device name if available, otherwise fall back to a generic name
	const char* name = s->device_name[0] ? s->device_name : "ICOM";
	memcpy(&pkt[64], name, strlen(name));

	memcpy(&pkt[96], username_encoded, 16);
	pkt[112] = 0x01; pkt[113] = 0x01;
	pkt[114] = args_stereo ? 0x10 : 0x04; pkt[115] = 0x04;
	pkt[118] = (AUDIO_SAMPLE_RATE >> 8) & 0xff;
	pkt[119] =  AUDIO_SAMPLE_RATE & 0xff;
	pkt[122] = (AUDIO_SAMPLE_RATE >> 8) & 0xff;
	pkt[123] =  AUDIO_SAMPLE_RATE & 0xff;
	pkt[126] = ((args_base_port + 1) >> 8) & 0xff;
	pkt[127] =  (args_base_port + 1) & 0xff;
	pkt[130] = ((args_base_port + 2) >> 8) & 0xff;
	pkt[131] =  (args_base_port + 2) & 0xff;
	pkt[134] = (tx_seq_buf_length_ms >> 8) & 0xff;
	pkt[135] =  tx_seq_buf_length_ms & 0xff;
	pkt[136] = 0x01;

	if (stream_common_send(&s->common, pkt, sizeof(pkt)) != 0) return -1;
	s->auth_inner_send_seq++;
	return 0;
}

//
// Internal helpers
//

static void send_request_serial_and_audio_if_possible(control_stream_t* s) {
	log_debug("check request: opened=%d auth_ok=%d got_a8=%d",
		s->serial_and_audio_stream_opened, s->auth_ok, s->got_a8_reply_id);
	if (!s->serial_and_audio_stream_opened && s->auth_ok && s->got_a8_reply_id) {
		if (control_stream_send_request_serial_and_audio(s) != 0)
			report_error("failed to send serial/audio request", true);
	}
}

static void control_stream_send_144_reply(control_stream_t* s, const uint8_t* data) {
	uint8_t reply[144];
	memcpy(reply, data, 144);
	reply[8]  = data[12]; reply[9]  = data[13];
	reply[10] = data[14]; reply[11] = data[15];
	reply[12] = data[8];  reply[13] = data[9];
	reply[14] = data[10]; reply[15] = data[11];
	reply[20] = 0x01;
	reply[21] = 0x03;
	reply[22] = 0x00;
	reply[23] = s->auth_inner_send_seq & 0xff;
	reply[24] = (s->auth_inner_send_seq >> 8) & 0xff;
	stream_common_send(&s->common, reply, sizeof(reply));
	s->auth_inner_send_seq++;
}

static int control_stream_init_audio(control_stream_t* s, const char* dev_name) {
	s->request_serial_audio_timeout = 0;

	if (serial_stream_init(dev_name) != 0) {
		log_error("serial_stream_init failed");
		return ERR_GENERIC;
	}
	if (audio_stream_init(dev_name) != 0) {
		log_error("audio_stream_init failed");
		return ERR_GENERIC;
	}
	s->serial_and_audio_stream_opened = true;

	// Initialize status log data but don't start periodic printing
	status_log_init_data();
	status_log_print();   // Print once on startup

	run_cmd_runner_start_if_needed(args_run_cmd);

	if (args_enable_serial_device) {
		char* cmd = args_run_cmd_on_serial_port_created;
		char default_cmd[256] = {0};
		if (!cmd) {
			//
			// Check for socat availability using access() instead of system()
			// This avoids spawning a shell and is more secure.
			//

			bool socat_found = (access("/usr/bin/socat", X_OK) == 0) ||
							   (access("/bin/socat", X_OK) == 0) ||
							   (access("/usr/local/bin/socat", X_OK) == 0);
			if (!socat_found) {
				log_print("note: socat not found — skipping serial bridge (install socat or use -o to set command)");
			} else {
				snprintf(default_cmd, sizeof(default_cmd),
					"socat /tmp/kappanhang-%s.pty /tmp/vmware.pty", dev_name);
				cmd = default_cmd;
			}
		}
		if (cmd)
			serial_cmd_runner_start_if_needed(cmd);
	}

	// rigctld is optional — log warning if it fails (e.g., port in use)
	if (rigctld_init_if_needed() != 0)
		log_error("rigctld unavailable (port %d in use?)", args_rigctld_port);
	log_feedback("connected — press ? for help");
	return 0;
}

//
// Incoming packet dispatch
//

int control_stream_handle_read(control_stream_t* s, const uint8_t* data, size_t len) {
	uint16_t pkt_type = len >= 1 ? data[0] : 0;
	log_debug("RX: len=%zu type=0x%04x", len, pkt_type);

	switch (len) {
		case 168:
			if (memcmp(data, "\xa8\x00\x00\x00\x00\x00", 6) == 0) {
				log_debug("got 0xa8 packet");
				memcpy(s->a8_reply_id, &data[66], 16);
				s->got_a8_reply_id = true;
				send_request_serial_and_audio_if_possible(s);
			}
			break;

		case 64:
			if (memcmp(data, "\x40\x00\x00\x00\x00\x00", 6) == 0) {
				log_debug("got auth response: magic=0x%02x", data[21]);
				s->reauth_timeout = 0;
				if (data[21] == 0x05) {
					log_debug("auth complete");
					s->auth_ok = true;
					send_request_serial_and_audio_if_possible(s);
				}
			}
			break;

		case 80:
			if (memcmp(data, "\x50\x00\x00\x00\x00\x00", 6) == 0) {
				if (memcmp(&data[48], "\xff\xff\xff\xff", 4) == 0)
					return ERR_AUTH_FAILED;
				if (memcmp(&data[48], "\x00\x00\x00", 3) == 0 && data[64] == 0x01)
					return ERR_NETWORK;
			}
			break;

		case 144:
			if (memcmp(data, "\x90\x00\x00\x00\x00\x00", 6) == 0) {
				log_debug("got 0x90 packet: data[96]=%d opened=%d",
					data[96], s->serial_and_audio_stream_opened);

				if (data[96] == 0 && !s->serial_and_audio_stream_opened) {
					// Session offer from rig
					s->common.remote_sid = ((uint32_t)data[8]  << 24) |
					                       ((uint32_t)data[9]  << 16) |
					                       ((uint32_t)data[10] << 8)  | data[11];
					s->common.local_sid  = ((uint32_t)data[12] << 24) |
					                       ((uint32_t)data[13] << 16) |
					                       ((uint32_t)data[14] << 8)  | data[15];
					memcpy(s->auth_id, &data[26], 6);
					s->got_auth_id = true;
					memset(s->device_name, 0, sizeof(s->device_name));
					strncpy(s->device_name, (const char*)&data[64], sizeof(s->device_name) - 1);
					sanitize_device_name(s->device_name);
					control_stream_send_144_reply(s, data);

				} else if (data[96] == 0 && s->serial_and_audio_stream_opened) {
					// Session revoked by admin — we've been kicked.
					// The 0x90 packet carries the new client's info.
					log_feedback("session revoked by server (kicked)");
					log_controlling_client(data, 144, "new controlling client");
					s->session_ended = true;
					return ERR_NETWORK;

				} else if (data[96] == 1 && !s->serial_and_audio_stream_opened) {
					// Session granted — log controlling client and start streams
					memset(s->device_name, 0, sizeof(s->device_name));
					strncpy(s->device_name, (const char*)&data[64], sizeof(s->device_name) - 1);
					sanitize_device_name(s->device_name);
					log_print("got serial and audio request success, device name: %s", s->device_name);
					log_controlling_client(data, 144, "controlling client");
					// Notify CI-V control of device model for band table selection
					civ_control_set_device_model(s->device_name);
					int err = control_stream_init_audio(s, s->device_name);
					if (err != 0) return err;

				} else {
					log_debug("ignoring 0x90 packet (data[96]=%d opened=%d)",
						data[96], s->serial_and_audio_stream_opened);
				}
			}
			break;
	}

	return 0;
}

static void control_stream_read_callback(void* user_data, const uint8_t* data, size_t len) {
	control_stream_t* s = (control_stream_t*)user_data;
	if (!s->deinitializing) {
		int err = control_stream_handle_read(s, data, len);
		if (err != 0) {
			if (err == ERR_AUTH_FAILED) s->session_ended = true;
			const char* msg  = "could not open the serial or audio stream";
			bool need_wait   = true;
			switch (err) {
				case ERR_AUTH_FAILED: msg = "auth failed";                              break;
				case ERR_NETWORK:     msg = "got radio disconnected"; need_wait = false; break;
			}
			report_error(msg, need_wait);
		}
	}
}

//
// Control stream loop — periodic reauth
//

static void* control_stream_loop(void* arg) {
	control_stream_t* s = (control_stream_t*)arg;
	time_t last_reauth = time(NULL);

	while (!s->deinit_needed) {
		time_t now = time(NULL);

		if (difftime(now, last_reauth) >= REAUTH_INTERVAL_SEC) {
			log_debug("sending reauth");
			s->reauth_timeout = now + REAUTH_TIMEOUT_SEC;
			if (control_stream_send_pkt_auth(s, 0x05) != 0)
				report_error("failed to send reauth", true);
			last_reauth = now;
		}

		if (s->reauth_timeout != 0 && now >= s->reauth_timeout) {
			log_error("auth timeout, audio/serial stream may stop");
			g_last_auth_timeout = now;  // Record for audio_stream to check
			s->reauth_timeout = 0;
		}

		if (s->request_serial_audio_timeout != 0 &&
		    now >= s->request_serial_audio_timeout) {
			report_error("login/serial/audio request timeout", true);
			s->request_serial_audio_timeout = 0;
		}

		usleep(100000);
	}

	return NULL;
}

//
// Init / deinit
//

int control_stream_init(control_stream_t* s) {
	log_debug("init");
	g_last_auth_timeout = 0;   // Of an earlier connection

	if (stream_common_init(&s->common, "control", args_base_port) != 0)
		return ERR_GENERIC;

	// Propagate ERR_DNS so main() can bail immediately without retrying
	int err = stream_common_start(&s->common);
	if (err != 0) return err;

	if (control_stream_send_pkt_login(s) != 0) return ERR_GENERIC;

	log_debug("expecting login answer");
	uint8_t response[96];
	uint8_t expected_prefix[] = {0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00};
	if (stream_common_expect(&s->common, 96, expected_prefix, 8,
	                          response, sizeof(response)) != 0)
		return ERR_GENERIC;

	if (memcmp(&response[48], "\xff\xff\xff\xfe", 4) == 0)
		return ERR_AUTH_FAILED;

	memcpy(s->auth_id, &response[26], 6);
	s->got_auth_id = true;

	if (control_stream_send_pkt_auth(s, 0x02) != 0) return ERR_GENERIC;
	log_debug("login ok, first auth sent...");
	if (control_stream_send_pkt_auth(s, 0x05) != 0) return ERR_GENERIC;
	log_debug("second auth sent...");

	s->auth_ok = true;
	s->request_serial_audio_timeout = time(NULL) + 5;
	s->deinit_needed = false;
	stream_common_set_read_callback(&s->common, control_stream_read_callback, s);

	if (pthread_create(&s->loop_thread, NULL, control_stream_loop, s) != 0) {
		log_error("failed to create control stream loop thread");
		return ERR_GENERIC;
	}

	return 0;
}

void control_stream_deinit(control_stream_t* s) {
	if (!s) return;
	log_debug("control_stream_deinit: start");

	s->deinitializing = true;
	s->serial_and_audio_stream_opened = false;
	status_log_stop_periodic_print();

	s->deinit_needed = true;
	if (s->loop_thread) {
		pthread_join(s->loop_thread, NULL);
		s->loop_thread = 0;
	}
	log_debug("control_stream_deinit: loop thread joined");

	s->request_serial_audio_timeout = 0;

	// Send deauth before closing socket
	if (s->got_auth_id && s->common.got_remote_sid) {
		log_debug("control_stream_deinit: sending deauth");
		control_stream_send_pkt_auth(s, 0x01);
		usleep(200000);
	}

	// The reader thread starts the audio and serial streams (0x90 packet):
	// it must be gone before they are torn down
	stream_common_stop_reader(&s->common);
	s->serial_and_audio_stream_opened = false;

	// Deinit audio and serial first — they have their own sockets
	log_debug("control_stream_deinit: audio_stream_deinit");
	audio_stream_deinit();
	log_debug("control_stream_deinit: audio_stream_deinit done");

	log_debug("control_stream_deinit: serial_stream_deinit");
	serial_stream_deinit();
	log_debug("control_stream_deinit: serial_stream_deinit done");

	log_debug("control_stream_deinit: stream_common_deinit");
	stream_common_deinit(&s->common);
	log_debug("control_stream_deinit: stream_common_deinit done");

	log_debug("control_stream_deinit: done");
}
