#include "stream_common.h"
#include "pkt0.h"
#include "pkt7.h"
#include "log.h"
#include "args.h"
#include "netstat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <time.h>

#define EXPECT_TIMEOUT_MS 1000
#define MAX_RETRANSMIT_REQUEST_PACKET_COUNT 10
#define READ_QUEUE_SIZE 64

// External - implemented in pkt7.c (stub for now)
extern bool pkt7_is_pkt7(const uint8_t* data, size_t len);
extern int pkt7_handle(pkt7_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len);

// Helper: Get difference between sequence numbers (with wrapping)
uint16_t seq_num_range_get_diff(seq_num_range_t range, uint16_t wrap_at) {
    if (range.start <= range.end) {
        return range.end - range.start;
    }
    // Wrapped
    return (wrap_at - range.start) + range.end + 1;
}

// Send data
int stream_common_send(stream_common_t* sc, const uint8_t* data, size_t len) {
    if (!sc || !data || !sc->connected) {
        return -1;
    }
    
    ssize_t sent = send(sc->sock_fd, data, len, 0);
    
    if (sent < 0) {
        log_error("%s: send error: %s", sc->name, strerror(errno));
        return -1;
    }
    
    if ((size_t)sent != len) {
        log_error("%s: partial send (%zd/%zu bytes)", sc->name, sent, len);
        return -1;
    }
    
    // Update network stats
    netstat_add_tx_bytes(len);
    
    return 0;
}

// Read from socket
static int stream_common_read_packet(stream_common_t* sc, uint8_t* buf, size_t buf_size, size_t* out_len) {
    ssize_t n = recv(sc->sock_fd, buf, buf_size, 0);
    
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN) {
            return 0;  // Try again
        }
        return -1;
    } else if (n == 0) {
        return -1;  // Connection closed
    }
    
    *out_len = (size_t)n;
    netstat_add_rx_bytes(n);
    
    return 1;  // Got data
}

// Add packet to read queue
static void stream_common_enqueue(stream_common_t* sc, const uint8_t* data, size_t len) {
    pthread_mutex_lock(&sc->read_mutex);
    
    // Check if queue is full
    size_t next = (sc->read_queue_tail + 1) % sc->read_queue_capacity;
    if (next == sc->read_queue_head) {
        log_error("%s: read queue overflow, dropping packet", sc->name);
        pthread_mutex_unlock(&sc->read_mutex);
        return;
    }
    
    // Allocate and copy data
    sc->read_queue[sc->read_queue_tail] = malloc(len);
    if (!sc->read_queue[sc->read_queue_tail]) {
        pthread_mutex_unlock(&sc->read_mutex);
        return;
    }
    
    memcpy(sc->read_queue[sc->read_queue_tail], data, len);
    sc->read_queue_lens[sc->read_queue_tail] = len;
    sc->read_queue_tail = next;
    
    // Signal waiting threads
    pthread_cond_signal(&sc->read_queue_cond);
    
    pthread_mutex_unlock(&sc->read_mutex);
}

// Read thread function
static void* stream_common_reader(void* arg) {
    stream_common_t* sc = (stream_common_t*)arg;
    uint8_t buf[1500];
    size_t len;
    
    while (!sc->reader_close_needed) {
        int result = stream_common_read_packet(sc, buf, sizeof(buf), &len);
        
        if (result < 0) {
            if (!sc->reader_close_needed) {
                log_error("%s: read error: %s", sc->name, strerror(errno));
            }
            break;
        } else if (result == 0) {
            usleep(1000);  // 1ms
            continue;
        }
        
        // Check if this is pkt7 or pkt0
        if (pkt7_is_pkt7(buf, len)) {
            if (sc->pkt7 && pkt7_handle(sc->pkt7, sc, buf, len) != 0) {
                log_error("%s: pkt7 handle error", sc->name);
            }
            continue;  // Don't pass pkt7 downstream
        }
        
        if (pkt0_is_pkt0(buf, len)) {
            if (sc->pkt0 && pkt0_handle(sc->pkt0, sc, buf, len) != 0) {
                log_error("%s: pkt0 handle error", sc->name);
            }
            // pkt0 continues downstream
        }
        
        // Call read callback if set
        if (sc->read_callback) {
            sc->read_callback(sc->read_callback_user_data, buf, len);
        }
        
        // Also enqueue for expect() calls
        stream_common_enqueue(sc, buf, len);
    }
    
    return NULL;
}

// Dequeue packet (with timeout)
static uint8_t* stream_common_dequeue(stream_common_t* sc, size_t* out_len, uint32_t timeout_ms) {
    pthread_mutex_lock(&sc->read_mutex);
    
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    
    // Wait for data or timeout
    while (sc->read_queue_head == sc->read_queue_tail && !sc->reader_close_needed) {
        int result = pthread_cond_timedwait(&sc->read_queue_cond, &sc->read_mutex, &ts);
        if (result == ETIMEDOUT) {
            pthread_mutex_unlock(&sc->read_mutex);
            return NULL;
        }
    }
    
    if (sc->reader_close_needed) {
        pthread_mutex_unlock(&sc->read_mutex);
        return NULL;
    }
    
    // Dequeue
    uint8_t* data = sc->read_queue[sc->read_queue_head];
    *out_len = sc->read_queue_lens[sc->read_queue_head];
    sc->read_queue_head = (sc->read_queue_head + 1) % sc->read_queue_capacity;
    
    pthread_mutex_unlock(&sc->read_mutex);
    
    return data;
}

// Try to receive specific packet
uint8_t* stream_common_try_receive_packet(stream_common_t* sc, uint32_t timeout_ms,
                                          size_t packet_length, size_t match_start_byte,
                                          const uint8_t* match_bytes, size_t match_len) {
    time_t start = time(NULL);
    
    while ((time(NULL) - start) * 1000 < timeout_ms) {
        size_t len;
        uint8_t* data = stream_common_dequeue(sc, &len, timeout_ms);
        
        if (!data) {
            return NULL;  // Timeout
        }
        
        // Check if this matches
        if (len == packet_length && 
            memcmp(data + match_start_byte, match_bytes, match_len) == 0) {
            return data;  // Match! Caller must free
        }
        
        // Didn't match, re-enqueue
        stream_common_enqueue(sc, data, len);
        free(data);
    }
    
    return NULL;
}

// Wait for specific packet
int stream_common_expect(stream_common_t* sc, size_t expected_len, 
                         const uint8_t* expected_prefix, size_t prefix_len,
                         uint8_t* out_buf, size_t out_buf_size) {
    uint8_t* data = stream_common_try_receive_packet(sc, EXPECT_TIMEOUT_MS, expected_len, 
                                                     0, expected_prefix, prefix_len);
    
    if (!data) {
        log_error("%s: expect timeout - server did not answer", sc->name);
        return -1;
    }
    
    // Copy to output buffer
    size_t copy_len = expected_len < out_buf_size ? expected_len : out_buf_size;
    memcpy(out_buf, data, copy_len);
    
    // Extract remote SID if this looks like a connection packet
    if (expected_len >= 16) {
        sc->remote_sid = ((uint32_t)data[8] << 24) | 
                        ((uint32_t)data[9] << 16) | 
                        ((uint32_t)data[10] << 8) | 
                        data[11];
        sc->got_remote_sid = true;
    }
    
    free(data);
    return 0;
}

// Send pkt3 (connection init)
int stream_common_send_pkt3(stream_common_t* sc) {
    uint8_t pkt[16] = {
        0x10, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
        (sc->local_sid >> 24) & 0xff, (sc->local_sid >> 16) & 0xff,
        (sc->local_sid >> 8) & 0xff, sc->local_sid & 0xff,
        (sc->remote_sid >> 24) & 0xff, (sc->remote_sid >> 16) & 0xff,
        (sc->remote_sid >> 8) & 0xff, sc->remote_sid & 0xff
    };
    
    // Send twice for reliability
    if (stream_common_send(sc, pkt, sizeof(pkt)) != 0) return -1;
    if (stream_common_send(sc, pkt, sizeof(pkt)) != 0) return -1;
    
    return 0;
}

// Wait for pkt4 answer (connection response)
int stream_common_wait_for_pkt4_answer(stream_common_t* sc) {
    log_debug("%s: expecting pkt4 answer", sc->name);
    
    uint8_t buf[16];
    uint8_t expected[] = {0x10, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00};
    
    if (stream_common_expect(sc, 16, expected, 8, buf, sizeof(buf)) != 0) {
        return -1;
    }
    
    return 0;
}

// Send pkt6 (ready)
int stream_common_send_pkt6(stream_common_t* sc) {
    uint8_t pkt[16] = {
        0x10, 0x00, 0x00, 0x00, 0x06, 0x00, 0x01, 0x00,
        (sc->local_sid >> 24) & 0xff, (sc->local_sid >> 16) & 0xff,
        (sc->local_sid >> 8) & 0xff, sc->local_sid & 0xff,
        (sc->remote_sid >> 24) & 0xff, (sc->remote_sid >> 16) & 0xff,
        (sc->remote_sid >> 8) & 0xff, sc->remote_sid & 0xff
    };
    
    // Send twice
    if (stream_common_send(sc, pkt, sizeof(pkt)) != 0) return -1;
    if (stream_common_send(sc, pkt, sizeof(pkt)) != 0) return -1;
    
    return 0;
}

// Wait for pkt6 answer
int stream_common_wait_for_pkt6_answer(stream_common_t* sc) {
    log_debug("%s: expecting pkt6 answer", sc->name);
    
    uint8_t buf[16];
    uint8_t expected[] = {0x10, 0x00, 0x00, 0x00, 0x06, 0x00, 0x01, 0x00};
    
    return stream_common_expect(sc, 16, expected, 8, buf, sizeof(buf));
}

// Send retransmit request for single packet
int stream_common_send_retransmit_request(stream_common_t* sc, uint16_t seq_num) {
    uint8_t pkt[16] = {
        0x10, 0x00, 0x00, 0x00, 0x01, 0x00,
        seq_num & 0xff, (seq_num >> 8) & 0xff,
        (sc->local_sid >> 24) & 0xff, (sc->local_sid >> 16) & 0xff,
        (sc->local_sid >> 8) & 0xff, sc->local_sid & 0xff,
        (sc->remote_sid >> 24) & 0xff, (sc->remote_sid >> 16) & 0xff,
        (sc->remote_sid >> 8) & 0xff, sc->remote_sid & 0xff
    };
    
    if (stream_common_send(sc, pkt, sizeof(pkt)) != 0) return -1;
    if (stream_common_send(sc, pkt, sizeof(pkt)) != 0) return -1;
    
    return 0;
}

// Send retransmit request for ranges
int stream_common_send_retransmit_request_for_ranges(stream_common_t* sc, 
                                                     const seq_num_range_t* ranges,
                                                     size_t range_count) {
    size_t pkt_len = 16 + (range_count * 4);
    uint8_t* pkt = malloc(pkt_len);
    if (!pkt) return -1;
    
    // Header
    pkt[0] = 0x18;
    memset(&pkt[1], 0, 7);
    pkt[4] = 0x01;
    
    // SIDs
    pkt[8] = (sc->local_sid >> 24) & 0xff;
    pkt[9] = (sc->local_sid >> 16) & 0xff;
    pkt[10] = (sc->local_sid >> 8) & 0xff;
    pkt[11] = sc->local_sid & 0xff;
    pkt[12] = (sc->remote_sid >> 24) & 0xff;
    pkt[13] = (sc->remote_sid >> 16) & 0xff;
    pkt[14] = (sc->remote_sid >> 8) & 0xff;
    pkt[15] = sc->remote_sid & 0xff;
    
    // Ranges
    for (size_t i = 0; i < range_count; i++) {
        size_t offset = 16 + (i * 4);
        pkt[offset] = ranges[i].start & 0xff;
        pkt[offset + 1] = (ranges[i].start >> 8) & 0xff;
        pkt[offset + 2] = ranges[i].end & 0xff;
        pkt[offset + 3] = (ranges[i].end >> 8) & 0xff;
    }
    
    int result = 0;
    if (stream_common_send(sc, pkt, pkt_len) != 0) result = -1;
    if (result == 0 && stream_common_send(sc, pkt, pkt_len) != 0) result = -1;
    
    free(pkt);
    return result;
}

// Request retransmit for a range
int stream_common_request_retransmit(stream_common_t* sc, seq_num_range_t range) {
    uint16_t diff = seq_num_range_get_diff(range, 0xffff);
    
    if (diff > MAX_RETRANSMIT_REQUEST_PACKET_COUNT) {
        log_error("%s: retransmit range too large", sc->name);
        return -1;
    }
    
    if (diff == 0) {
        log_debug("%s: requesting pkt #%u retransmit", sc->name, range.start);
        netstat_add_retransmit();
        return stream_common_send_retransmit_request(sc, range.start);
    } else {
        log_debug("%s: requesting pkt #%u-#%u retransmit", sc->name, range.start, range.end);
        for (uint16_t i = 0; i <= diff; i++) {
            netstat_add_retransmit();
        }
        return stream_common_send_retransmit_request_for_ranges(sc, &range, 1);
    }
}

// Send disconnect
int stream_common_send_disconnect(stream_common_t* sc) {
    log_print("%s: disconnecting", sc->name);
    
    uint8_t pkt[16] = {
        0x10, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00,
        (sc->local_sid >> 24) & 0xff, (sc->local_sid >> 16) & 0xff,
        (sc->local_sid >> 8) & 0xff, sc->local_sid & 0xff,
        (sc->remote_sid >> 24) & 0xff, (sc->remote_sid >> 16) & 0xff,
        (sc->remote_sid >> 8) & 0xff, sc->remote_sid & 0xff
    };
    
    stream_common_send(sc, pkt, sizeof(pkt));
    stream_common_send(sc, pkt, sizeof(pkt));
    
    return 0;
}

// Initialize stream common
int stream_common_init(stream_common_t* sc, const char* name, int port) {
    if (!sc || !name) {
        return -1;
    }
    
    memset(sc, 0, sizeof(stream_common_t));
    
    sc->name = strdup(name);
    sc->port = port;
    sc->sock_fd = -1;
    sc->connected = false;
    sc->got_remote_sid = false;
    sc->reader_close_needed = false;
    
    // Generate random local SID
    sc->local_sid = rand() | (rand() << 16);
    
    // Initialize pkt0
    sc->pkt0 = calloc(1, sizeof(pkt0_t));
    if (!sc->pkt0) {
        free(sc->name);
        return -1;
    }
    
    // Initialize read queue
    sc->read_queue_capacity = READ_QUEUE_SIZE;
    sc->read_queue = calloc(READ_QUEUE_SIZE, sizeof(uint8_t*));
    sc->read_queue_lens = calloc(READ_QUEUE_SIZE, sizeof(size_t));
    if (!sc->read_queue || !sc->read_queue_lens) {
        free(sc->name);
        free(sc->read_queue);
        free(sc->read_queue_lens);
        return -1;
    }
    
    pthread_mutex_init(&sc->read_mutex, NULL);
    pthread_cond_init(&sc->read_queue_cond, NULL);
    
    // Allocate and initialize pkt0
    sc->pkt0 = calloc(1, sizeof(pkt0_t));
    if (sc->pkt0) {
        pkt0_init(sc->pkt0, sc);
    
    // Allocate and initialize pkt7
    sc->pkt7 = calloc(1, sizeof(pkt7_t));
    if (sc->pkt7) {
        pkt7_init(sc->pkt7);
    }
    }
    
    return 0;
}

// Start the stream (connect + handshake)
int stream_common_start(stream_common_t* sc) {
    if (!sc) {
        return -1;
    }
    
    // Resolve hostname
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", sc->port);
    
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    
    int err = getaddrinfo(args_connect_address, port_str, &hints, &res);
    if (err != 0) {
        log_error("%s: failed to resolve %s: %s", sc->name, args_connect_address, gai_strerror(err));
        return -1;
    }
    
    // Create socket
    sc->sock_fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sc->sock_fd < 0) {
        log_error("%s: failed to create socket: %s", sc->name, strerror(errno));
        freeaddrinfo(res);
        return -1;
    }
    
    // Connect (for UDP, just sets default destination)
    if (connect(sc->sock_fd, res->ai_addr, res->ai_addrlen) < 0) {
        log_error("%s: failed to connect: %s", sc->name, strerror(errno));
        close(sc->sock_fd);
        sc->sock_fd = -1;
        freeaddrinfo(res);
        return -1;
    }
    
    memcpy(&sc->server_addr, res->ai_addr, sizeof(sc->server_addr));
    freeaddrinfo(res);
    
    // Get local address to construct SID
    struct sockaddr_in local_addr;
    socklen_t addr_len = sizeof(local_addr);
    if (getsockname(sc->sock_fd, (struct sockaddr*)&local_addr, &addr_len) == 0) {
        // SID = IP (last 4 bytes) << 16 | port
        uint32_t ip = ntohl(local_addr.sin_addr.s_addr);
        uint16_t port = ntohs(local_addr.sin_port);
        sc->local_sid = (ip << 16) | port;
    }
    
    sc->connected = true;
    log_print("%s: connecting to %s:%d", sc->name, args_connect_address, sc->port);
    
    // Start read thread
    sc->read_thread_running = true;
    if (pthread_create(&sc->read_thread, NULL, stream_common_reader, sc) != 0) {
        log_error("%s: failed to create read thread", sc->name);
        close(sc->sock_fd);
        sc->sock_fd = -1;
        sc->connected = false;
        return -1;
    }
    
    // Do connection handshake
    if (stream_common_send_pkt3(sc) != 0) return -1;
    if (stream_common_wait_for_pkt4_answer(sc) != 0) return -1;
    if (stream_common_send_pkt6(sc) != 0) return -1;
    if (stream_common_wait_for_pkt6_answer(sc) != 0) return -1;
    
    // Initialize pkt0 now that we have remote_sid
    pkt0_init(sc->pkt0, sc);
    
    // Start periodic pkt0 sending
    pkt0_start_periodic_send(sc->pkt0, sc);
    
    log_debug("%s: connection handshake complete", sc->name);
    
    return 0;
}

// Deinitialize stream common
void stream_common_deinit(stream_common_t* sc) {
    if (!sc) {
        return;
    }
    
    // Stop pkt handlers
    if (sc->pkt0) {
        pkt0_stop_periodic_send(sc->pkt0);
        pkt0_stop_periodic_send(sc->pkt0);
        tx_seq_buf_deinit(&sc->pkt0->tx_seq_buf);
        pthread_mutex_destroy(&sc->pkt0->mutex);
        pthread_cond_destroy(&sc->pkt0->cond);
        free(sc->pkt0);
        sc->pkt0 = NULL;
        free(sc->pkt0);
        sc->pkt0 = NULL;
    }
    if (sc->pkt7) {
        pkt7_stop_periodic_send(sc->pkt7);
        pthread_mutex_destroy(&sc->pkt7->mutex);
        pthread_cond_destroy(&sc->pkt7->cond);
        free(sc->pkt7);
        sc->pkt7 = NULL;
    }
    
    // Send disconnect
    if (sc->got_remote_sid && sc->connected) {
        stream_common_send_disconnect(sc);
    }
    
    // Stop read thread
    if (sc->read_thread_running) {
        sc->reader_close_needed = true;
        pthread_cond_broadcast(&sc->read_queue_cond);
        pthread_join(sc->read_thread, NULL);
        sc->read_thread_running = false;
    }
    
    // Close socket
    if (sc->sock_fd >= 0) {
        close(sc->sock_fd);
        sc->sock_fd = -1;
    }
    
    // Free queue
    if (sc->read_queue) {
        for (size_t i = 0; i < sc->read_queue_capacity; i++) {
            if (sc->read_queue[i]) {
                free(sc->read_queue[i]);
            }
        }
        free(sc->read_queue);
    }
    if (sc->read_queue_lens) {
        free(sc->read_queue_lens);
    }
    
    // Free name
    if (sc->name) {
        free(sc->name);
        sc->name = NULL;
    }
}
// Get packet from read queue with timeout
int stream_common_read_queue_get(stream_common_t* sc, uint8_t* buffer, 
                                  size_t max_len, size_t* out_len, uint32_t timeout_ms) {
    (void)timeout_ms;  // TODO: implement timeout properly
    
    pthread_mutex_lock(&sc->read_mutex);
    
    // Check if queue is empty
    if (sc->read_queue_head == sc->read_queue_tail) {
        pthread_mutex_unlock(&sc->read_mutex);
        return -1;  // No data
    }
    
    // Get packet from head
    size_t len = sc->read_queue_lens[sc->read_queue_head];
    
    if (len > max_len) {
        pthread_mutex_unlock(&sc->read_mutex);
        return -1;  // Buffer too small
    }
    
    // Copy data
    memcpy(buffer, sc->read_queue[sc->read_queue_head], len);
    *out_len = len;
    
    // Free the packet
    free(sc->read_queue[sc->read_queue_head]);
    sc->read_queue[sc->read_queue_head] = NULL;
    
    // Advance head
    sc->read_queue_head = (sc->read_queue_head + 1) % sc->read_queue_capacity;
    
    pthread_mutex_unlock(&sc->read_mutex);
    
    return 0;
}
