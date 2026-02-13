#include "serial_tcp_server.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define MAX_SERIAL_FRAME_LENGTH 1024

serial_tcp_server_t g_serial_tcp_server = {0};

// Check if client connected
bool serial_tcp_server_is_client_connected(void) {
    pthread_mutex_lock(&g_serial_tcp_server.client_mutex);
    bool connected = g_serial_tcp_server.client_connected;
    pthread_mutex_unlock(&g_serial_tcp_server.client_mutex);
    return connected;
}

// Disconnect client
static void disconnect_client(serial_tcp_server_t* server) {
    if (server->client_fd >= 0) {
        close(server->client_fd);
        server->client_fd = -1;
    }
}

// Client write loop
static void* client_write_loop(void* arg) {
    serial_tcp_server_t* server = (serial_tcp_server_t*)arg;
    
    while (!server->stop_requested && server->client_connected) {
        pthread_mutex_lock(&server->client_mutex);
        
        // Wait for data
        while (server->to_client_len == 0 && !server->stop_requested && 
               server->client_connected) {
            pthread_cond_wait(&server->to_client_cond, &server->client_mutex);
        }
        
        if (server->stop_requested || !server->client_connected) {
            pthread_mutex_unlock(&server->client_mutex);
            break;
        }
        
        // Get data
        size_t len = server->to_client_len;
        uint8_t* data = malloc(len);
        memcpy(data, server->to_client_buffer, len);
        server->to_client_len = 0;
        
        pthread_mutex_unlock(&server->client_mutex);
        
        // Write to client
        size_t written = 0;
        while (written < len && server->client_connected) {
            ssize_t n = write(server->client_fd, data + written, len - written);
            
            if (n < 0) {
                if (errno != EAGAIN && errno != EINTR) {
                    log_error("client write error: %s", strerror(errno));
                    server->client_connected = false;
                    break;
                }
                usleep(1000);
                continue;
            }
            
            written += n;
        }
        
        free(data);
    }
    
    return NULL;
}

// Client handler thread
static void* client_handler(void* arg) {
    serial_tcp_server_t* server = (serial_tcp_server_t*)arg;
    
    pthread_mutex_lock(&server->client_mutex);
    server->client_connected = true;
    pthread_mutex_unlock(&server->client_mutex);
    
    struct sockaddr_in addr;
    socklen_t addr_len = sizeof(addr);
    getpeername(server->client_fd, (struct sockaddr*)&addr, &addr_len);
    
    char addr_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &addr.sin_addr, addr_str, sizeof(addr_str));
    
    log_print("serial TCP client %s:%d connected", addr_str, ntohs(addr.sin_port));
    
    // Start write loop
    pthread_t write_thread;
    pthread_create(&write_thread, NULL, client_write_loop, server);
    
    // Read loop
    uint8_t buffer[MAX_SERIAL_FRAME_LENGTH];
    
    while (server->client_connected && !server->stop_requested) {
        ssize_t n = read(server->client_fd, buffer, sizeof(buffer));
        
        if (n <= 0) {
            if (n < 0 && errno != EAGAIN && errno != EINTR) {
                log_error("client read error: %s", strerror(errno));
            }
            break;
        }
        
        // Add to from_client buffer
        pthread_mutex_lock(&server->client_mutex);
        
        if (server->from_client_len + n > server->from_client_size) {
            // Buffer full - drop oldest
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
    
    // Cleanup
    pthread_mutex_lock(&server->client_mutex);
    server->client_connected = false;
    pthread_cond_broadcast(&server->to_client_cond);
    pthread_mutex_unlock(&server->client_mutex);
    
    pthread_join(write_thread, NULL);
    
    log_print("serial TCP client %s:%d disconnected", addr_str, ntohs(addr.sin_port));
    
    disconnect_client(server);
    
    return NULL;
}

// Listen loop thread
static void* listen_loop(void* arg) {
    serial_tcp_server_t* server = (serial_tcp_server_t*)arg;
    
    while (!server->stop_requested) {
        // Wait for client
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        
        int client_fd = accept(server->listen_fd, 
                              (struct sockaddr*)&client_addr, &addr_len);
        
        if (client_fd < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            log_error("accept error: %s", strerror(errno));
            break;
        }
        
        // Disconnect previous client
        disconnect_client(server);
        
        // Store new client
        server->client_fd = client_fd;
        
        // Handle client in thread
        pthread_create(&server->client_thread, NULL, client_handler, server);
        pthread_detach(server->client_thread);
    }
    
    return NULL;
}

// Initialize TCP server
int serial_tcp_server_init_if_needed(void) {
    serial_tcp_server_t* server = &g_serial_tcp_server;
    
    if (server->running) {
        // Already initialized - drain old data
        pthread_mutex_lock(&server->client_mutex);
        server->from_client_len = 0;
        pthread_mutex_unlock(&server->client_mutex);
        return 0;
    }
    
    // Create socket
    server->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server->listen_fd < 0) {
        log_error("socket creation failed: %s", strerror(errno));
        return -1;
    }
    
    // Set socket options
    int opt = 1;
    setsockopt(server->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
    // Bind
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(SERIAL_TCP_PORT);
    
    if (bind(server->listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        log_error("bind failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }
    
    // Listen
    if (listen(server->listen_fd, 1) < 0) {
        log_error("listen failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }
    
    log_print("exposing serial port on TCP port %d", SERIAL_TCP_PORT);
    
    // Allocate buffers
    server->from_client_size = 64 * 1024;
    server->from_client_buffer = malloc(server->from_client_size);
    server->from_client_len = 0;
    
    server->to_client_size = 64 * 1024;
    server->to_client_buffer = malloc(server->to_client_size);
    server->to_client_len = 0;
    
    // Initialize mutex
    pthread_mutex_init(&server->client_mutex, NULL);
    pthread_cond_init(&server->from_client_cond, NULL);
    pthread_cond_init(&server->to_client_cond, NULL);
    
    // Start listen thread
    server->stop_requested = false;
    server->running = true;
    server->client_fd = -1;
    
    pthread_create(&server->listen_thread, NULL, listen_loop, server);
    
    return 0;
}

// Write to client
int serial_tcp_server_write_to_client(const uint8_t* data, size_t len) {
    serial_tcp_server_t* server = &g_serial_tcp_server;
    
    if (!server->running || !server->client_connected) {
        return -1;
    }
    
    pthread_mutex_lock(&server->client_mutex);
    
    if (server->to_client_len + len > server->to_client_size) {
        // Buffer full
        pthread_mutex_unlock(&server->client_mutex);
        return -1;
    }
    
    memcpy(server->to_client_buffer + server->to_client_len, data, len);
    server->to_client_len += len;
    
    pthread_cond_signal(&server->to_client_cond);
    pthread_mutex_unlock(&server->client_mutex);
    
    return 0;
}

// Read from client
int serial_tcp_server_read_from_client(uint8_t* data, size_t max_len, uint32_t timeout_ms) {
    serial_tcp_server_t* server = &g_serial_tcp_server;
    
    if (!server->running) {
        return -1;
    }
    
    pthread_mutex_lock(&server->client_mutex);
    
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    
    // Wait for data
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
    
    // Get data
    size_t to_read = server->from_client_len;
    if (to_read > max_len) {
        to_read = max_len;
    }
    
    memcpy(data, server->from_client_buffer, to_read);
    
    memmove(server->from_client_buffer, server->from_client_buffer + to_read,
            server->from_client_len - to_read);
    server->from_client_len -= to_read;
    
    pthread_mutex_unlock(&server->client_mutex);
    
    return to_read;
}

// Deinitialize
void serial_tcp_server_deinit(void) {
    serial_tcp_server_t* server = &g_serial_tcp_server;
    
    if (!server->running) {
        return;
    }
    
    server->stop_requested = true;
    
    // Close listen socket (will break accept)
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    
    // Disconnect client
    disconnect_client(server);
    
    // Signal conditions
    pthread_cond_broadcast(&server->from_client_cond);
    pthread_cond_broadcast(&server->to_client_cond);
    
    // Join listen thread
    pthread_join(server->listen_thread, NULL);
    
    // Free buffers
    if (server->from_client_buffer) {
        free(server->from_client_buffer);
    }
    if (server->to_client_buffer) {
        free(server->to_client_buffer);
    }
    
    // Destroy mutex
    pthread_mutex_destroy(&server->client_mutex);
    pthread_cond_destroy(&server->from_client_cond);
    pthread_cond_destroy(&server->to_client_cond);
    
    server->running = false;
}
