#ifndef KAPPANHANG_CONTROL_STREAM_H
#define KAPPANHANG_CONTROL_STREAM_H

#include "common.h"
#include "stream_common.h"
#include "serial_stream.h"
#include "audio_stream.h"
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>

// Port definitions
#define CONTROL_STREAM_PORT 50001
#define SERIAL_STREAM_PORT  50002
#define AUDIO_STREAM_PORT   50003

// Timing constants
#define REAUTH_INTERVAL_SEC 60  // 1 minute
#define REAUTH_TIMEOUT_SEC  3   // 3 seconds

// Control stream structure
typedef struct control_stream {
    stream_common_t common;
    serial_stream_t* serial;
    audio_stream_t* audio;
    
    // Threading
    pthread_t loop_thread;
    pthread_mutex_t mutex;
    bool deinit_needed;
    bool deinit_finished;
    bool deinitializing;
    
    // Authentication state
    uint16_t auth_inner_send_seq;
    uint8_t auth_id[6];
    bool got_auth_id;
    bool auth_ok;
    
    uint8_t a8_reply_id[16];
    bool got_a8_reply_id;
    
    bool serial_and_audio_stream_opened;
    
    // Timers (using time_t for simplicity)
    time_t request_serial_audio_timeout;
    time_t reauth_timeout;
    time_t last_reauth_time;
    
} control_stream_t;

// Create/destroy
control_stream_t* control_stream_create(void);
void control_stream_destroy(control_stream_t* s);

// Initialize/deinitialize
int control_stream_init(control_stream_t* s);
void control_stream_deinit(control_stream_t* s);

// Packet sending functions
int control_stream_send_pkt_login(control_stream_t* s);
int control_stream_send_pkt_auth(control_stream_t* s, uint8_t magic);
int control_stream_send_request_serial_and_audio(control_stream_t* s);

// Packet handling
int control_stream_handle_read(control_stream_t* s, const uint8_t* data, size_t len);

#endif // KAPPANHANG_CONTROL_STREAM_H
