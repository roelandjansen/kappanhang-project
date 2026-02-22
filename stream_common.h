#ifndef KAPPANHANG_STREAM_COMMON_H
#define KAPPANHANG_STREAM_COMMON_H
#include <stdint.h>
#include <stdbool.h>
#include <netinet/in.h>
#include <pthread.h>
#include "common.h"
// Forward declarations
typedef struct pkt0 pkt0_t;
typedef struct pkt7 pkt7_t;
// Sequence number range for retransmit requests
// seq_num_range_t defined in common.h
// Stream common structure - shared network state
typedef struct stream_common {
    char* name;
    int port;
    int sock_fd;
    struct sockaddr_in server_addr;
    bool connected;
    
    uint32_t local_sid;   // Session ID
    uint32_t remote_sid;
    bool got_remote_sid;
    
    // Packet handlers
    pkt0_t* pkt0;
    pkt7_t* pkt7;
    
    // Read thread
    pthread_t read_thread;
    pthread_mutex_t read_mutex;
    bool read_thread_running;
    bool reader_close_needed;
    
    // Read queue (simple ring buffer)
    uint8_t** read_queue;
    size_t* read_queue_lens;
    size_t read_queue_capacity;
    size_t read_queue_head;
    size_t read_queue_tail;
    pthread_cond_t read_queue_cond;
    
    // Read callback (for control_stream to handle packets)
    void (*read_callback)(void* user_data, const uint8_t* data, size_t len);
    void* read_callback_user_data;
    
} stream_common_t;
// Initialize/deinitialize
int stream_common_init(stream_common_t* sc, const char* name, int port);
void stream_common_deinit(stream_common_t* sc);
// Start the stream (connect and start reading)
int stream_common_start(stream_common_t* sc);
// Send data - routes through pkt0 tracking when active (assigns seq, stores for retransmit)
int stream_common_send(stream_common_t* sc, const uint8_t* data, size_t len);
// Raw send - bypasses pkt0 tracking. Use for handshake packets and retransmit
// responses where tracking would cause infinite loops or is otherwise inappropriate.
int stream_common_send_raw(stream_common_t* sc, const uint8_t* data, size_t len);
// Read from queue (blocking with timeout)
int stream_common_read(stream_common_t* sc, uint8_t* buf, size_t buf_size, 
                       size_t* out_len, uint32_t timeout_ms);
// Try to receive specific packet
uint8_t* stream_common_try_receive_packet(stream_common_t* sc, uint32_t timeout_ms,
                                          size_t packet_length, size_t match_start_byte,
                                          const uint8_t* match_bytes, size_t match_len);
// Wait for specific packet
int stream_common_expect(stream_common_t* sc, size_t expected_len, 
                         const uint8_t* expected_prefix, size_t prefix_len,
                         uint8_t* out_buf, size_t out_buf_size);
// Protocol packets
int stream_common_send_pkt3(stream_common_t* sc);
int stream_common_wait_for_pkt4_answer(stream_common_t* sc);
int stream_common_send_pkt6(stream_common_t* sc);
int stream_common_wait_for_pkt6_answer(stream_common_t* sc);
// Retransmit requests
int stream_common_send_retransmit_request(stream_common_t* sc, uint16_t seq_num);
int stream_common_send_retransmit_request_for_ranges(stream_common_t* sc, 
                                                     const seq_num_range_t* ranges,
                                                     size_t range_count);
int stream_common_request_retransmit(stream_common_t* sc, seq_num_range_t range);
// Disconnect
int stream_common_send_disconnect(stream_common_t* sc);
// Helper to get diff between sequence numbers (wrapping)
uint16_t seq_num_range_get_diff(seq_num_range_t range, uint16_t wrap_at);
#endif // KAPPANHANG_STREAM_COMMON_H
// Read queue operations
int stream_common_read_queue_get(stream_common_t* sc, uint8_t* buffer, 
                                  size_t max_len, size_t* out_len, uint32_t timeout_ms);
