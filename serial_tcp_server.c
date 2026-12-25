#include "serial_tcp_server.h"
#include "log.h"
#include "args.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

//
// Serial TCP server - Network CAT control over TCP
//
// Provides TCP server for remote CAT control software.
// Alternative to local PTY - allows network-based CAT control.
//
// Port: base_port + 2 (e.g., 50003 for base 50001)
//
// Use cases:
// - Remote CAT control over LAN/WAN
// - Network-based logging/monitoring software
// - Multiple instances of kappanhang sharing radio
// - Cloud-based amateur radio control
//
// Architecture:
// - Listen thread: accepts TCP connections
// - Client handler thread: reads from client socket
// - Write loop thread: writes to client socket
// - Single client at a time (new connection replaces old)
// - Listens on 127.0.0.1 unless --bind gives another address (no authentication)
//
// Data flow:
// TX (to client): serial stream → to_client_buffer → write loop → TCP socket
// RX (from client): TCP socket → from_client_buffer → serial stream
//
// Buffering:
// - to_client_buffer: 64KB (data from radio to client)
// - from_client_buffer: 64KB (data from client to radio)
// - Circular buffer behavior on overflow (drop oldest)
//
// Thread safety:
// - client_mutex protects all client state
// - Condition variables for blocking I/O
// - Broadcast on disconnect wakes all threads
//
// Integration:
// - serial_stream calls serial_tcp_server_receive_data() for RX
// - Client calls serial_tcp_server_get_data() to send to serial_stream
//

#define MAX_SERIAL_FRAME_LENGTH 1024

//
// Global serial TCP server
//

serial_tcp_server_t g_serial_tcp_server = {0};

//
// Check if client is connected
//
// Thread-safe check for active client connection.
//

bool serial_tcp_server_is_client_connected(void) {
	pthread_mutex_lock(&g_serial_tcp_server.client_mutex);
	bool connected = g_serial_tcp_server.client_connected;
	pthread_mutex_unlock(&g_serial_tcp_server.client_mutex);
	return connected;
}

//
// Disconnect client
//
// Closes client socket, sets disconnected flag, wakes all threads.
//

static void disconnect_client(serial_tcp_server_t* server) {
	pthread_mutex_lock(&server->client_mutex);

	if (server->client_fd >= 0) {
		close(server->client_fd);
		server->client_fd = -1;
	}

	server->client_connected = false;

	// Wake all waiting threads
	pthread_cond_broadcast(&server->to_client_cond);
	pthread_cond_broadcast(&server->from_client_cond);

	pthread_mutex_unlock(&server->client_mutex);
}

//
// Kick the current client (caller holds client_mutex)
//
// Shuts the socket down instead of closing it, so the fd stays valid for
// threads still using it; read() returns 0 and write() fails, and both
// client threads then exit. The fd is closed later by the client handler
// or by disconnect_client().
//

static void kick_client_locked(serial_tcp_server_t* server) {
	if (server->client_fd >= 0)
		shutdown(server->client_fd, SHUT_RDWR);

	server->client_connected = false;

	pthread_cond_broadcast(&server->to_client_cond);
	pthread_cond_broadcast(&server->from_client_cond);
}

//
// Client write loop thread
//
// Continuously writes buffered data to client socket.
// Data comes from serial stream via serial_tcp_server_receive_data().
//

static void* client_write_loop(void* arg) {
	serial_tcp_server_t* server = (serial_tcp_server_t*)arg;

	while (1) {
		pthread_mutex_lock(&server->client_mutex);

		// Wait for data to write
		while (server->to_client_len == 0 && !server->stop_requested &&
		       server->client_connected)
			pthread_cond_wait(&server->to_client_cond, &server->client_mutex);

		if (server->stop_requested || !server->client_connected) {
			pthread_mutex_unlock(&server->client_mutex);
			break;
		}

		// Copy data out of buffer
		size_t len = server->to_client_len;
		uint8_t* data = malloc(len);
		if (data) memcpy(data, server->to_client_buffer, len);
		server->to_client_len = 0;
		int fd = server->client_fd;
		pthread_mutex_unlock(&server->client_mutex);

		if (!data) continue;  // Out of memory: this data is lost
		if (fd < 0) { free(data); break; }

		// Write to TCP socket (outside mutex)
		size_t written = 0;
		while (written < len && !server->stop_requested) {
			ssize_t n = write(fd, data + written, len - written);
			if (n < 0) {
				if (errno == EAGAIN || errno == EWOULDBLOCK) { usleep(1000); continue; }
				if (errno == EINTR) continue;
				break;  // EBADF or fatal - disconnect
			}
			written += n;
		}
		free(data);
		if (written < len) break;
	}

	return NULL;
}

//
// Client handler thread
//
// Reads data from client socket and buffers for serial stream.
// Terminates on disconnect or read error.
//

static void* client_handler(void* arg) {
	serial_tcp_server_t* server = (serial_tcp_server_t*)arg;

	// Get client address for logging
	struct sockaddr_in addr;
	socklen_t addr_len = sizeof(addr);
	getpeername(server->client_fd, (struct sockaddr*)&addr, &addr_len);
	char addr_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &addr.sin_addr, addr_str, sizeof(addr_str));
    log_print("serial TCP client %s:%d connected", addr_str, ntohs(addr.sin_port));

    pthread_t write_thread;
    bool write_thread_ok = pthread_create(&write_thread, NULL, client_write_loop, server) == 0;
    if (!write_thread_ok)
        log_error("failed to create client write thread");

    uint8_t buffer[MAX_SERIAL_FRAME_LENGTH];

    while (write_thread_ok && server->client_connected && !server->stop_requested) {
        ssize_t n = read(server->client_fd, buffer, sizeof(buffer));
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            break;
        }

        pthread_mutex_lock(&server->client_mutex);
        if (server->from_client_len + n > server->from_client_size) {
            size_t drop = (server->from_client_len + n) - server->from_client_size;
            memmove(server->from_client_buffer, server->from_client_buffer + drop,
                    server->from_client_len - drop);
            server->from_client_len -= drop;
        }
        memcpy(server->from_client_buffer + server->from_client_len, buffer, n);
        server->from_client_len += n;
        pthread_cond_signal(&server->from_client_cond);
        pthread_mutex_unlock(&server->client_mutex);
    }

    // Signal write loop to exit
    pthread_mutex_lock(&server->client_mutex);
    server->client_connected = false;
    pthread_cond_broadcast(&server->to_client_cond);
    pthread_mutex_unlock(&server->client_mutex);

    if (write_thread_ok)
        pthread_join(write_thread, NULL);

    log_print("serial TCP client %s:%d disconnected", addr_str, ntohs(addr.sin_port));

    pthread_mutex_lock(&server->client_mutex);
    if (server->client_fd >= 0) {
        close(server->client_fd);
        server->client_fd = -1;
    }
    server->client_thread_running = false;
    pthread_mutex_unlock(&server->client_mutex);

    return NULL;
}

static void* listen_loop(void* arg) {
    serial_tcp_server_t* server = (serial_tcp_server_t*)arg;

    while (!server->stop_requested) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);

        int client_fd = accept(server->listen_fd,
                               (struct sockaddr*)&client_addr, &addr_len);
        if (client_fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            if (!server->stop_requested)
                log_error("accept error: %s", strerror(errno));
            break;
        }

        // Set read timeout on client socket
        struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        // Single client at a time: the new connection replaces the old one.
        // Kick a still-running client, then always join the previous
        // thread, even if it already exited on its own, so its stack is
        // released.
        pthread_mutex_lock(&server->client_mutex);
        bool need_join = server->client_thread_joinable;
        if (need_join) {
            kick_client_locked(server);
        }
        pthread_mutex_unlock(&server->client_mutex);
        if (need_join) {
            pthread_join(server->client_thread, NULL);
            pthread_mutex_lock(&server->client_mutex);
            server->client_thread_joinable = false;
            server->client_thread_running = false;
            pthread_mutex_unlock(&server->client_mutex);
        }

        // Disconnect previous client
        disconnect_client(server);

        pthread_mutex_lock(&server->client_mutex);
        server->client_fd = client_fd;
        server->to_client_len = 0;    // Nothing left over from the previous client
        server->from_client_len = 0;
        server->client_connected = true;
        server->client_thread_running = true;

        // Create under the mutex, so the handler cannot clear
        // client_thread_running before joinable is set
        if (pthread_create(&server->client_thread, NULL, client_handler, server) != 0) {
            log_error("failed to create client handler thread");
            close(server->client_fd);
            server->client_fd = -1;
            server->client_connected = false;
            server->client_thread_running = false;
        } else {
            server->client_thread_joinable = true;
        }
        pthread_mutex_unlock(&server->client_mutex);
    }

    return NULL;
}

int serial_tcp_server_init_if_needed(void) {
    serial_tcp_server_t* server = &g_serial_tcp_server;

    if (server->running) {
        pthread_mutex_lock(&server->client_mutex);
        server->from_client_len = 0;
        pthread_mutex_unlock(&server->client_mutex);
        return 0;
    }

    server->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server->listen_fd < 0) {
        log_error("socket creation failed: %s", strerror(errno));
        return -1;
    }

    int opt = 1;
    setsockopt(server->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // Timeout on listen socket so accept() wakes up to check stop_requested
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    setsockopt(server->listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(args_serial_tcp_port);

    // Listen address: loopback by default (no authentication on this port)
    const char* bind_addr = args_bind_address ? args_bind_address : "127.0.0.1";
    if (inet_pton(AF_INET, bind_addr, &addr.sin_addr) != 1) {
        log_error("invalid bind address: %s", bind_addr);
        close(server->listen_fd);
        return -1;
    }

    if (bind(server->listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        log_error("bind failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }

    if (listen(server->listen_fd, 1) < 0) {
        log_error("listen failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }

    log_print("exposing serial port on %s TCP port %d", bind_addr, args_serial_tcp_port);

    server->from_client_size = 64 * 1024;
    server->from_client_buffer = malloc(server->from_client_size);
    server->from_client_len = 0;

    server->to_client_size = 64 * 1024;
    server->to_client_buffer = malloc(server->to_client_size);
    server->to_client_len = 0;

    if (!server->from_client_buffer || !server->to_client_buffer) {
        log_error("serial TCP server: out of memory");
        free(server->from_client_buffer); server->from_client_buffer = NULL;
        free(server->to_client_buffer);   server->to_client_buffer   = NULL;
        close(server->listen_fd);
        server->listen_fd = -1;
        return -1;
    }

    pthread_mutex_init(&server->client_mutex, NULL);
    pthread_cond_init(&server->from_client_cond, NULL);
    pthread_cond_init(&server->to_client_cond, NULL);

    server->stop_requested = false;
    server->running = true;
    server->client_fd = -1;
    server->client_thread_running = false;
    server->client_thread_joinable = false;

    if (pthread_create(&server->listen_thread, NULL, listen_loop, server) != 0) {
        log_error("failed to create serial TCP listen thread");
        free(server->from_client_buffer); server->from_client_buffer = NULL;
        free(server->to_client_buffer);   server->to_client_buffer   = NULL;
        close(server->listen_fd);
        server->listen_fd = -1;
        server->running = false;
        return -1;
    }

    return 0;
}

int serial_tcp_server_write_to_client(const uint8_t* data, size_t len) {
    serial_tcp_server_t* server = &g_serial_tcp_server;
    if (!server->running || !server->client_connected) return -1;

    pthread_mutex_lock(&server->client_mutex);
    if (server->to_client_len + len > server->to_client_size) {
        pthread_mutex_unlock(&server->client_mutex);
        return -1;
    }
    memcpy(server->to_client_buffer + server->to_client_len, data, len);
    server->to_client_len += len;
    pthread_cond_signal(&server->to_client_cond);
    pthread_mutex_unlock(&server->client_mutex);
    return 0;
}

int serial_tcp_server_read_from_client(uint8_t* data, size_t max_len, uint32_t timeout_ms) {
    serial_tcp_server_t* server = &g_serial_tcp_server;
    if (!server->running) return -1;

    pthread_mutex_lock(&server->client_mutex);

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }

    while (server->from_client_len == 0 && !server->stop_requested) {
        int result = pthread_cond_timedwait(&server->from_client_cond,
                                            &server->client_mutex, &ts);
        if (result == ETIMEDOUT) {
            pthread_mutex_unlock(&server->client_mutex);
            return 0;
        }
    }
    if (server->stop_requested) {
        pthread_mutex_unlock(&server->client_mutex);
        return -1;
    }

    size_t to_read = server->from_client_len < max_len ? server->from_client_len : max_len;
    memcpy(data, server->from_client_buffer, to_read);
    memmove(server->from_client_buffer, server->from_client_buffer + to_read,
            server->from_client_len - to_read);
    server->from_client_len -= to_read;
    pthread_mutex_unlock(&server->client_mutex);
    return (int)to_read;
}

void serial_tcp_server_deinit(void) {
    serial_tcp_server_t* server = &g_serial_tcp_server;

    if (!server->running) return;

    log_debug("serial_tcp_server_deinit: start");

    server->stop_requested = true;

    // shutdown+close listen socket to unblock accept()
    if (server->listen_fd >= 0) {
        shutdown(server->listen_fd, SHUT_RDWR);
        close(server->listen_fd);
        server->listen_fd = -1;
    }

    pthread_join(server->listen_thread, NULL);
    log_debug("serial_tcp_server_deinit: listen thread joined");

    // Shut down client socket to unblock read() in client handler
    pthread_mutex_lock(&server->client_mutex);
    kick_client_locked(server);
    bool need_join = server->client_thread_joinable;
    pthread_mutex_unlock(&server->client_mutex);

    // Join client handler thread if one was started and not yet joined
    if (need_join) {
        pthread_join(server->client_thread, NULL);
        log_debug("serial_tcp_server_deinit: client thread joined");
    }

    disconnect_client(server);

    pthread_mutex_lock(&server->client_mutex);
    server->client_thread_joinable = false;
    server->client_thread_running = false;
    pthread_mutex_unlock(&server->client_mutex);

    if (server->from_client_buffer) { free(server->from_client_buffer); server->from_client_buffer = NULL; }
    if (server->to_client_buffer)   { free(server->to_client_buffer);   server->to_client_buffer   = NULL; }

    pthread_mutex_destroy(&server->client_mutex);
    pthread_cond_destroy(&server->from_client_cond);
    pthread_cond_destroy(&server->to_client_cond);

    server->running = false;
    log_debug("serial_tcp_server_deinit: done");
}
