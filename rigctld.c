#include "rigctld.h"
#include <stdio.h>
#include "args.h"
#include "civ_control.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ctype.h>

rigctld_server_t g_rigctld_server = {0};

static int rigctld_send(rigctld_server_t* server, const char* str) {
    size_t len = strlen(str);
    ssize_t sent = write(server->client_fd, str, len);
    return (sent == (ssize_t)len) ? 0 : -1;
}

static int rigctld_send_reply_code(rigctld_server_t* server, int code) {
    char buf[32];
    snprintf(buf, sizeof(buf), "RPRT %d\n", code);
    return rigctld_send(server, buf);
}

static bool rigctld_process_cmd(rigctld_server_t* server, const char* cmd) {
    char response[4096];
    char* tokens[10];
    int token_count = 0;

    char* cmd_copy = strdup(cmd);
    char* token = strtok(cmd_copy, " \t");
    while (token && token_count < 10) {
        tokens[token_count++] = token;
        token = strtok(NULL, " \t");
    }

    if (token_count == 0) {
        free(cmd_copy);
        return false;
    }

    bool close_connection = false;

    if (strcmp(cmd, "\\chk_vfo") == 0) {
        rigctld_send(server, "0\n");

    } else if (strcmp(cmd, "\\dump_state") == 0) {
        rigctld_send(server,
            "1\n3085\n0\n"
            "30000.000000 199999999.000000 0x1401dbf -1 -1 0x10000003 0x1\n"
            "0 0 0 0 0 0 0\n"
            "0x401dbf 100\n0x401dbf 500\n0x401dbf 1000\n"
            "0 0\n9999\n9999\n0\n0\n1 2\n20\n"
            "vfo_ops=0x81f\nptt_type=0x1\ntargetable_vfo=0x0\ndone\n");

    } else if (strcmp(cmd, "q") == 0) {
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        close_connection = true;

    } else if (strcmp(cmd, "f") == 0 || strcmp(cmd, "\\get_freq") == 0) {
        snprintf(response, sizeof(response), "%u\n", g_civ_control.freq);
        rigctld_send(server, response);

    } else if ((strcmp(tokens[0], "F") == 0 || strcmp(tokens[0], "\\set_freq") == 0) && token_count >= 2) {
        uint32_t freq = (uint32_t)atof(tokens[1]);
        if (civ_control_set_main_vfo_freq(freq) == 0)
            rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        else
            rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);

    } else if (strcmp(cmd, "m") == 0 || strcmp(cmd, "\\get_mode") == 0) {
        rigctld_send(server, "USB\n3000\n");

    } else if ((strcmp(tokens[0], "M") == 0 || strcmp(tokens[0], "\\set_mode") == 0) && token_count >= 3) {
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);

    } else if (strcmp(cmd, "t") == 0 || strcmp(cmd, "\\get_ptt") == 0) {
        snprintf(response, sizeof(response), "%d\n", g_civ_control.ptt ? 1 : 0);
        rigctld_send(server, response);

    } else if ((strcmp(tokens[0], "T") == 0 || strcmp(tokens[0], "\\set_ptt") == 0) && token_count >= 2) {
        bool enable = (atoi(tokens[1]) != 0);
        if (civ_control_set_ptt(enable) == 0)
            rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        else
            rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);

    } else if ((strcmp(tokens[0], "V") == 0 || strcmp(tokens[0], "\\set_vfo") == 0) && token_count >= 2) {
        civ_control_set_vfo(strcmp(tokens[1], "VFOB") == 0 ? 1 : 0);
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);

    } else if (strcmp(cmd, "s") == 0 || strcmp(cmd, "\\get_split_vfo") == 0) {
        snprintf(response, sizeof(response), "%d\n%s\n",
                 g_civ_control.split_mode == SPLIT_MODE_ON ? 1 : 0,
                 g_civ_control.vfo_b_active ? "VFOA" : "VFOB");
        rigctld_send(server, response);

    } else if ((strcmp(tokens[0], "S") == 0 || strcmp(tokens[0], "\\set_split_vfo") == 0) && token_count >= 2) {
        civ_control_set_split(atoi(tokens[1]) ? SPLIT_MODE_ON : SPLIT_MODE_OFF);
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);

    } else if (strcmp(cmd, "i") == 0 || strcmp(cmd, "\\get_split_freq") == 0) {
        snprintf(response, sizeof(response), "%u\n", g_civ_control.sub_freq);
        rigctld_send(server, response);

    } else if ((strcmp(tokens[0], "I") == 0 || strcmp(tokens[0], "\\set_split_freq") == 0) && token_count >= 2) {
        civ_control_set_sub_vfo_freq((uint32_t)atof(tokens[1]));
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);

    } else if (strcmp(cmd, "x") == 0 || strcmp(cmd, "\\get_split_mode") == 0) {
        rigctld_send(server, "USB\n3000\n");

    } else if (strcmp(cmd, "v") == 0) {
        rigctld_send_reply_code(server, RIGCTLD_UNSUPPORTED_CMD);

    } else {
        log_error("unknown rigctld command: %s", cmd);
        rigctld_send_reply_code(server, RIGCTLD_UNSUPPORTED_CMD);
    }

    free(cmd_copy);
    return close_connection;
}

static void* rigctld_client_handler(void* arg) {
    rigctld_server_t* server = (rigctld_server_t*)arg;

    struct sockaddr_in addr;
    socklen_t addr_len = sizeof(addr);
    getpeername(server->client_fd, (struct sockaddr*)&addr, &addr_len);

    char addr_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &addr.sin_addr, addr_str, sizeof(addr_str));
    log_print("rigctld client %s:%d connected", addr_str, ntohs(addr.sin_port));

    char buffer[1024];
    char line_buffer[1024];
    size_t line_len = 0;

    while (!server->stop_requested) {
        ssize_t n = read(server->client_fd, buffer, sizeof(buffer));
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                continue;  // timeout, check stop_requested
            break;
        }

        for (ssize_t i = 0; i < n; i++) {
            char c = buffer[i];
            if (c == '\n' || c == '\r') {
                if (line_len > 0) {
                    line_buffer[line_len] = '\0';
                    bool close = rigctld_process_cmd(server, line_buffer);
                    line_len = 0;
                    if (close) goto cleanup;
                }
            } else if (line_len < sizeof(line_buffer) - 1) {
                line_buffer[line_len++] = c;
            }
        }
    }

cleanup:
    log_print("rigctld client %s:%d disconnected", addr_str, ntohs(addr.sin_port));

    pthread_mutex_lock(&server->mutex);
    if (server->client_fd >= 0) {
        close(server->client_fd);
        server->client_fd = -1;
    }
    server->client_connected = false;
    server->client_thread_running = false;
    pthread_mutex_unlock(&server->mutex);

    return NULL;
}

static void* rigctld_listen_loop(void* arg) {
    rigctld_server_t* server = (rigctld_server_t*)arg;

    while (!server->stop_requested) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);

        int client_fd = accept(server->listen_fd,
                               (struct sockaddr*)&client_addr, &addr_len);
        if (client_fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            if (!server->stop_requested)
                log_error("rigctld accept error: %s", strerror(errno));
            break;
        }

        // Set read timeout on client socket so client_handler can notice stop_requested
        struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };  // 200ms
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        pthread_mutex_lock(&server->mutex);

        // Wait for previous client thread to finish before accepting a new one
        if (server->client_thread_running) {
            pthread_mutex_unlock(&server->mutex);
            pthread_join(server->client_thread, NULL);
            pthread_mutex_lock(&server->mutex);
            server->client_thread_running = false;
        }

        // Close previous client fd if still open (shouldn't happen, but be safe)
        if (server->client_fd >= 0) {
            close(server->client_fd);
        }

        server->client_fd = client_fd;
        server->client_connected = true;
        server->client_thread_running = true;

        pthread_mutex_unlock(&server->mutex);

        if (pthread_create(&server->client_thread, NULL, rigctld_client_handler, server) != 0) {
            log_error("failed to create rigctld client thread");
            pthread_mutex_lock(&server->mutex);
            close(server->client_fd);
            server->client_fd = -1;
            server->client_connected = false;
            server->client_thread_running = false;
            pthread_mutex_unlock(&server->mutex);
        }
    }

    return NULL;
}

int rigctld_init_if_needed(void) {
    rigctld_server_t* server = &g_rigctld_server;

    if (server->running) return 0;

    server->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server->listen_fd < 0) {
        log_error("rigctld socket creation failed: %s", strerror(errno));
        return -1;
    }

    int opt = 1;
    setsockopt(server->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(args_rigctld_port);

    if (bind(server->listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        log_error("rigctld bind failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }

    if (listen(server->listen_fd, 1) < 0) {
        log_error("rigctld listen failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }

    // Set accept() timeout so listen thread wakes up periodically to check stop_requested
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };  // 200ms
    setsockopt(server->listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    log_print("starting internal rigctld on TCP port %d", args_rigctld_port);

    pthread_mutex_init(&server->mutex, NULL);

    server->stop_requested = false;
    server->running = true;
    server->client_fd = -1;
    server->client_thread_running = false;

    if (pthread_create(&server->listen_thread, NULL, rigctld_listen_loop, server) != 0) {
        log_error("failed to create rigctld listen thread");
        close(server->listen_fd);
        server->running = false;
        return -1;
    }

    return 0;
}

void rigctld_deinit(void) {
    rigctld_server_t* server = &g_rigctld_server;

    if (!server->running) return;

    log_debug("rigctld_deinit: start");

    server->stop_requested = true;

    // Shut down and close listen socket to unblock accept()
    if (server->listen_fd >= 0) {
        shutdown(server->listen_fd, SHUT_RDWR);
        close(server->listen_fd);
        server->listen_fd = -1;
    }

    // Join listen thread
    pthread_join(server->listen_thread, NULL);
    log_debug("rigctld_deinit: listen thread joined");

    // Close client socket to unblock read() in client handler
    pthread_mutex_lock(&server->mutex);
    if (server->client_fd >= 0) {
        close(server->client_fd);
        server->client_fd = -1;
    }
    bool need_join = server->client_thread_running;
    pthread_mutex_unlock(&server->mutex);

    // Join client thread if running
    if (need_join) {
        pthread_join(server->client_thread, NULL);
        log_debug("rigctld_deinit: client thread joined");
    }

    pthread_mutex_destroy(&server->mutex);

    server->running = false;
    log_debug("rigctld_deinit: done");
}
