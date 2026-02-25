#ifndef KAPPANHANG_SERIAL_TCP_SERVER_H
#define KAPPANHANG_SERIAL_TCP_SERVER_H

#include <stdbool.h>
#include <pthread.h>
#include <stdint.h>

#define SERIAL_TCP_PORT 4533

typedef struct serial_tcp_server {
    int listen_fd;
    int client_fd;
    bool client_connected;
    bool client_thread_running;

    pthread_t listen_thread;
    pthread_t client_thread;
    bool running;
    bool stop_requested;

    pthread_mutex_t client_mutex;
    pthread_cond_t from_client_cond;
    pthread_cond_t to_client_cond;

    uint8_t* from_client_buffer;
    size_t from_client_len;
    size_t from_client_size;

    uint8_t* to_client_buffer;
    size_t to_client_len;
    size_t to_client_size;

} serial_tcp_server_t;

extern serial_tcp_server_t g_serial_tcp_server;

int serial_tcp_server_init_if_needed(void);
void serial_tcp_server_deinit(void);
bool serial_tcp_server_is_client_connected(void);
int serial_tcp_server_write_to_client(const uint8_t* data, size_t len);
int serial_tcp_server_read_from_client(uint8_t* data, size_t max_len, uint32_t timeout_ms);

#endif // KAPPANHANG_SERIAL_TCP_SERVER_H
