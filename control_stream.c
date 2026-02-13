#include "control_stream.h"
#include "log.h"
#include "args.h"
#include "utils.h"
#include "rigctld.h"
#include "serial_support.h"
#include "status_log.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>

// External error reporting function from main.c
extern void report_error(const char* error_msg, bool need_wait);

// TX sequence buffer length (from Go code)
#define TX_SEQ_BUF_LENGTH_MS 100

// Create control stream
control_stream_t* control_stream_create(void) {
    control_stream_t* s = calloc(1, sizeof(control_stream_t));
    if (!s) {
        return NULL;
    }
    
    pthread_mutex_init(&s->mutex, NULL);
    
    // Allocate serial and audio streams
    s->serial = calloc(1, sizeof(serial_stream_t));
    s->audio = calloc(1, sizeof(audio_stream_t));
    
    if (!s->serial || !s->audio) {
        control_stream_destroy(s);
        return NULL;
    }
    
    return s;
}

// Destroy control stream
void control_stream_destroy(control_stream_t* s) {
    if (!s) {
        return;
    }
    
    if (s->serial) {
        free(s->serial);
    }
    if (s->audio) {
        free(s->audio);
    }
    
    pthread_mutex_destroy(&s->mutex);
    free(s);
}

// Send login packet
int control_stream_send_pkt_login(control_stream_t* s) {
    // Generate random auth start ID (2 bytes)
    uint8_t auth_start_id[2];
    if (get_random_bytes(auth_start_id, 2) != 0) {
        return -1;
    }
    
    // Encode username and password
    uint8_t username_encoded[16];
    uint8_t password_encoded[16];
    passcode_encode(args_username, username_encoded);
    passcode_encode(args_password, password_encoded);
    
    // Build login packet
    uint8_t pkt[176] = {
        0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        // Local SID (8-11)
        (s->common.local_sid >> 24) & 0xff, (s->common.local_sid >> 16) & 0xff,
        (s->common.local_sid >> 8) & 0xff, s->common.local_sid & 0xff,
        // Remote SID (12-15)
        (s->common.remote_sid >> 24) & 0xff, (s->common.remote_sid >> 16) & 0xff,
        (s->common.remote_sid >> 8) & 0xff, s->common.remote_sid & 0xff,
        0x00, 0x00, 0x00, 0x70, 0x01, 0x00, 0x00,
        // Auth inner send seq (23-24)
        s->auth_inner_send_seq & 0xff, (s->auth_inner_send_seq >> 8) & 0xff,
        0x00,
        // Auth start ID (26-27)
        auth_start_id[0], auth_start_id[1],
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    
    // Copy encoded username (64-79)
    memcpy(&pkt[64], username_encoded, 16);
    
    // Copy encoded password (80-95)
    memcpy(&pkt[80], password_encoded, 16);
    
    // Add "icom-pc" identifier (96-103)
    memcpy(&pkt[96], "icom-pc", 7);
    
    // Zero fill rest
    memset(&pkt[104], 0, 72);
    
    // Send the packet (this will use pkt0's send tracked packet method)
    // For now, just send directly
    if (stream_common_send(&s->common, pkt, sizeof(pkt)) != 0) {
        return -1;
    }
    
    s->auth_inner_send_seq++;
    return 0;
}

// Send auth packet
int control_stream_send_pkt_auth(control_stream_t* s, uint8_t magic) {
    uint8_t pkt[64] = {
        0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        // Local SID (8-11)
        (s->common.local_sid >> 24) & 0xff, (s->common.local_sid >> 16) & 0xff,
        (s->common.local_sid >> 8) & 0xff, s->common.local_sid & 0xff,
        // Remote SID (12-15)
        (s->common.remote_sid >> 24) & 0xff, (s->common.remote_sid >> 16) & 0xff,
        (s->common.remote_sid >> 8) & 0xff, s->common.remote_sid & 0xff,
        0x00, 0x00, 0x00, 0x30, 0x01,
        // Magic byte (21)
        magic,
        0x00,
        // Auth inner send seq (23-24)
        s->auth_inner_send_seq & 0xff, (s->auth_inner_send_seq >> 8) & 0xff,
        0x00,
        // Auth ID (26-31)
        s->auth_id[0], s->auth_id[1], s->auth_id[2], 
        s->auth_id[3], s->auth_id[4], s->auth_id[5],
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    
    if (stream_common_send(&s->common, pkt, sizeof(pkt)) != 0) {
        return -1;
    }
    
    s->auth_inner_send_seq++;
    return 0;
}

// Send request for serial and audio streams
int control_stream_send_request_serial_and_audio(control_stream_t* s) {
    log_debug("requesting serial and audio stream");
    
    uint16_t tx_seq_buf_length_ms = TX_SEQ_BUF_LENGTH_MS;
    uint8_t username_encoded[16];
    passcode_encode(args_username, username_encoded);
    
    uint8_t pkt[144] = {
        0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        // Local SID (8-11)
        (s->common.local_sid >> 24) & 0xff, (s->common.local_sid >> 16) & 0xff,
        (s->common.local_sid >> 8) & 0xff, s->common.local_sid & 0xff,
        // Remote SID (12-15)
        (s->common.remote_sid >> 24) & 0xff, (s->common.remote_sid >> 16) & 0xff,
        (s->common.remote_sid >> 8) & 0xff, s->common.remote_sid & 0xff,
        0x00, 0x00, 0x00, 0x80, 0x01, 0x03, 0x00,
        // Auth inner send seq (23-24)
        s->auth_inner_send_seq & 0xff, (s->auth_inner_send_seq >> 8) & 0xff,
        0x00,
        // Auth ID (26-31)
        s->auth_id[0], s->auth_id[1], s->auth_id[2],
        s->auth_id[3], s->auth_id[4], s->auth_id[5]
    };
    
    // Copy a8_reply_id (32-47)
    memcpy(&pkt[32], s->a8_reply_id, 16);
    
    // Zero padding
    memset(&pkt[48], 0, 16);
    
    // Add "IC-705" identifier (64-71)
    memcpy(&pkt[64], "IC-705", 6);
    memset(&pkt[70], 0, 26); // Zero fill rest
    
    // Copy encoded username (96-111)
    memcpy(&pkt[96], username_encoded, 16);
    
    // Audio/serial configuration (112-143)
    pkt[112] = 0x01; // ???
    pkt[113] = 0x01;
    pkt[114] = 0x04;
    pkt[115] = 0x04;
    pkt[116] = 0x00;
    pkt[117] = 0x00;
    pkt[118] = (AUDIO_SAMPLE_RATE >> 8) & 0xff;
    pkt[119] = AUDIO_SAMPLE_RATE & 0xff;
    pkt[120] = 0x00;
    pkt[121] = 0x00;
    pkt[122] = (AUDIO_SAMPLE_RATE >> 8) & 0xff;
    pkt[123] = AUDIO_SAMPLE_RATE & 0xff;
    pkt[124] = 0x00;
    pkt[125] = 0x00;
    pkt[126] = (SERIAL_STREAM_PORT >> 8) & 0xff;
    pkt[127] = SERIAL_STREAM_PORT & 0xff;
    pkt[128] = 0x00;
    pkt[129] = 0x00;
    pkt[130] = (AUDIO_STREAM_PORT >> 8) & 0xff;
    pkt[131] = AUDIO_STREAM_PORT & 0xff;
    pkt[132] = 0x00;
    pkt[133] = 0x00;
    pkt[134] = (tx_seq_buf_length_ms >> 8) & 0xff;
    pkt[135] = tx_seq_buf_length_ms & 0xff;
    pkt[136] = 0x01;
    
    // Zero fill rest
    memset(&pkt[137], 0, 7);
    
    if (stream_common_send(&s->common, pkt, sizeof(pkt)) != 0) {
        return -1;
    }
    
    s->auth_inner_send_seq++;
    return 0;
}

// Helper: Send request if conditions are met
static void send_request_serial_and_audio_if_possible(control_stream_t* s) {
    if (!s->serial_and_audio_stream_opened && s->auth_ok && s->got_a8_reply_id) {
        if (control_stream_send_request_serial_and_audio(s) != 0) {
            report_error("failed to send serial/audio request", true);
        }
    }
}

// Handle received packets
int control_stream_handle_read(control_stream_t* s, const uint8_t* data, size_t len) {
    switch (len) {
        case 168:
            // 0xa8 packet - contains a8_reply_id
            if (memcmp(data, "\xa8\x00\x00\x00\x00\x00", 6) == 0) {
                memcpy(s->a8_reply_id, &data[66], 16);
                s->got_a8_reply_id = true;
            }
            break;
            
        case 64:
            // 0x40 packet - auth response
            if (memcmp(data, "\x40\x00\x00\x00\x00\x00", 6) == 0) {
                // Stop reauth timeout
                s->reauth_timeout = 0;
                log_debug("auth ok");
                
                if (data[21] == 0x05) { // Answer for second auth
                    s->auth_ok = true;
                    send_request_serial_and_audio_if_possible(s);
                }
            }
            break;
            
        case 80:
            // 0x50 packet - error/disconnect notification
            if (memcmp(data, "\x50\x00\x00\x00\x00\x00", 6) == 0) {
                if (memcmp(&data[48], "\xff\xff\xff", 3) == 0) {
                    if (!s->serial_and_audio_stream_opened) {
                        return ERR_AUTH_FAILED; // "auth failed, try rebooting the radio"
                    }
                    return ERR_AUTH_FAILED; // "auth failed"
                }
                
                if (memcmp(&data[48], "\x00\x00\x00", 3) == 0 && data[64] == 0x01) {
                    return ERR_NETWORK; // "got radio disconnected"
                }
            }
            break;
            
        case 144:
            // 0x90 packet - serial/audio stream success
            if (!s->serial_and_audio_stream_opened && 
                memcmp(data, "\x90\x00\x00\x00\x00\x00", 6) == 0 && 
                data[96] == 1) {
                
                // Stop timeout
                s->request_serial_audio_timeout = 0;
                
                // Parse device name
                char* dev_name = parse_null_terminated_string(&data[64], 32);
                if (dev_name) {
                    log_print("got serial and audio request success, device name: %s", dev_name);
                    
                    // Update SIDs from response (radio may have changed them)
                    s->common.remote_sid = ((uint32_t)data[8] << 24) | 
                                          ((uint32_t)data[9] << 16) | 
                                          ((uint32_t)data[10] << 8) | 
                                          data[11];
                    s->common.local_sid = ((uint32_t)data[12] << 24) | 
                                         ((uint32_t)data[13] << 16) | 
                                         ((uint32_t)data[14] << 8) | 
                                         data[15];
                    
                    // Update auth ID
                    memcpy(s->auth_id, &data[26], 6);
                    s->got_auth_id = true;
                    
                    // Start periodic status log
                    status_log_start_periodic_print();
                    
                    // Initialize serial and audio streams
                    if (serial_stream_init(dev_name) != 0) {
                        free(dev_name);
                        return ERR_GENERIC; // "serial/init failed"
                    }
                    
                    if (audio_stream_init(dev_name) != 0) {
                        free(dev_name);
                        return ERR_GENERIC; // "audio/init failed"
                    }
                    
                    s->serial_and_audio_stream_opened = true;
                    
                    // Start command runners
                    run_cmd_runner_start_if_needed(args_run_cmd);
                    
                    if (args_enable_serial_device) {
                        serial_cmd_runner_start_if_needed(args_run_cmd_on_serial_port_created);
                    }
                    
                    // Initialize rigctld
                    if (rigctld_init_if_needed() != 0) {
                        free(dev_name);
                        return ERR_GENERIC;
                    }
                    
                    free(dev_name);
                }
            }
            break;
    }
    
    return 0;
}

// Callback for stream_common read thread
static void control_stream_read_callback(void* user_data, const uint8_t* data, size_t len) {
    control_stream_t* s = (control_stream_t*)user_data;
    
    if (!s->deinitializing) {
        int err = control_stream_handle_read(s, data, len);
        if (err != 0) {
            const char* msg = "unknown error";
            bool need_wait = true;
            
            switch (err) {
                case ERR_AUTH_FAILED:
                    msg = "auth failed";
                    break;
                case ERR_NETWORK:
                    msg = "got radio disconnected";
                    need_wait = false;
                    break;
            }
            
            report_error(msg, need_wait);
        }
    }
}

// Main loop thread
static void* control_stream_loop(void* arg) {
    control_stream_t* s = (control_stream_t*)arg;
    
    time_t last_reauth = time(NULL);
    
    while (!s->deinit_needed) {
        // Check for reauth interval
        time_t now = time(NULL);
        if (difftime(now, last_reauth) >= REAUTH_INTERVAL_SEC) {
            log_debug("sending auth");
            s->reauth_timeout = now + REAUTH_TIMEOUT_SEC;
            
            if (control_stream_send_pkt_auth(s, 0x05) != 0) {
                report_error("failed to send reauth", true);
            }
            
            last_reauth = now;
        }
        
        // Check for reauth timeout
        if (s->reauth_timeout != 0 && now >= s->reauth_timeout) {
            log_error("auth timeout, audio/serial stream may stop");
            s->reauth_timeout = 0;
        }
        
        // Check for serial/audio request timeout
        if (s->request_serial_audio_timeout != 0 && now >= s->request_serial_audio_timeout) {
            report_error("login/serial/audio request timeout", true);
            s->request_serial_audio_timeout = 0;
        }
        
        // Sleep for a bit
        usleep(100000); // 100ms
    }
    
    s->deinit_finished = true;
    return NULL;
}

// Initialize control stream
int control_stream_init(control_stream_t* s) {
    log_debug("init");
    
    // Initialize common stream
    if (stream_common_init(&s->common, "control", CONTROL_STREAM_PORT) != 0) {
        return ERR_GENERIC;
    }
    
    // Set read callback
    s->common.read_callback = control_stream_read_callback;
    s->common.read_callback_user_data = s;
    
    // Start the stream
    if (stream_common_start(&s->common) != 0) {
        return ERR_GENERIC;
    }
    
    // Send login packet
    if (control_stream_send_pkt_login(s) != 0) {
        return ERR_GENERIC;
    }
    
    log_debug("expecting login answer");
    
    // Wait for login response (0x60 packet, 96 bytes)
    uint8_t response[96];
    uint8_t expected_prefix[] = {0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00};
    
    if (stream_common_expect(&s->common, 96, expected_prefix, 8, response, sizeof(response)) != 0) {
        return ERR_GENERIC;
    }
    
    // Check for auth failure
    if (memcmp(&response[48], "\xff\xff\xff\xfe", 4) == 0) {
        return ERR_AUTH_FAILED; // Invalid username/password
    }
    
    // Extract auth ID
    memcpy(s->auth_id, &response[26], 6);
    s->got_auth_id = true;
    
    // Send first auth
    if (control_stream_send_pkt_auth(s, 0x02) != 0) {
        return ERR_GENERIC;
    }
    
    log_debug("login ok, first auth sent...");
    
    // Send second auth
    if (control_stream_send_pkt_auth(s, 0x05) != 0) {
        return ERR_GENERIC;
    }
    
    log_debug("second auth sent...");
    
    // Set timeout for serial/audio request
    s->request_serial_audio_timeout = time(NULL) + 5; // 5 second timeout
    
    // Start the main loop thread
    s->deinit_needed = false;
    s->deinit_finished = false;
    
    if (pthread_create(&s->loop_thread, NULL, control_stream_loop, s) != 0) {
        log_error("failed to create control stream loop thread");
        return ERR_GENERIC;
    }
    
    return 0;
}

// Deinitialize control stream
void control_stream_deinit(control_stream_t* s) {
    if (!s) {
        return;
    }
    
    s->deinitializing = true;
    s->serial_and_audio_stream_opened = false;
    
    // Stop periodic status log
    status_log_stop_periodic_print();
    
    // Signal loop thread to stop
    s->deinit_needed = true;
    
    // Wait for loop thread to finish
    if (s->loop_thread) {
        pthread_join(s->loop_thread, NULL);
    }
    
    // Reset timers
    s->request_serial_audio_timeout = 0;
    
    // Send deauth if we're properly connected
    if (s->got_auth_id && s->common.got_remote_sid) {
        log_debug("sending deauth");
        control_stream_send_pkt_auth(s, 0x01);
        
        // Wait a bit for radio to process
        usleep(500000); // 500ms
    }
    
    // Deinitialize common stream
    stream_common_deinit(&s->common);
    
    // Deinitialize serial and audio
    serial_stream_deinit();
    audio_stream_deinit();
}
