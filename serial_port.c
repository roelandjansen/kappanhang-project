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

serial_port_t g_serial_port = {0};

static int serial_port_open_pty(serial_port_t* port) {
    // Open master in non-blocking mode — prevents write() from blocking when
    // PTY buffer is full (e.g. no reader on slave side during shutdown)
    port->master_fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (port->master_fd < 0) {
        log_error("failed to open PTY master: %s", strerror(errno));
        return -1;
    }
    if (grantpt(port->master_fd) < 0) {
        log_error("grantpt failed: %s", strerror(errno));
        close(port->master_fd);
        return -1;
    }
    if (unlockpt(port->master_fd) < 0) {
        log_error("unlockpt failed: %s", strerror(errno));
        close(port->master_fd);
        return -1;
    }
    char* pts = ptsname(port->master_fd);
    if (!pts) {
        log_error("ptsname failed: %s", strerror(errno));
        close(port->master_fd);
        return -1;
    }
    port->pts_name = strdup(pts);
    port->slave_fd = open(port->pts_name, O_RDWR | O_NOCTTY);
    if (port->slave_fd < 0) {
        log_error("failed to open PTY slave: %s", strerror(errno));
        free(port->pts_name);
        close(port->master_fd);
        return -1;
    }
    struct termios tty;
    tcgetattr(port->master_fd, &tty);
    cfmakeraw(&tty);
    tcsetattr(port->master_fd, TCSANOW, &tty);
    tcgetattr(port->slave_fd, &tty);
    cfmakeraw(&tty);
    tcsetattr(port->slave_fd, TCSANOW, &tty);
    return 0;
}

static void* serial_port_read_loop(void* arg) {
    serial_port_t* port = (serial_port_t*)arg;
    uint8_t buffer[MAX_SERIAL_FRAME_LENGTH];

    while (!port->stop_requested) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(port->master_fd, &rfds);

        struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };  // 200ms

        int ret = select(port->master_fd + 1, &rfds, NULL, NULL, &tv);
        if (ret < 0) {
            if (errno == EINTR) continue;
            if (!port->stop_requested)
                log_error("PTY select error: %s", strerror(errno));
            break;
        }
        if (ret == 0) continue;  // timeout, check stop_requested

        ssize_t n = read(port->master_fd, buffer, sizeof(buffer));
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            if (!port->stop_requested)
                log_error("PTY read error: %s", strerror(errno));
            break;
        }
        if (n == 0) continue;

        pthread_mutex_lock(&port->read_mutex);
        if (port->read_buffer_len + (size_t)n > port->read_buffer_size) {
            size_t drop = (port->read_buffer_len + n) - port->read_buffer_size;
            memmove(port->read_buffer, port->read_buffer + drop,
                    port->read_buffer_len - drop);
            port->read_buffer_len -= drop;
        }
        memcpy(port->read_buffer + port->read_buffer_len, buffer, n);
        port->read_buffer_len += n;
        pthread_cond_signal(&port->read_cond);
        pthread_mutex_unlock(&port->read_mutex);
    }

    log_debug("serial_port_read_loop: exiting");
    return NULL;
}

static void* serial_port_write_loop(void* arg) {
    serial_port_t* port = (serial_port_t*)arg;

    while (1) {
        pthread_mutex_lock(&port->write_mutex);
        while (port->write_buffer_len == 0 && !port->stop_requested)
            pthread_cond_wait(&port->write_cond, &port->write_mutex);
        if (port->stop_requested) {
            pthread_mutex_unlock(&port->write_mutex);
            break;
        }
        size_t to_write = port->write_buffer_len;
        uint8_t* data = malloc(to_write);
        memcpy(data, port->write_buffer, to_write);
        port->write_buffer_len = 0;
        pthread_mutex_unlock(&port->write_mutex);

        size_t written = 0;
        while (written < to_write && !port->stop_requested) {
            ssize_t n = write(port->master_fd, data + written, to_write - written);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) { usleep(1000); continue; }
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

int serial_port_init_if_needed(const char* dev_name) {
    serial_port_t* port = &g_serial_port;

    if (port->running) {
        pthread_mutex_lock(&port->read_mutex);
        port->read_buffer_len = 0;
        pthread_mutex_unlock(&port->read_mutex);
        return 0;
    }

    if (serial_port_open_pty(port) < 0)
        return -1;

    port->symlink = malloc(256);
    snprintf(port->symlink, 256, "/tmp/kappanhang-%s.pty", dev_name);
    unlink(port->symlink);
    if (symlink(port->pts_name, port->symlink) < 0) {
        log_error("failed to create symlink: %s", strerror(errno));
        free(port->symlink);
        port->symlink = NULL;
    }

    log_print("opened %s as %s", port->pts_name,
              port->symlink ? port->symlink : "(no symlink)");

    port->read_buffer_size = 64 * 1024;
    port->read_buffer = malloc(port->read_buffer_size);
    port->read_buffer_len = 0;

    port->write_buffer_size = 64 * 1024;
    port->write_buffer = malloc(port->write_buffer_size);
    port->write_buffer_len = 0;

    pthread_mutex_init(&port->read_mutex, NULL);
    pthread_cond_init(&port->read_cond, NULL);
    pthread_mutex_init(&port->write_mutex, NULL);
    pthread_cond_init(&port->write_cond, NULL);

    port->stop_requested = false;
    port->running = true;

    pthread_create(&port->read_thread, NULL, serial_port_read_loop, port);
    pthread_create(&port->write_thread, NULL, serial_port_write_loop, port);

    return 0;
}

int serial_port_write(const uint8_t* data, size_t len) {
    serial_port_t* port = &g_serial_port;
    if (!port->running) return -1;

    pthread_mutex_lock(&port->write_mutex);
    if (port->write_buffer_len + len > port->write_buffer_size) {
        pthread_mutex_unlock(&port->write_mutex);
        return -1;
    }
    memcpy(port->write_buffer + port->write_buffer_len, data, len);
    port->write_buffer_len += len;
    pthread_cond_signal(&port->write_cond);
    pthread_mutex_unlock(&port->write_mutex);
    return 0;
}

int serial_port_read(uint8_t* data, size_t max_len, uint32_t timeout_ms) {
    serial_port_t* port = &g_serial_port;
    if (!port->running) return -1;

    pthread_mutex_lock(&port->read_mutex);

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }

    while (port->read_buffer_len == 0 && !port->stop_requested) {
        int result = pthread_cond_timedwait(&port->read_cond, &port->read_mutex, &ts);
        if (result == ETIMEDOUT) {
            pthread_mutex_unlock(&port->read_mutex);
            return 0;
        }
    }
    if (port->stop_requested) {
        pthread_mutex_unlock(&port->read_mutex);
        return -1;
    }

    size_t to_read = port->read_buffer_len < max_len ? port->read_buffer_len : max_len;
    memcpy(data, port->read_buffer, to_read);
    memmove(port->read_buffer, port->read_buffer + to_read,
            port->read_buffer_len - to_read);
    port->read_buffer_len -= to_read;
    pthread_mutex_unlock(&port->read_mutex);
    return (int)to_read;
}

void serial_port_deinit(void) {
    serial_port_t* port = &g_serial_port;

    log_debug("serial_port_deinit: enter, running=%d", port->running);
    if (!port->running) return;

    // Set stop flag under write mutex to avoid missed wakeup
    pthread_mutex_lock(&port->write_mutex);
    port->stop_requested = true;
    pthread_cond_broadcast(&port->write_cond);
    pthread_mutex_unlock(&port->write_mutex);

    pthread_mutex_lock(&port->read_mutex);
    pthread_cond_broadcast(&port->read_cond);
    pthread_mutex_unlock(&port->read_mutex);

    // Close fds — unblocks select() and read() in read thread (EBADF)
    log_debug("serial_port_deinit: closing fds master=%d slave=%d",
              port->master_fd, port->slave_fd);
    if (port->master_fd >= 0) { close(port->master_fd); port->master_fd = -1; }
    if (port->slave_fd >= 0)  { close(port->slave_fd);  port->slave_fd  = -1; }

    log_debug("serial_port_deinit: joining read thread");
    pthread_join(port->read_thread, NULL);
    log_debug("serial_port_deinit: joining write thread");
    pthread_join(port->write_thread, NULL);
    log_debug("serial_port_deinit: threads joined");

    if (port->symlink)      { unlink(port->symlink); free(port->symlink); port->symlink = NULL; }
    if (port->pts_name)     { free(port->pts_name);  port->pts_name  = NULL; }
    if (port->read_buffer)  { free(port->read_buffer);  port->read_buffer  = NULL; }
    if (port->write_buffer) { free(port->write_buffer); port->write_buffer = NULL; }

    pthread_mutex_destroy(&port->read_mutex);
    pthread_cond_destroy(&port->read_cond);
    pthread_mutex_destroy(&port->write_mutex);
    pthread_cond_destroy(&port->write_cond);

    port->running = false;
    log_debug("serial_port_deinit: done");
}
