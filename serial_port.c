#define _XOPEN_SOURCE 600
#include "serial_port.h"
#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/select.h>

//
// Virtual serial port - PTY (pseudo-terminal) for CAT control
//
// Creates a virtual serial port that external CAT control software can connect to.
// Bridges RS-BA1 serial stream to local PTY device.
//
// Use cases:
// - WSJT-X / JS8Call / JTDX (digital modes)
// - fldigi (digital modes)
// - rigctl (command-line Hamlib)
// - Any software that supports serial CAT control
//
// Architecture:
// - PTY master: kappanhang side (reads/writes to serial stream)
// - PTY slave: exposed device path (e.g., /dev/pts/3)
// - Background thread: reads from master, forwards to serial stream
// - Callback: delivers incoming serial data to master
//
// Device creation:
// - posix_openpt() creates master
// - grantpt() / unlockpt() prepares slave
// - ptsname() gets slave device path (e.g., /dev/pts/3)
// - cfmakeraw() sets raw mode (no line buffering, no echo)
//
// Non-blocking writes:
// - Master opened with O_NONBLOCK
// - Prevents write() blocking when PTY buffer full
// - Important during shutdown (no reader on slave side)
//
// Command execution hook:
// - --exec-serial triggers command when PTY created
// - Useful for auto-starting CAT control software
// - Example: --exec-serial "rigctl -m 370 -r /dev/pts/3"
//
// Lifecycle:
// 1. Initialize (create PTY, set raw mode)
// 2. Log device path
// 3. Execute --exec-serial command (if set)
// 4. Start read loop thread
// 5. Forward data bidirectionally
// 6. Cleanup on deinit (close FDs, stop thread)
//

//
// Global serial port
//

serial_port_t g_serial_port = {0};

//
// Open PTY (pseudo-terminal)
//
// Creates master/slave pair for virtual serial port.
// Sets raw mode (no line buffering, no echo).
// Master opened non-blocking to prevent write() hanging during shutdown.
//

static int serial_port_open_pty(serial_port_t* port) {
	// Open master in non-blocking mode — prevents write() from blocking when
	// PTY buffer is full (e.g. no reader on slave side during shutdown)
	port->master_fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (port->master_fd < 0) {
		log_error("failed to open PTY master: %s", strerror(errno));
		return -1;
	}

	// Grant access to slave
	if (grantpt(port->master_fd) < 0) {
		log_error("grantpt failed: %s", strerror(errno));
		close(port->master_fd);
		return -1;
	}

	// Unlock slave
	if (unlockpt(port->master_fd) < 0) {
		log_error("unlockpt failed: %s", strerror(errno));
		close(port->master_fd);
		return -1;
	}

	// Get slave device path
	char* pts = ptsname(port->master_fd);
	if (!pts) {
		log_error("ptsname failed: %s", strerror(errno));
		close(port->master_fd);
		return -1;
	}
	port->pts_name = strdup(pts);
	if (!port->pts_name) {
		close(port->master_fd);
		return -1;
	}

	// Open slave (keeps device alive even when no external reader)
	port->slave_fd = open(port->pts_name, O_RDWR | O_NOCTTY);
	if (port->slave_fd < 0) {
		log_error("failed to open PTY slave: %s", strerror(errno));
		free(port->pts_name);
		port->pts_name = NULL;
		close(port->master_fd);
		return -1;
	}

	// Set raw mode on master
	struct termios tty;
	tcgetattr(port->master_fd, &tty);
	cfmakeraw(&tty);
	tcsetattr(port->master_fd, TCSANOW, &tty);

	// Set raw mode on slave
	tcgetattr(port->slave_fd, &tty);
	cfmakeraw(&tty);
	tcsetattr(port->slave_fd, TCSANOW, &tty);

	return 0;
}

//
// Close the PTY, remove the symlink, free the buffers (threads must be gone)
//

static void serial_port_release(serial_port_t* port) {
	if (port->master_fd >= 0) { close(port->master_fd); port->master_fd = -1; }
	if (port->slave_fd >= 0)  { close(port->slave_fd);  port->slave_fd  = -1; }

	if (port->symlink) unlink(port->symlink);
	free(port->symlink);      port->symlink      = NULL;
	free(port->pts_name);     port->pts_name     = NULL;
	free(port->read_buffer);  port->read_buffer  = NULL;
	free(port->write_buffer); port->write_buffer = NULL;
}

//
// Read loop thread
//
// Continuously reads from PTY master and forwards to serial stream.
// Runs until stop_requested or read error.
//

static void* serial_port_read_loop(void* arg) {
	serial_port_t* port = (serial_port_t*)arg;
	uint8_t buffer[MAX_SERIAL_FRAME_LENGTH];

	if (port->master_fd >= FD_SETSIZE) {
		log_error("PTY fd %d too large for select", port->master_fd);
		return NULL;
	}

	while (!port->stop_requested) {
		// Use select() with timeout to allow checking stop_requested
		fd_set rfds;
		FD_ZERO(&rfds);
		FD_SET(port->master_fd, &rfds);

		struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };  // 200ms timeout

		int ret = select(port->master_fd + 1, &rfds, NULL, NULL, &tv);
		if (ret < 0) {
			if (errno == EINTR) continue;  // Interrupted, retry
			if (!port->stop_requested)
				log_error("PTY select error: %s", strerror(errno));
			break;
		}
		if (ret == 0) continue;  // Timeout, check stop_requested

		// Read from PTY master
		ssize_t n = read(port->master_fd, buffer, sizeof(buffer));
		if (n < 0) {
			if (errno == EAGAIN || errno == EINTR) continue;
			if (!port->stop_requested)
				log_error("PTY read error: %s", strerror(errno));
			break;
		}
		if (n == 0) continue;  // No data

		// Buffer data for forwarding to serial stream
		pthread_mutex_lock(&port->read_mutex);

		// Drop oldest data if buffer full (circular buffer behavior)
		if (port->read_buffer_len + (size_t)n > port->read_buffer_size) {
			size_t drop = (port->read_buffer_len + n) - port->read_buffer_size;
			memmove(port->read_buffer, port->read_buffer + drop,
			        port->read_buffer_len - drop);
			port->read_buffer_len -= drop;
		}

		// Append new data
		memcpy(port->read_buffer + port->read_buffer_len, buffer, n);
		port->read_buffer_len += n;
		pthread_cond_signal(&port->read_cond);  // Wake serial_port_get_data()

		pthread_mutex_unlock(&port->read_mutex);
	}

	log_debug("serial_port_read_loop: exiting");
	return NULL;
}

//
// Write loop thread
//
// Continuously writes buffered data to PTY master.
// Data comes from serial stream via serial_port_receive_data().
//

static void* serial_port_write_loop(void* arg) {
	serial_port_t* port = (serial_port_t*)arg;

	while (1) {
		// Wait for data to write
		pthread_mutex_lock(&port->write_mutex);
		while (port->write_buffer_len == 0 && !port->stop_requested)
			pthread_cond_wait(&port->write_cond, &port->write_mutex);

		if (port->stop_requested) {
			pthread_mutex_unlock(&port->write_mutex);
			break;
		}

		// Copy data out of buffer
		size_t to_write = port->write_buffer_len;
		uint8_t* data = malloc(to_write);
		if (data) memcpy(data, port->write_buffer, to_write);
		port->write_buffer_len = 0;
		pthread_mutex_unlock(&port->write_mutex);
		if (!data) continue;  // Out of memory: this data is lost

		// Write to PTY master (outside mutex)
		size_t written = 0;
		while (written < to_write && !port->stop_requested) {
			ssize_t n = write(port->master_fd, data + written, to_write - written);
			if (n < 0) {
				if (errno == EAGAIN || errno == EWOULDBLOCK) { usleep(1000); continue; }  // Retry
                if (errno == EINTR) continue;
                break;  // EBADF or fatal — fd closed
            }
            written += n;
        }
		free(data);
	}

	log_debug("serial_port_write_loop: exiting");
	return NULL;
}

//
// Initialize serial port (if not already running)
//
// Creates PTY, sets up symlink, starts read/write threads.
// Symlink created at /tmp/kappanhang-<dev_name>.pty for convenience.
//

int serial_port_init_if_needed(const char* dev_name) {
	serial_port_t* port = &g_serial_port;

	// Already running - just clear read buffer
	if (port->running) {
		pthread_mutex_lock(&port->read_mutex);
		port->read_buffer_len = 0;
		pthread_mutex_unlock(&port->read_mutex);
		return 0;
	}

	// Open PTY
	if (serial_port_open_pty(port) < 0)
		return -1;

	// Allocate buffers (64KB each)
	port->read_buffer_size = 64 * 1024;
	port->read_buffer = malloc(port->read_buffer_size);
	port->read_buffer_len = 0;

	port->write_buffer_size = 64 * 1024;
	port->write_buffer = malloc(port->write_buffer_size);
	port->write_buffer_len = 0;

	port->symlink = malloc(256);
	if (!port->read_buffer || !port->write_buffer || !port->symlink) {
		log_error("serial port: out of memory");
		serial_port_release(port);
		return -1;
	}

	// Create symlink for convenience (e.g., /tmp/kappanhang-IC-7851.pty)
	snprintf(port->symlink, 256, "/tmp/kappanhang-%s.pty", dev_name);
	unlink(port->symlink);  // Remove old symlink if exists
	if (symlink(port->pts_name, port->symlink) < 0) {
		log_error("failed to create symlink: %s", strerror(errno));
		free(port->symlink);
		port->symlink = NULL;
	}

	log_print("opened %s as %s", port->pts_name,
	          port->symlink ? port->symlink : "(no symlink)");

	// Initialize mutex/cond
	pthread_mutex_init(&port->read_mutex, NULL);
	pthread_cond_init(&port->read_cond, NULL);
	pthread_mutex_init(&port->write_mutex, NULL);
	pthread_cond_init(&port->write_cond, NULL);

	port->stop_requested = false;

	// Start threads
	if (pthread_create(&port->read_thread, NULL, serial_port_read_loop, port) != 0) {
		log_error("failed to create PTY read thread");
		serial_port_release(port);
		return -1;
	}
	if (pthread_create(&port->write_thread, NULL, serial_port_write_loop, port) != 0) {
		log_error("failed to create PTY write thread");
		port->stop_requested = true;
		pthread_join(port->read_thread, NULL);
		serial_port_release(port);
		return -1;
	}

	port->running = true;
	return 0;
}

//
// Write data to serial stream (from PTY)
//
// Called by serial stream to get data that was written to PTY.
// Thread-safe, blocks if no data available.
//

int serial_port_write(const uint8_t* data, size_t len) {
	serial_port_t* port = &g_serial_port;
	if (!port->running) return -1;

	// Buffer data for PTY write thread
	pthread_mutex_lock(&port->write_mutex);

	// Check space
	if (port->write_buffer_len + len > port->write_buffer_size) {
		pthread_mutex_unlock(&port->write_mutex);
		return -1;  // Buffer full
	}

	// Append data
	memcpy(port->write_buffer + port->write_buffer_len, data, len);
	port->write_buffer_len += len;
	pthread_cond_signal(&port->write_cond);  // Wake write thread

	pthread_mutex_unlock(&port->write_mutex);
	return 0;
}

//
// Read data from PTY (to serial stream)
//
// Called by serial stream to read data from PTY.
// Thread-safe, blocks with timeout if no data available.
// Returns number of bytes read, 0 on timeout, -1 on error.
//

int serial_port_read(uint8_t* data, size_t max_len, uint32_t timeout_ms) {
	serial_port_t* port = &g_serial_port;
	if (!port->running) return -1;

	pthread_mutex_lock(&port->read_mutex);

	// Calculate timeout
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec  += timeout_ms / 1000;
	ts.tv_nsec += (timeout_ms % 1000) * 1000000;
	if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }

	// Wait for data (with timeout)
	while (port->read_buffer_len == 0 && !port->stop_requested) {
		int result = pthread_cond_timedwait(&port->read_cond, &port->read_mutex, &ts);
		if (result == ETIMEDOUT) {
			pthread_mutex_unlock(&port->read_mutex);
			return 0;  // Timeout
		}
	}

	if (port->stop_requested) {
		pthread_mutex_unlock(&port->read_mutex);
		return -1;  // Stopping
	}

	// Read data from buffer
	size_t to_read = port->read_buffer_len < max_len ? port->read_buffer_len : max_len;
	memcpy(data, port->read_buffer, to_read);

	// Remove from buffer
	memmove(port->read_buffer, port->read_buffer + to_read,
	        port->read_buffer_len - to_read);
	port->read_buffer_len -= to_read;

	pthread_mutex_unlock(&port->read_mutex);
	return (int)to_read;
}

//
// Deinitialize serial port
//
// Stops threads, closes PTY, frees buffers, removes symlink.
//

void serial_port_deinit(void) {
	serial_port_t* port = &g_serial_port;

	log_debug("serial_port_deinit: enter, running=%d", port->running);
	if (!port->running) return;

	// Set stop flag and wake all threads
	pthread_mutex_lock(&port->write_mutex);
	port->stop_requested = true;
	pthread_cond_broadcast(&port->write_cond);
	pthread_mutex_unlock(&port->write_mutex);

	pthread_mutex_lock(&port->read_mutex);
	pthread_cond_broadcast(&port->read_cond);
	pthread_mutex_unlock(&port->read_mutex);

	// Both threads see stop_requested within 200ms. The fds are closed after
	// the join: closed earlier, a number could be reused under the threads.
    log_debug("serial_port_deinit: joining read thread");
    pthread_join(port->read_thread, NULL);
    log_debug("serial_port_deinit: joining write thread");
    pthread_join(port->write_thread, NULL);
    log_debug("serial_port_deinit: threads joined");

    serial_port_release(port);

    pthread_mutex_destroy(&port->read_mutex);
    pthread_cond_destroy(&port->read_cond);
    pthread_mutex_destroy(&port->write_mutex);
    pthread_cond_destroy(&port->write_cond);

    port->running = false;
    log_debug("serial_port_deinit: done");
}
