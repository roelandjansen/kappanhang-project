#include "serial_stream.h"
#include "serial_port.h"
#include "serial_tcp_server.h"
#include "pkt0.h"
#include "pkt7.h"
#include "log.h"
#include "netstat.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

serial_stream_t g_serial_stream = {0};

// Wrapper for retransmit callback
static int serial_stream_retransmit_callback(seq_num_range_t range, void* user_data) {
    stream_common_t* sc = (stream_common_t*)user_data;
    return stream_common_request_retransmit(sc, range);
}

// Forward declarations
extern int civ_control_init(serial_stream_t* stream);
extern void civ_control_deinit(void);
extern bool civ_control_decode(const uint8_t* data, size_t len);

// Send serial data packet
int serial_stream_send(serial_stream_t* s, const uint8_t* data, size_t len) {
    if (len > MAX_SERIAL_FRAME_LENGTH) {
        log_error("serial tx: payload too large (%zu > %d)", len, MAX_SERIAL_FRAME_LENGTH);
        return -1;
    }

    uint8_t l = (uint8_t)len;
    uint8_t packet[256];

    // Build 21-byte header
    packet[0] = 0x15 + l;  // total length byte
    packet[1] = 0x00;
    packet[2] = 0x00;
    packet[3] = 0x00;
    packet[4] = 0x00;
    packet[5] = 0x00;
    packet[6] = 0x00;  // seq filled by pkt0_send_tracked_packet
    packet[7] = 0x00;

    // Local SID
    packet[8]  = (uint8_t)(s->common.local_sid >> 24);
    packet[9]  = (uint8_t)(s->common.local_sid >> 16);
    packet[10] = (uint8_t)(s->common.local_sid >> 8);
    packet[11] = (uint8_t)(s->common.local_sid);

    // Remote SID
    packet[12] = (uint8_t)(s->common.remote_sid >> 24);
    packet[13] = (uint8_t)(s->common.remote_sid >> 16);
    packet[14] = (uint8_t)(s->common.remote_sid >> 8);
    packet[15] = (uint8_t)(s->common.remote_sid);

    // Serial data header
    packet[16] = 0xc1;
    packet[17] = l;
    packet[18] = 0x00;
    packet[19] = (uint8_t)(s->send_seq >> 8);
    packet[20] = (uint8_t)(s->send_seq);

    // Copy CI-V payload
    memcpy(&packet[21], data, len);

    log_debug("serial tx: send_seq=%u len=%zu payload:", s->send_seq, len);
    for (size_t i = 0; i < len; i++)
        log_debug("  [%zu]=0x%02x", i, data[i]);

    if (pkt0_send_tracked_packet(s->common.pkt0, &s->common, packet, 21 + len) != 0) {
        log_error("serial tx: pkt0_send_tracked_packet failed");
        return -1;
    }

    s->send_seq++;
    return 0;
}

// Send open/close command
static int serial_stream_send_open_close(serial_stream_t* s, bool close_connection) {
    uint8_t magic = close_connection ? 0x00 : 0x05;
    log_debug("serial: sending %s command (magic=0x%02x)", close_connection ? "close" : "open", magic);

    uint8_t packet[22];
    packet[0]  = 0x16;
    packet[1]  = 0x00;
    packet[2]  = 0x00;
    packet[3]  = 0x00;
    packet[4]  = 0x00;
    packet[5]  = 0x00;
    packet[6]  = 0x00;  // seq filled by pkt0
    packet[7]  = 0x00;

    // Local SID
    packet[8]  = (uint8_t)(s->common.local_sid >> 24);
    packet[9]  = (uint8_t)(s->common.local_sid >> 16);
    packet[10] = (uint8_t)(s->common.local_sid >> 8);
    packet[11] = (uint8_t)(s->common.local_sid);

    // Remote SID
    packet[12] = (uint8_t)(s->common.remote_sid >> 24);
    packet[13] = (uint8_t)(s->common.remote_sid >> 16);
    packet[14] = (uint8_t)(s->common.remote_sid >> 8);
    packet[15] = (uint8_t)(s->common.remote_sid);

    packet[16] = 0xc0;
    packet[17] = 0x01;
    packet[18] = 0x00;
    packet[19] = (uint8_t)(s->send_seq >> 8);
    packet[20] = (uint8_t)(s->send_seq);
    packet[21] = magic;

    if (pkt0_send_tracked_packet(s->common.pkt0, &s->common, packet, 22) != 0) {
        log_error("serial: failed to send open/close packet");
        return -1;
    }

    s->send_seq++;
    return 0;
}

// Handle sequence buffer entry (in-order serial data delivery)
static void serial_stream_handle_rx_entry(void* user_data, seq_buf_entry_t* entry) {
    serial_stream_t* s = (serial_stream_t*)user_data;

    uint16_t got_seq = entry->seq;

    if (s->received_serial_data) {
        // Check for out of order (late retransmit)
        seq_compare_result_t cmp = seq_buf_compare_seq(s->rx_seq_buf,
                                                        got_seq,
                                                        s->last_received_seq);
        if (cmp != SEQ_LARGER) {
            log_debug("serial rx: out of order pkt seq #%u, discarding", got_seq);
            free(entry->data);
            return;
        }

        // Check for packet loss
        uint16_t expected_seq = s->last_received_seq + 1;
        if (expected_seq != got_seq) {
            int missing;
            if (got_seq > expected_seq) {
                missing = got_seq - expected_seq;
            } else {
                missing = (int)got_seq + 65536 - (int)expected_seq;
            }
            for (int i = 0; i < missing; i++) netstat_add_lost_packet();
            log_error("serial rx: lost %d packets", missing);
        }
    }

    s->last_received_seq = got_seq;
    s->received_serial_data = true;

    // Skip idle packets
    if (pkt0_is_idle_pkt0(entry->data, entry->len)) {
        free(entry->data);
        return;
    }

    // Need at least 21-byte header + 1 byte payload
    if (entry->len < 22) {
        log_debug("serial rx: entry too short (%zu), discarding", entry->len);
        free(entry->data);
        return;
    }

    uint8_t* serial_data = entry->data + 21;
    size_t serial_len = entry->len - 21;

    log_debug("serial rx entry: seq=%u serial_len=%zu", got_seq, serial_len);
    for (size_t i = 0; i < serial_len && i < 16; i++)
        log_debug("  [%zu]=0x%02x", i, serial_data[i]);

    // Decode CI-V commands
    civ_control_decode(serial_data, serial_len);

    // Forward to serial port
    serial_port_write(serial_data, serial_len);

    // Forward to TCP clients
    if (serial_tcp_server_is_client_connected()) {
        serial_tcp_server_write_to_client(serial_data, serial_len);
    }

    free(entry->data);
}

// Handle serial packet from network — feed into sequence buffer
static int serial_stream_handle_serial_packet(serial_stream_t* s,
                                               const uint8_t* data, size_t len) {
    if (len < 8) return -1;

    // Outer sequence number is at offset 6-7 (little-endian, assigned by pkt0)
    uint16_t got_seq = (uint16_t)data[6] | ((uint16_t)data[7] << 8);
    log_debug("serial rx: queuing seq #%u len=%zu", got_seq, len);

    return seq_buf_add(s->rx_seq_buf, got_seq, data, len);
}

// Dispatch incoming network packet
static void serial_stream_handle_read(serial_stream_t* s,
                                       const uint8_t* data, size_t len) {
    log_debug("serial rx: len=%zu data[16]=0x%02x", len, len > 16 ? data[16] : 0);

    // Idle pkt0 packets — discard, do not feed seqbuf
    if (pkt0_is_idle_pkt0(data, len)) {
        return;
    }

    // Serial data packet: 0xc1 command, length check
    if (len >= 22 && data[16] == 0xc1 && (data[0] - 0x15) == data[17]) {
        serial_stream_handle_serial_packet(s, data, len);
        return;
    }

    // Open/close ack from radio: 0xc0 command
    if (len >= 22 && data[16] == 0xc0) {
        log_debug("serial rx: got open/close ack (magic=0x%02x)", len > 21 ? data[21] : 0);
        return;
    }

    log_debug("serial rx: unhandled packet len=%zu data[16]=0x%02x", len, len > 16 ? data[16] : 0);
}

// Process data from serial port or TCP — assemble CI-V frames and send
static void serial_stream_got_data_for_radio(serial_stream_t* s,
                                              const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint8_t b = data[i];

        if (!s->read_from_serial_port.frame_started) {
            // Looking for FE FE preamble
            if (s->read_from_serial_port.buffer_len > 1)
                s->read_from_serial_port.buffer_len = 0;

            if (s->read_from_serial_port.buffer_len == 0) {
                if (b == 0xfe) {
                    s->read_from_serial_port.buffer[0] = b;
                    s->read_from_serial_port.buffer_len = 1;
                }
            } else if (s->read_from_serial_port.buffer_len == 1) {
                if (b == 0xfe) {
                    s->read_from_serial_port.buffer[1] = b;
                    s->read_from_serial_port.buffer_len = 2;
                    s->read_from_serial_port.frame_started = true;
                    s->read_from_serial_port.frame_timeout = time(NULL);
                } else {
                    s->read_from_serial_port.buffer_len = 0;
                }
            }
            continue;
        }

        // Accumulate frame bytes
        if (s->read_from_serial_port.buffer_len < MAX_SERIAL_FRAME_LENGTH) {
            s->read_from_serial_port.buffer[s->read_from_serial_port.buffer_len++] = b;
        }

        // End of frame: FD terminator or buffer full
        if (b == 0xfd || s->read_from_serial_port.buffer_len >= MAX_SERIAL_FRAME_LENGTH) {
            log_debug("serial port->radio: sending frame len=%zu", s->read_from_serial_port.buffer_len);
            serial_stream_send(s, s->read_from_serial_port.buffer,
                               s->read_from_serial_port.buffer_len);
            s->read_from_serial_port.buffer_len = 0;
            s->read_from_serial_port.frame_started = false;
            // Don't break — continue processing remaining bytes in buffer
        }
    }

    // Frame timeout (1 second resolution via time() — good enough for stuck frames)
    if (s->read_from_serial_port.frame_started) {
        if ((time(NULL) - s->read_from_serial_port.frame_timeout) > 0) {
            log_debug("serial port: frame timeout, resetting");
            s->read_from_serial_port.buffer_len = 0;
            s->read_from_serial_port.frame_started = false;
        }
    }
}

// Main loop
static void* serial_stream_loop(void* arg) {
    serial_stream_t* s = (serial_stream_t*)arg;

    uint8_t network_buffer[2048];
    uint8_t serial_buffer[MAX_SERIAL_FRAME_LENGTH];
    uint8_t tcp_buffer[MAX_SERIAL_FRAME_LENGTH];

    while (!s->stop_requested) {
        // Network data from radio
        size_t net_len;
        if (stream_common_read_queue_get(&s->common, network_buffer,
                                         sizeof(network_buffer), &net_len, 10) == 0) {
            serial_stream_handle_read(s, network_buffer, net_len);
        }

        // Serial port data → radio
        int n = serial_port_read(serial_buffer, sizeof(serial_buffer), 10);
        if (n > 0) {
            serial_stream_got_data_for_radio(s, serial_buffer, n);
        }

        // TCP client data → radio
        if (serial_tcp_server_is_client_connected()) {
            n = serial_tcp_server_read_from_client(tcp_buffer, sizeof(tcp_buffer), 10);
            if (n > 0) {
                serial_stream_got_data_for_radio(s, tcp_buffer, n);
            }
        }

        usleep(1000);
    }

    return NULL;
}

// Initialize serial stream
int serial_stream_init(const char* dev_name) {
    serial_stream_t* s = &g_serial_stream;

    memset(s, 0, sizeof(serial_stream_t));

    if (stream_common_init(&s->common, "serial", SERIAL_STREAM_PORT) != 0)
        return -1;

    // Initialize serial port (PTY) — non-fatal if unavailable
    if (serial_port_init_if_needed(dev_name) != 0)
        log_error("failed to initialize serial port");

    // Initialize TCP server — non-fatal if unavailable
    if (serial_tcp_server_init_if_needed() != 0)
        log_error("failed to initialize serial TCP server");

    // Start UDP stream + handshake
    // Note: pkt0 is started inside stream_common_start(), do NOT call pkt0_init() again
    if (stream_common_start(&s->common) != 0) {
        stream_common_deinit(&s->common);
        return -1;
    }

    // Start pkt7 keepalive
    pkt7_start_periodic_send(s->common.pkt7, &s->common, 1, false);

    // Send open command to radio to activate serial session
    if (serial_stream_send_open_close(s, false) != 0) {
        log_error("failed to send serial open command");
        stream_common_deinit(&s->common);
        return -1;
    }

    log_print("serial stream started");

    // Initialize RX sequence buffer
    s->rx_seq_buf = seq_buf_create(SERIAL_RX_SEQ_BUF_LENGTH_MS, 0xffff, 0);
    if (!s->rx_seq_buf) {
        stream_common_deinit(&s->common);
        return -1;
    }

    seq_buf_set_deliver_callback(s->rx_seq_buf, serial_stream_handle_rx_entry, s);
    seq_buf_set_retransmit_callback(s->rx_seq_buf, serial_stream_retransmit_callback, &s->common);

    // Initialize CI-V control
    civ_control_deinit();
    if (civ_control_init(s) != 0)
        log_error("failed to initialize CI-V control");

    // Start main loop thread
    s->stop_requested = false;
    s->running = true;

    if (pthread_create(&s->thread, NULL, serial_stream_loop, s) != 0) {
        log_error("failed to create serial stream thread");
        serial_stream_deinit();
        return -1;
    }

    return 0;
}

// Deinitialize serial stream
void serial_stream_deinit(void) {
    serial_stream_t* s = &g_serial_stream;

    if (!s->running) return;

    // Send close command to radio
    if (s->common.connected)
        serial_stream_send_open_close(s, true);

    // Stop main loop thread
    s->stop_requested = true;
    if (s->thread)
        pthread_join(s->thread, NULL);

    civ_control_deinit();

    if (s->rx_seq_buf) {
        seq_buf_destroy(s->rx_seq_buf);
        s->rx_seq_buf = NULL;
    }

    stream_common_deinit(&s->common);

    s->running = false;
}
