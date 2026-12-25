#include "args.h"
#include "serial_stream.h"
#include "civ_control.h"
#include "serial_port.h"
#include "serial_tcp_server.h"
#include "pkt0.h"
#include "pkt7.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

//
// Serial stream - RS-BA1 serial port protocol
//
// Handles CI-V command transport over RS-BA1 UDP protocol.
// Bridges between virtual PTY (local CAT software) and radio via RS-BA1.
//
// Protocol details:
// - Port: base_port + 1 (e.g., 50002 for base 50001)
// - Packet type: 0xc1 (serial data)
// - Open command: 0x05 magic byte
// - Close command: 0x00 magic byte
// - Data packets: 21-byte header + payload
// - Sequence numbering: 16-bit send_seq
//
// Packet structure (data):
// [0]    = 0x15 + len (packet length)
// [1-7]  = 0x00 (reserved)
// [8-15] = local_sid + remote_sid
// [16]   = 0xc1 (serial data type)
// [17]   = len (payload length)
// [18]   = 0x00 (reserved)
// [19-20] = send_seq (16-bit sequence number)
// [21+]  = payload (CI-V data)
//
// Open/close packet:
// [0]    = 0x16 (fixed length)
// [1-15] = same as data packet
// [16]   = 0xc1 (type)
// [17]   = 0x01 (length)
// [18]   = 0x00 (reserved)
// [19-20] = send_seq
// [21]   = magic (0x05 = open, 0x00 = close)
//
// Data flow:
// TX: PTY/TCP → serial_stream_send() → pkt0 → UDP
// RX: UDP → handle_serial_data() → civ_control_decode() / PTY/TCP
//
// Integration:
// - civ_control: CI-V protocol decoder/encoder
// - serial_port: Virtual PTY for local CAT software
// - serial_tcp_server: TCP server for network CAT software
//
// Thread safety:
// - send_seq and the send path protected by g_send_mutex
// - RX callbacks run in receive thread context
//

//
// Global serial stream
//

serial_stream_t g_serial_stream = {0};

//
// Commands come from several threads (CI-V loop, keyboard, rigctld, CW).
// The lock keeps send_seq right, and holds off the teardown while one sends.
// Outside the struct, which serial_stream_init() clears.
//

static pthread_mutex_t g_send_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool            g_send_open  = false;

//
// Forward declarations (civ_control functions)
//

extern int civ_control_init(serial_stream_t* stream);
extern void civ_control_deinit(void);
extern bool civ_control_decode(const uint8_t* data, size_t len);

//
// Send serial data packet
//
// Wraps CI-V data in RS-BA1 serial packet format.
// Drops commands if radio powered off.
//

int serial_stream_send(serial_stream_t* s, const uint8_t* data, size_t len) {
	// Drop commands if radio powered off
	if (g_civ_control.power_off_sent) {
		log_debug("serial tx: rig powered off, dropping command");
		return 0;
	}

	// Check payload size
	if (len > MAX_SERIAL_FRAME_LENGTH) {
		log_error("serial tx: payload too large (%zu > %d)", len, MAX_SERIAL_FRAME_LENGTH);
		return -1;
	}

	pthread_mutex_lock(&g_send_mutex);
	if (!g_send_open) {
		pthread_mutex_unlock(&g_send_mutex);
		log_debug("serial tx: stream not open, dropping command");
		return -1;
	}

	// Build packet
	uint8_t l = (uint8_t)len;
	uint8_t packet[256];

	packet[0]  = 0x15 + l;  // Packet length
	packet[1]  = 0x00;
	packet[2]  = 0x00;
	packet[3]  = 0x00;
	packet[4]  = 0x00;
	packet[5]  = 0x00;
	packet[6]  = 0x00;  // Seq placeholder (pkt0 fills this)
	packet[7]  = 0x00;
	packet[8]  = (uint8_t)(s->common.local_sid >> 24);
	packet[9]  = (uint8_t)(s->common.local_sid >> 16);
	packet[10] = (uint8_t)(s->common.local_sid >> 8);
	packet[11] = (uint8_t)(s->common.local_sid);
	packet[12] = (uint8_t)(s->common.remote_sid >> 24);
	packet[13] = (uint8_t)(s->common.remote_sid >> 16);
	packet[14] = (uint8_t)(s->common.remote_sid >> 8);
	packet[15] = (uint8_t)(s->common.remote_sid);
	packet[16] = 0xc1;  // Serial data type
	packet[17] = l;     // Payload length
	packet[18] = 0x00;
	packet[19] = (uint8_t)(s->send_seq >> 8);    // Inner sequence (16-bit)
	packet[20] = (uint8_t)(s->send_seq);
	memcpy(&packet[21], data, len);  // CI-V payload

	log_debug("serial tx: send_seq=%u len=%zu payload:", s->send_seq, len);
	for (size_t i = 0; i < len; i++)
		log_debug("  [%zu]=0x%02x", i, data[i]);

	// Send via pkt0 (adds outer sequence number, retransmit tracking)
	int result = pkt0_send_tracked_packet(s->common.pkt0, &s->common, packet, 21 + len);
	if (result == 0)
		s->send_seq++;
	pthread_mutex_unlock(&g_send_mutex);

	if (result != 0) {
		log_error("serial tx: pkt0_send_tracked_packet failed");
		return -1;
	}
	return 0;
}

//
// Send open/close command
//
// Open (0x05): Initiates serial stream
// Close (0x00): Terminates serial stream
//

static int serial_stream_send_open_close(serial_stream_t* s, bool close_connection) {
	pthread_mutex_lock(&g_send_mutex);
	g_send_open = !close_connection;
	uint8_t magic = close_connection ? 0x00 : 0x05;
	log_debug("serial: sending %s command (magic=0x%02x)",
	          close_connection ? "close" : "open", magic);

	uint8_t packet[22];
	packet[0]  = 0x16;  // Fixed length
	packet[1]  = 0x00;
	packet[2]  = 0x00;
	packet[3]  = 0x00;
	packet[4]  = 0x00;
	packet[5]  = 0x00;
	packet[6]  = 0x00;  // Seq placeholder (pkt0 fills this)
	packet[7]  = 0x00;
	packet[8]  = (uint8_t)(s->common.local_sid >> 24);
	packet[9]  = (uint8_t)(s->common.local_sid >> 16);
	packet[10] = (uint8_t)(s->common.local_sid >> 8);
	packet[11] = (uint8_t)(s->common.local_sid);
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
    int result = pkt0_send_tracked_packet(s->common.pkt0, &s->common, packet, 22);
    if (result == 0)
        s->send_seq++;
    else
        g_send_open = false;
    pthread_mutex_unlock(&g_send_mutex);

    if (result != 0) {
        log_error("serial: failed to send open/close packet");
        return -1;
    }
    return 0;
}
// Handle incoming serial data packet — decode and forward directly, no seqbuf
static void serial_stream_handle_rx_data(const uint8_t* data, size_t len) {
    if (len < 22) {
        log_debug("serial rx: packet too short (%zu), discarding", len);
        return;
    }
    const uint8_t* serial_data = data + 21;
    size_t serial_len = len - 21;
    log_debug("serial rx data: serial_len=%zu", serial_len);
    for (size_t i = 0; i < serial_len && i < 16; i++)
        log_debug("  [%zu]=0x%02x", i, serial_data[i]);
    civ_control_decode(serial_data, serial_len);
    serial_port_write(serial_data, serial_len);
    if (serial_tcp_server_is_client_connected())
        serial_tcp_server_write_to_client(serial_data, serial_len);
}
// Dispatch incoming network packet
static void serial_stream_handle_read(const uint8_t* data, size_t len) {
    // Idle pkt0 — discard
    if (pkt0_is_idle_pkt0(data, len))
        return;
    // Serial data packet: 0xc1 command
    if (len >= 22 && data[16] == 0xc1 && (data[0] - 0x15) == data[17]) {
        serial_stream_handle_rx_data(data, len);
        return;
    }
    // Open/close ack: 0xc0 command
    if (len >= 22 && data[16] == 0xc0) {
        log_debug("serial rx: open/close ack (magic=0x%02x)", len > 21 ? data[21] : 0);
        return;
    }
    log_debug("serial rx: unhandled packet len=%zu data[16]=0x%02x",
              len, len > 16 ? data[16] : 0);
}
// Process data from serial port or TCP — assemble CI-V frames and send to radio
static void serial_stream_got_data_for_radio(serial_stream_t* s,
                                              const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint8_t b = data[i];
        if (!s->read_from_serial_port.frame_started) {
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
        if (s->read_from_serial_port.buffer_len < MAX_SERIAL_FRAME_LENGTH)
            s->read_from_serial_port.buffer[s->read_from_serial_port.buffer_len++] = b;
        if (b == 0xfd || s->read_from_serial_port.buffer_len >= MAX_SERIAL_FRAME_LENGTH) {
            log_debug("serial port->radio: frame len=%zu", s->read_from_serial_port.buffer_len);
            serial_stream_send(s, s->read_from_serial_port.buffer,
                               s->read_from_serial_port.buffer_len);
            s->read_from_serial_port.buffer_len = 0;
            s->read_from_serial_port.frame_started = false;
        }
    }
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
    s->ready = true;  // signal that we're ready to receive
    while (!s->stop_requested) {
        size_t net_len;
        if (stream_common_read_queue_get(&s->common, network_buffer,
                                         sizeof(network_buffer), &net_len, 10) == 0) {
            serial_stream_handle_read(network_buffer, net_len);
        }
        int n = serial_port_read(serial_buffer, sizeof(serial_buffer), 10);
        if (n > 0)
            serial_stream_got_data_for_radio(s, serial_buffer, n);
        if (serial_tcp_server_is_client_connected()) {
            n = serial_tcp_server_read_from_client(tcp_buffer, sizeof(tcp_buffer), 10);
            if (n > 0)
                serial_stream_got_data_for_radio(s, tcp_buffer, n);
        }
        usleep(1000);
    }
    return NULL;
}
// Initialize serial stream
int serial_stream_init(const char* dev_name) {
    serial_stream_t* s = &g_serial_stream;
    memset(s, 0, sizeof(serial_stream_t));
    if (stream_common_init(&s->common, "serial", args_base_port + 1) != 0)
        return -1;
    if (serial_port_init_if_needed(dev_name) != 0)
        log_error("failed to initialize serial port");
    if (serial_tcp_server_init_if_needed() != 0)
        log_error("failed to initialize serial TCP server");
    // stream_common_start() handles pkt0 — do NOT call pkt0_init() separately
    if (stream_common_start(&s->common) != 0) {
        stream_common_deinit(&s->common);
        return -1;
    }
    pkt7_start_periodic_send(s->common.pkt7, &s->common, 1, true);  // No reply for 15 s: reconnect
    if (serial_stream_send_open_close(s, false) != 0) {
        log_error("failed to send serial open command");
        stream_common_deinit(&s->common);
        return -1;
    }
    log_print("serial stream started");
    civ_control_deinit();
    if (civ_control_init(s) != 0)
        log_error("failed to initialize CI-V control");
    s->stop_requested = false;
    s->running = true;
    if (pthread_create(&s->thread, NULL, serial_stream_loop, s) != 0) {
        log_error("failed to create serial stream thread");
        s->thread = 0;
        serial_stream_deinit();
        return -1;
    }
    // Always send a broadcast CI-V ID query after the thread is ready.
    // This probes the rig for its address immediately on connect, so we get
    // freq/mode logged at startup rather than waiting for the rig to broadcast.
    while (!s->ready) usleep(5000);
    uint8_t q[] = {0xFE, 0xFE, 0x00, 0xE0, 0x19, 0x00, 0xFD};
    serial_stream_send(s, q, sizeof(q));
    log_print("CI-V: sent broadcast ID query for address discovery");
    return 0;
}
// Deinitialize serial stream
void serial_stream_deinit(void) {
    serial_stream_t* s = &g_serial_stream;
    if (!s->running) return;
    // Also closes the send path: a command from the keyboard or rigctld
    // thread is dropped from here on, so pkt0 can be freed below.
    serial_stream_send_open_close(s, true);
    s->stop_requested = true;
    if (s->thread)
        pthread_join(s->thread, NULL);
    civ_control_deinit();
    stream_common_deinit(&s->common);
    s->running = false;
}
