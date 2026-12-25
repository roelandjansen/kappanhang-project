#include "stream_common.h"
#include "pkt0.h"
#include "pkt7.h"
#include "log.h"
#include "args.h"
#include "netstat.h"
#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <time.h>

//
// Stream common - RS-BA1 UDP stream infrastructure
//
// Provides common UDP stream functionality for control, audio, and serial streams.
// Handles session setup, packet routing, retransmit requests, and connection lifecycle.
//
// Key responsibilities:
// - UDP socket creation and connection
// - Session ID (SID) negotiation
// - Packet routing (pkt0, pkt7, data packets)
// - Retransmit request management
// - Read queue for packet buffering
// - Background reader thread
//
// Stream types:
// - Control: CI-V commands, radio state queries, keepalive
// - Audio: RX audio data (and TX audio - not implemented)
// - Serial: Virtual serial port for CAT control
//
// Session establishment:
// 1. Connect UDP socket to remote host:port
// 2. Send connection request (0x03 packet)
// 3. Receive connection reply with remote_sid
// 4. Generate local_sid (random)
// 5. Send tracking packet to confirm
// 6. Start pkt0 (keepalive) and pkt7 (ping) threads
//
// Packet routing:
// - pkt0 (type 0x10/0x18): Handled by pkt0 module (keepalive/retransmit)
// - pkt7 (21 bytes, type 0x07): Handled by pkt7 module (ping/pong)
// - Data packets: Forwarded to stream-specific handler
//
// Retransmit requests:
// - Triggered by sequence gaps in data
// - Max 10 ranges per request
// - Format: 0x18 packet with range list
//
// Read queue:
// - Size: 64 entries
// - Circular buffer for received packets
// - Protected by mutex
// - Reader thread fills, expect/wait functions drain
//
// Thread safety:
// - Mutex protects queue and connection state
// - Condition variable for blocking waits
// - Reader thread runs until close requested
//

//
// Configuration constants
//

#define EXPECT_TIMEOUT_MS                   1000  // Timeout for expect calls
#define MAX_RETRANSMIT_REQUEST_PACKET_COUNT 100   // Max packets per retransmit request
#define READ_QUEUE_SIZE                     64    // Packet queue size
#define SOCK_READ_TIMEOUT_MS                200   // recv() timeout (allows close checks)

//
// Forward declarations (pkt7 functions)
//

extern bool pkt7_is_pkt7(const uint8_t* data, size_t len);
extern int  pkt7_handle(pkt7_t* pkt, stream_common_t* sc, const uint8_t* data, size_t len);

//
// Get difference in sequence number range (handles wraparound)
//
// Example: range (10, 15) with wrap_at=0xFFFF → diff = 5
//          range (0xFFFE, 2) with wrap_at=0xFFFF → diff = 4 (wraparound)
//

uint16_t seq_num_range_get_diff(seq_num_range_t range, uint16_t wrap_at) {
	if (range.start <= range.end) return range.end - range.start;
	// Wraparound case
	return (wrap_at - range.start) + range.end + 1;
}

//
// Send raw packet (bypass pkt0 tracking)
//
// Used for pkt0/pkt7 packets that manage their own sequence numbers.
//

int stream_common_send_raw(stream_common_t* sc, const uint8_t* data, size_t len) {
	if (!sc || !data || !sc->connected) return -1;

	ssize_t sent = send(sc->sock_fd, data, len, 0);
	if (sent < 0) {
		if (errno == EBADF || errno == ENOTCONN || errno == EPIPE)
			return -1;  // Connection closed
		log_error("%s: send error: %s", sc->name, strerror(errno));
		return -1;
	}

	if ((size_t)sent != len) {
		log_error("%s: partial send (%zd/%zu bytes)", sc->name, sent, len);
		return -1;
	}

	netstat_add_tx_bytes(len);
	return 0;
}

//
// Send tracked packet (via pkt0)
//
// Adds outer sequence number, stores in retransmit buffer.
// Falls back to raw send if pkt0 not running.
//

int stream_common_send(stream_common_t* sc, const uint8_t* data, size_t len) {
	if (!sc || !data || !sc->connected) return -1;

	// Use pkt0 tracking if available
	if (sc->pkt0 && sc->pkt0->thread_running) {
		uint8_t* buf = malloc(len);
		if (!buf) return -1;
		memcpy(buf, data, len);
		int result = pkt0_send_tracked_packet(sc->pkt0, sc, buf, len);
		free(buf);
		return result;
	}

	// Fallback to raw send
	return stream_common_send_raw(sc, data, len);
}

//
// Read packet from UDP socket
//
// Returns:
//   1: Packet received (length in *out_len)
//   0: Timeout (EAGAIN/EWOULDBLOCK)
//  -1: Error or connection closed
//

static int stream_common_read_packet(stream_common_t* sc, uint8_t* buf,
                                      size_t buf_size, size_t* out_len) {
	ssize_t n = recv(sc->sock_fd, buf, buf_size, 0);

	if (n < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
			return 0;  // Timeout, try again
		if (errno == EBADF || errno == ENOTCONN)
			return -1;  // Connection closed
		if (!sc->reader_close_needed)
			log_error("%s: recv error: %s", sc->name, strerror(errno));
		return -1;
	} else if (n == 0) {
		return 0;  // Empty datagram: UDP has no "connection closed"
	}

	*out_len = (size_t)n;
	netstat_add_rx_bytes(n);
	netstat_add_rx_packet();
	return 1;
}

//
// Enqueue packet in read queue
//
// Circular buffer behavior: oldest entry dropped if full.
//

static void stream_common_enqueue(stream_common_t* sc, const uint8_t* data, size_t len) {
    pthread_mutex_lock(&sc->read_mutex);
    size_t next = (sc->read_queue_tail + 1) % sc->read_queue_capacity;
    if (next == sc->read_queue_head) {
        log_error("%s: read queue overflow, dropping packet", sc->name);
        pthread_mutex_unlock(&sc->read_mutex);
        return;
    }
    sc->read_queue[sc->read_queue_tail] = malloc(len);
    if (!sc->read_queue[sc->read_queue_tail]) {
        pthread_mutex_unlock(&sc->read_mutex);
        return;
    }
    memcpy(sc->read_queue[sc->read_queue_tail], data, len);
    sc->read_queue_lens[sc->read_queue_tail] = len;
    sc->read_queue_tail = next;
    pthread_cond_signal(&sc->read_queue_cond);
    pthread_mutex_unlock(&sc->read_mutex);
}

static void* stream_common_reader(void* arg) {
    stream_common_t* sc = (stream_common_t*)arg;
    uint8_t buf[1500];
    size_t len;
    while (!sc->reader_close_needed) {
        int result = stream_common_read_packet(sc, buf, sizeof(buf), &len);
        if (result < 0)
            break;
        if (result == 0)
            continue;
        if (pkt7_is_pkt7(buf, len)) {
            if (sc->pkt7 && pkt7_handle(sc->pkt7, sc, buf, len) != 0)
                log_error("%s: pkt7 handle error", sc->name);
            continue;
        }
        if (pkt0_is_pkt0(buf, len)) {
            if (sc->pkt0 && pkt0_handle(sc->pkt0, sc, buf, len) != 0)
                log_error("%s: pkt0 handle error", sc->name);
            continue;
        }
        if (len >= 6)
            log_debug("%s: got packet len=%zu bytes=%02x%02x%02x%02x%02x%02x",
              sc->name, len, buf[0], buf[1], buf[2], buf[3], buf[4], buf[5]);
        pthread_mutex_lock(&sc->read_mutex);
        stream_read_callback_t callback = sc->read_callback;
        void* user_data = sc->read_callback_user_data;
        pthread_mutex_unlock(&sc->read_mutex);
        if (callback) {
            callback(user_data, buf, len);
        } else {
            stream_common_enqueue(sc, buf, len);
        }
    }
    pthread_mutex_lock(&sc->read_mutex);
    pthread_cond_broadcast(&sc->read_queue_cond);
    pthread_mutex_unlock(&sc->read_mutex);
    log_debug("%s: reader thread exiting", sc->name);
    return NULL;
}

//
// Take the first queued packet that matches, waiting up to timeout_ms
//
// Packets that do not match stay queued, in their order. Returns NULL on
// timeout or close; the caller frees the packet.
//

uint8_t* stream_common_try_receive_packet(stream_common_t* sc, uint32_t timeout_ms,
                                           size_t packet_length,
                                           size_t match_start_byte,
                                           const uint8_t* match_bytes,
                                           size_t match_len) {
    if (match_start_byte + match_len > packet_length) return NULL;

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }

    uint8_t* found = NULL;
    size_t cap = sc->read_queue_capacity;

    pthread_mutex_lock(&sc->read_mutex);
    while (!found && !sc->reader_close_needed) {
        size_t i = sc->read_queue_head;
        while (i != sc->read_queue_tail) {
            if (sc->read_queue_lens[i] == packet_length &&
                memcmp(sc->read_queue[i] + match_start_byte, match_bytes, match_len) == 0)
                break;
            i = (i + 1) % cap;
        }
        if (i != sc->read_queue_tail) {
            found = sc->read_queue[i];
            // Close the gap: move the later packets up by one
            for (size_t next = (i + 1) % cap; next != sc->read_queue_tail;
                 i = next, next = (next + 1) % cap) {
                sc->read_queue[i]      = sc->read_queue[next];
                sc->read_queue_lens[i] = sc->read_queue_lens[next];
            }
            sc->read_queue[i] = NULL;
            sc->read_queue_tail = i;
            break;
        }
        if (pthread_cond_timedwait(&sc->read_queue_cond, &sc->read_mutex, &ts) == ETIMEDOUT)
            break;
    }
    pthread_mutex_unlock(&sc->read_mutex);
    return found;
}

int stream_common_expect(stream_common_t* sc, size_t expected_len,
                          const uint8_t* expected_prefix, size_t prefix_len,
                          uint8_t* out_buf, size_t out_buf_size) {
    uint8_t* data = stream_common_try_receive_packet(sc, EXPECT_TIMEOUT_MS,
                                                      expected_len, 0,
                                                      expected_prefix, prefix_len);
    log_debug("%s: expect got data=%p", sc->name, (void*)data);
    if (!data) {
        log_error("%s: expect timeout - server did not answer", sc->name);
        return -1;
    }
    size_t copy_len = expected_len < out_buf_size ? expected_len : out_buf_size;
    memcpy(out_buf, data, copy_len);
    if (expected_len >= 16) {
        sc->remote_sid = ((uint32_t)data[8] << 24) | ((uint32_t)data[9] << 16) |
                         ((uint32_t)data[10] << 8) | data[11];
        sc->got_remote_sid = true;
    }
    free(data);
    return 0;
}

int stream_common_send_pkt3(stream_common_t* sc) {
    uint8_t pkt[16] = {
        0x10,0x00,0x00,0x00,0x03,0x00,0x00,0x00,
        (sc->local_sid>>24)&0xff,(sc->local_sid>>16)&0xff,
        (sc->local_sid>>8)&0xff,sc->local_sid&0xff,
        (sc->remote_sid>>24)&0xff,(sc->remote_sid>>16)&0xff,
        (sc->remote_sid>>8)&0xff,sc->remote_sid&0xff
    };
    if (stream_common_send_raw(sc, pkt, sizeof(pkt)) != 0) return -1;
    if (stream_common_send_raw(sc, pkt, sizeof(pkt)) != 0) return -1;
    return 0;
}

int stream_common_wait_for_pkt4_answer(stream_common_t* sc) {
    log_debug("%s: expecting pkt4 answer", sc->name);
    uint8_t buf[16], expected[] = {0x10,0x00,0x00,0x00,0x04,0x00,0x00,0x00};
    return stream_common_expect(sc, 16, expected, 8, buf, sizeof(buf));
}

int stream_common_send_pkt6(stream_common_t* sc) {
    uint8_t pkt[16] = {
        0x10,0x00,0x00,0x00,0x06,0x00,0x01,0x00,
        (sc->local_sid>>24)&0xff,(sc->local_sid>>16)&0xff,
        (sc->local_sid>>8)&0xff,sc->local_sid&0xff,
        (sc->remote_sid>>24)&0xff,(sc->remote_sid>>16)&0xff,
        (sc->remote_sid>>8)&0xff,sc->remote_sid&0xff
    };
    if (stream_common_send_raw(sc, pkt, sizeof(pkt)) != 0) return -1;
    if (stream_common_send_raw(sc, pkt, sizeof(pkt)) != 0) return -1;
    return 0;
}

int stream_common_wait_for_pkt6_answer(stream_common_t* sc) {
    log_debug("%s: expecting pkt6 answer", sc->name);
    uint8_t buf[16], expected[] = {0x10,0x00,0x00,0x00,0x06,0x00,0x01,0x00};
    return stream_common_expect(sc, 16, expected, 8, buf, sizeof(buf));
}

int stream_common_send_retransmit_request(stream_common_t* sc, uint16_t seq_num) {
    uint8_t pkt[16] = {
        0x10,0x00,0x00,0x00,0x01,0x00,seq_num&0xff,(seq_num>>8)&0xff,
        (sc->local_sid>>24)&0xff,(sc->local_sid>>16)&0xff,
        (sc->local_sid>>8)&0xff,sc->local_sid&0xff,
        (sc->remote_sid>>24)&0xff,(sc->remote_sid>>16)&0xff,
        (sc->remote_sid>>8)&0xff,sc->remote_sid&0xff
    };
    if (stream_common_send_raw(sc, pkt, sizeof(pkt)) != 0) return -1;
    if (stream_common_send_raw(sc, pkt, sizeof(pkt)) != 0) return -1;
    return 0;
}

int stream_common_send_retransmit_request_for_ranges(stream_common_t* sc,
                                                      const seq_num_range_t* ranges,
                                                      size_t range_count) {
    size_t pkt_len = 16 + (range_count * 4);
    uint8_t* pkt = malloc(pkt_len);
    if (!pkt) return -1;
    pkt[0] = 0x18; memset(&pkt[1], 0, 7); pkt[4] = 0x01;
    pkt[8]  = (sc->local_sid>>24)&0xff; pkt[9]  = (sc->local_sid>>16)&0xff;
    pkt[10] = (sc->local_sid>>8)&0xff;  pkt[11] = sc->local_sid&0xff;
    pkt[12] = (sc->remote_sid>>24)&0xff; pkt[13] = (sc->remote_sid>>16)&0xff;
    pkt[14] = (sc->remote_sid>>8)&0xff;  pkt[15] = sc->remote_sid&0xff;
    for (size_t i = 0; i < range_count; i++) {
        size_t o = 16 + (i * 4);
        pkt[o]   = ranges[i].start & 0xff; pkt[o+1] = (ranges[i].start >> 8) & 0xff;
        pkt[o+2] = ranges[i].end   & 0xff; pkt[o+3] = (ranges[i].end   >> 8) & 0xff;
    }
    int result = 0;
    if (stream_common_send_raw(sc, pkt, pkt_len) != 0) result = -1;
    if (result == 0 && stream_common_send_raw(sc, pkt, pkt_len) != 0) result = -1;
    free(pkt);
    return result;
}

int stream_common_request_retransmit(stream_common_t* sc, seq_num_range_t range) {
    uint16_t diff = seq_num_range_get_diff(range, 0xffff);
    if (diff > MAX_RETRANSMIT_REQUEST_PACKET_COUNT) {
        log_error("%s: retransmit range too large", sc->name);
        return -1;
    }
    if (diff == 0) {
        log_debug("%s: requesting pkt #%u retransmit", sc->name, range.start);
        netstat_add_retransmit();
        netstat_add_lost_packet();
        return stream_common_send_retransmit_request(sc, range.start);
    } else {
        log_debug("%s: requesting pkt #%u-#%u retransmit", sc->name, range.start, range.end);
        for (uint16_t i = 0; i <= diff; i++) {
            netstat_add_retransmit();
            netstat_add_lost_packet();
        }
        return stream_common_send_retransmit_request_for_ranges(sc, &range, 1);
    }
}

int stream_common_send_disconnect(stream_common_t* sc) {
    log_print("%s: disconnecting", sc->name);
    uint8_t pkt[16] = {
        0x10,0x00,0x00,0x00,0x05,0x00,0x00,0x00,
        (sc->local_sid>>24)&0xff,(sc->local_sid>>16)&0xff,
        (sc->local_sid>>8)&0xff,sc->local_sid&0xff,
        (sc->remote_sid>>24)&0xff,(sc->remote_sid>>16)&0xff,
        (sc->remote_sid>>8)&0xff,sc->remote_sid&0xff
    };
    stream_common_send_raw(sc, pkt, sizeof(pkt));
    stream_common_send_raw(sc, pkt, sizeof(pkt));
    return 0;
}

int stream_common_init(stream_common_t* sc, const char* name, int port) {
    if (!sc || !name) return -1;
    memset(sc, 0, sizeof(stream_common_t));
    sc->name = strdup(name);
    sc->port = port;
    sc->sock_fd = -1;
    sc->local_sid = (uint32_t)rand() ^ ((uint32_t)rand() << 16);
    sc->read_queue_capacity = READ_QUEUE_SIZE;
    sc->read_queue = calloc(READ_QUEUE_SIZE, sizeof(uint8_t*));
    sc->read_queue_lens = calloc(READ_QUEUE_SIZE, sizeof(size_t));
    sc->pkt0 = calloc(1, sizeof(pkt0_t));
    sc->pkt7 = calloc(1, sizeof(pkt7_t));
    if (!sc->name || !sc->read_queue || !sc->read_queue_lens || !sc->pkt0 || !sc->pkt7) {
        free(sc->name);
        free(sc->read_queue);
        free(sc->read_queue_lens);
        free(sc->pkt0);
        free(sc->pkt7);
        memset(sc, 0, sizeof(stream_common_t));
        sc->sock_fd = -1;
        return -1;
    }
    pthread_mutex_init(&sc->read_mutex, NULL);
    pthread_cond_init(&sc->read_queue_cond, NULL);
    pkt0_init(sc->pkt0, sc);
    pkt7_init(sc->pkt7);
    return 0;
}

// Returns ERR_DNS if hostname resolution fails, ERR_GENERIC for other errors, 0 on success.
int stream_common_start(stream_common_t* sc) {
    if (!sc) return ERR_GENERIC;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", sc->port);
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    int err = getaddrinfo(args_connect_address, port_str, &hints, &res);
    if (err != 0) {
        log_error("%s: failed to resolve %s: %s", sc->name, args_connect_address, gai_strerror(err));
        return ERR_DNS;
    }
    sc->sock_fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sc->sock_fd < 0) {
        log_error("%s: failed to create socket: %s", sc->name, strerror(errno));
        freeaddrinfo(res);
        return ERR_GENERIC;
    }
    struct timeval tv = {
        .tv_sec  = SOCK_READ_TIMEOUT_MS / 1000,
        .tv_usec = (SOCK_READ_TIMEOUT_MS % 1000) * 1000
    };
    setsockopt(sc->sock_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sc->sock_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    // Increase receive buffer to prevent packet loss during stereo audio bursts
    // Default (~128KB) is too small for high-rate stereo streams
    int rcvbuf_size = 1024 * 1024;  // 1 MB
    setsockopt(sc->sock_fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf_size, sizeof(rcvbuf_size));

    if (connect(sc->sock_fd, res->ai_addr, res->ai_addrlen) < 0) {
        log_error("%s: failed to connect: %s", sc->name, strerror(errno));
        close(sc->sock_fd); sc->sock_fd = -1;
        freeaddrinfo(res);
        return ERR_GENERIC;
    }
    memcpy(&sc->server_addr, res->ai_addr, sizeof(sc->server_addr));
    freeaddrinfo(res);
    struct sockaddr_in local_addr;
    socklen_t addr_len = sizeof(local_addr);
    if (getsockname(sc->sock_fd, (struct sockaddr*)&local_addr, &addr_len) == 0)
        sc->local_sid = (ntohl(local_addr.sin_addr.s_addr) << 16) | ntohs(local_addr.sin_port);
    sc->connected = true;
    log_print("%s: connecting to %s:%d", sc->name, args_connect_address, sc->port);
    sc->read_thread_running = true;
    if (pthread_create(&sc->read_thread, NULL, stream_common_reader, sc) != 0) {
        log_error("%s: failed to create read thread", sc->name);
        close(sc->sock_fd); sc->sock_fd = -1;
        sc->connected = false;
        sc->read_thread_running = false;
        return ERR_GENERIC;
    }
    if (stream_common_send_pkt3(sc) != 0) return ERR_GENERIC;
    if (stream_common_wait_for_pkt4_answer(sc) != 0) return ERR_GENERIC;
    if (stream_common_send_pkt6(sc) != 0) return ERR_GENERIC;
    if (stream_common_wait_for_pkt6_answer(sc) != 0) return ERR_GENERIC;
    pkt0_start_periodic_send(sc->pkt0, sc);
    log_debug("%s: connection handshake complete", sc->name);
    return 0;
}

//
// Hand received packets to a callback instead of the read queue
//
// The reader thread is running already: it must see both values together.
//

void stream_common_set_read_callback(stream_common_t* sc,
                                      stream_read_callback_t callback, void* user_data) {
    pthread_mutex_lock(&sc->read_mutex);
    sc->read_callback = callback;
    sc->read_callback_user_data = user_data;
    pthread_mutex_unlock(&sc->read_mutex);
}

//
// Stop and join the reader thread; the socket stays usable for sending
//
// The reader notices within SOCK_READ_TIMEOUT_MS. Not to be called from it.
//

void stream_common_stop_reader(stream_common_t* sc) {
    if (!sc->read_thread_running) return;
    pthread_mutex_lock(&sc->read_mutex);
    sc->reader_close_needed = true;
    pthread_cond_broadcast(&sc->read_queue_cond);
    pthread_mutex_unlock(&sc->read_mutex);
    pthread_join(sc->read_thread, NULL);
    sc->read_thread_running = false;
}

//
// Tear down: first join every thread that uses pkt0, pkt7 or the socket,
// then free and close them.
//

void stream_common_deinit(stream_common_t* sc) {
    if (!sc || !sc->read_queue) return;  // never initialized, or already done
    log_debug("%s: stream_common_deinit: start", sc->name);
    if (sc->got_remote_sid && sc->connected)
        stream_common_send_disconnect(sc);
    log_debug("%s: stream_common_deinit: stopping threads", sc->name);
    if (sc->pkt0) pkt0_stop_periodic_send(sc->pkt0);
    if (sc->pkt7) pkt7_stop_periodic_send(sc->pkt7);
    stream_common_stop_reader(sc);
    sc->connected = false;
    if (sc->pkt0) {
        pkt0_deinit(sc->pkt0);
        free(sc->pkt0); sc->pkt0 = NULL;
    }
    if (sc->pkt7) {
        pkt7_deinit(sc->pkt7);
        free(sc->pkt7); sc->pkt7 = NULL;
    }
    if (sc->sock_fd >= 0) {
        close(sc->sock_fd);
        sc->sock_fd = -1;
    }
    log_debug("%s: stream_common_deinit: reader joined", sc->name);
    if (sc->read_queue) {
        for (size_t i = 0; i < sc->read_queue_capacity; i++)
            if (sc->read_queue[i]) free(sc->read_queue[i]);
        free(sc->read_queue);
        sc->read_queue = NULL;
    }
    if (sc->read_queue_lens) {
        free(sc->read_queue_lens);
        sc->read_queue_lens = NULL;
    }
    if (sc->name) { free(sc->name); sc->name = NULL; }
    pthread_mutex_destroy(&sc->read_mutex);
    pthread_cond_destroy(&sc->read_queue_cond);
    log_debug("stream_common_deinit: done");
}

int stream_common_read_queue_get(stream_common_t* sc, uint8_t* buffer,
                                  size_t max_len, size_t* out_len,
                                  uint32_t timeout_ms) {
    (void)timeout_ms;
    pthread_mutex_lock(&sc->read_mutex);
    if (sc->read_queue_head == sc->read_queue_tail) {
        pthread_mutex_unlock(&sc->read_mutex);
        return -1;
    }
    size_t len = sc->read_queue_lens[sc->read_queue_head];
    if (len > max_len) {
        pthread_mutex_unlock(&sc->read_mutex);
        return -1;
    }
    memcpy(buffer, sc->read_queue[sc->read_queue_head], len);
    *out_len = len;
    free(sc->read_queue[sc->read_queue_head]);
    sc->read_queue[sc->read_queue_head] = NULL;
    sc->read_queue_head = (sc->read_queue_head + 1) % sc->read_queue_capacity;
    pthread_mutex_unlock(&sc->read_mutex);
    return 0;
}
