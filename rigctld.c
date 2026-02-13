#include "rigctld.h"
#include <stdio.h>
#include "civcontrol.h"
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

// Send string to client
static int rigctld_send(rigctld_server_t* server, const char* str) {
    size_t len = strlen(str);
    ssize_t sent = write(server->client_fd, str, len);
    return (sent == (ssize_t)len) ? 0 : -1;
}

// Send reply code
static int rigctld_send_reply_code(rigctld_server_t* server, int code) {
    char buf[32];
    snprintf(buf, sizeof(buf), "RPRT %d\n", code);
    return rigctld_send(server, buf);
}

// Process rigctld command
static bool rigctld_process_cmd(rigctld_server_t* server, const char* cmd) {
    char response[4096];
    char* tokens[10];
    int token_count = 0;
    
    // Tokenize command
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
    int result = RIGCTLD_NO_ERROR;
    
    // Process commands
    if (strcmp(cmd, "\\chk_vfo") == 0) {
        rigctld_send(server, "0\n");
        
    } else if (strcmp(cmd, "\\dump_state") == 0) {
        // Send capabilities - simplified version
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
        // Get frequency
        snprintf(response, sizeof(response), "%u\n", g_civ_control.freq);
        rigctld_send(server, response);
        
    } else if ((strcmp(tokens[0], "F") == 0 || strcmp(tokens[0], "\\set_freq") == 0) && token_count >= 2) {
        // Set frequency
        uint32_t freq = (uint32_t)atof(tokens[1]);
        if (civ_control_set_main_vfo_freq(freq) == 0) {
            rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        } else {
            rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);
        }
        
    } else if (strcmp(cmd, "m") == 0 || strcmp(cmd, "\\get_mode") == 0) {
        // Get mode
        // TODO: Get from g_civ_control
        rigctld_send(server, "USB\n3000\n");
        
    } else if ((strcmp(tokens[0], "M") == 0 || strcmp(tokens[0], "\\set_mode") == 0) && token_count >= 3) {
        // Set mode
        // TODO: Parse mode and width, call civ_control functions
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        
    } else if (strcmp(cmd, "t") == 0 || strcmp(cmd, "\\get_ptt") == 0) {
        // Get PTT
        snprintf(response, sizeof(response), "%d\n", g_civ_control.ptt ? 1 : 0);
        rigctld_send(server, response);
        
    } else if ((strcmp(tokens[0], "T") == 0 || strcmp(tokens[0], "\\set_ptt") == 0) && token_count >= 2) {
        // Set PTT
        bool enable = (atoi(tokens[1]) != 0);
        if (civ_control_set_ptt(enable) == 0) {
            rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        } else {
            rigctld_send_reply_code(server, RIGCTLD_INVALID_PARAM);
        }
        
    } else if ((strcmp(tokens[0], "V") == 0 || strcmp(tokens[0], "\\set_vfo") == 0) && token_count >= 2) {
        // Set VFO
        if (strcmp(tokens[1], "VFOB") == 0) {
            civ_control_set_vfo(1);
        } else {
            civ_control_set_vfo(0);
        }
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        
    } else if (strcmp(cmd, "s") == 0 || strcmp(cmd, "\\get_split_vfo") == 0) {
        // Get split
        snprintf(response, sizeof(response), "%d\n%s\n",
                 g_civ_control.split_mode == SPLIT_MODE_ON ? 1 : 0,
                 g_civ_control.vfo_b_active ? "VFOA" : "VFOB");
        rigctld_send(server, response);
        
    } else if ((strcmp(tokens[0], "S") == 0 || strcmp(tokens[0], "\\set_split_vfo") == 0) && token_count >= 2) {
        // Set split
        split_mode_t mode = atoi(tokens[1]) ? SPLIT_MODE_ON : SPLIT_MODE_OFF;
        civ_control_set_split(mode);
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        
    } else if (strcmp(cmd, "i") == 0 || strcmp(cmd, "\\get_split_freq") == 0) {
        // Get sub VFO frequency
        snprintf(response, sizeof(response), "%u\n", g_civ_control.sub_freq);
        rigctld_send(server, response);
        
    } else if ((strcmp(tokens[0], "I") == 0 || strcmp(tokens[0], "\\set_split_freq") == 0) && token_count >= 2) {
        // Set sub VFO frequency
        uint32_t freq = (uint32_t)atof(tokens[1]);
        civ_control_set_sub_vfo_freq(freq);
        rigctld_send_reply_code(server, RIGCTLD_NO_ERROR);
        
    } else if (strcmp(cmd, "x") == 0 || strcmp(cmd, "\\get_split_mode") == 0) {
        // Get sub VFO mode
        // TODO: Get from g_civ_control
        rigctld_send(server, "USB\n3000\n");
        
    } else if (strcmp(cmd, "v") == 0) {
        // VFO command - ignored
        rigctld_send_reply_code(server, RIGCTLD_UNSUPPORTED_CMD);
        
    } else {
        // Unknown command
        log_error("unknown rigctld command: %s", cmd);
        rigctld_send_reply_code(server, RIGCTLD_UNSUPPORTED_CMD);
    }
    
    free(cmd_copy);
    return close_connection;
}

// Client handler thread
static void* rigctld_client_handler(void* arg) {
    rigctld_server_t* server = (rigctld_server_t*)arg;
    
    struct sockaddr_in addr;
    socklen_t addr_len = sizeof(addr);
    getpeername(server->client_fd, (struct sockaddr*)&addr, &addr_len);
    
    char addr_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &addr.sin_addr, addr_str, sizeof(addr_str));
    
    log_print("rigctld client %s:%d connected", addr_str, ntohs(addr.sin_port));
    
    // Read loop
    char buffer[1024];
    char line_buffer[1024];
    size_t line_len = 0;
    
    while (!server->stop_requested) {
        ssize_t n = read(server->client_fd, buffer, sizeof(buffer));
        
        if (n <= 0) {
            break;
        }
        
        // Process byte by byte looking for newlines
        for (ssize_t i = 0; i < n; i++) {
            char c = buffer[i];
            
            if (c == '\n' || c == '\r') {
                if (line_len > 0) {
                    line_buffer[line_len] = '\0';
                    
                    bool close = rigctld_process_cmd(server, line_buffer);
                    
                    line_len = 0;
                    
                    if (close) {
                        goto cleanup;
                    }
                }
            } else if (line_len < sizeof(line_buffer) - 1) {
                line_buffer[line_len++] = c;
            }
        }
    }
    
cleanup:
    log_print("rigctld client %s:%d disconnected", addr_str, ntohs(addr.sin_port));
    
    close(server->client_fd);
    server->client_fd = -1;
    server->client_connected = false;
    
    return NULL;
}

// Listen loop thread
static void* rigctld_listen_loop(void* arg) {
    rigctld_server_t* server = (rigctld_server_t*)arg;
    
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
            log_error("rigctld accept error: %s", strerror(errno));
            break;
        }
        
        // Disconnect previous client
        if (server->client_fd >= 0) {
            close(server->client_fd);
        }
        
        // Store new client
        server->client_fd = client_fd;
        server->client_connected = true;
        
        // Handle client in thread
        pthread_create(&server->client_thread, NULL, rigctld_client_handler, server);
        pthread_detach(server->client_thread);
    }
    
    return NULL;
}

// Initialize rigctld server
int rigctld_init_if_needed(void) {
    rigctld_server_t* server = &g_rigctld_server;
    
    if (server->running) {
        return 0;
    }
    
    // Create socket
    server->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server->listen_fd < 0) {
        log_error("rigctld socket creation failed: %s", strerror(errno));
        return -1;
    }
    
    // Set socket options
    int opt = 1;
    setsockopt(server->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
    // Bind
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(RIGCTLD_PORT);
    
    if (bind(server->listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        log_error("rigctld bind failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }
    
    // Listen
    if (listen(server->listen_fd, 1) < 0) {
        log_error("rigctld listen failed: %s", strerror(errno));
        close(server->listen_fd);
        return -1;
    }
    
    log_print("starting internal rigctld on TCP port %d", RIGCTLD_PORT);
    
    // Initialize mutex
    pthread_mutex_init(&server->mutex, NULL);
    
    // Start listen thread
    server->stop_requested = false;
    server->running = true;
    server->client_fd = -1;
    
    if (pthread_create(&server->listen_thread, NULL, rigctld_listen_loop, server) != 0) {
        log_error("failed to create rigctld listen thread");
        close(server->listen_fd);
        return -1;
    }
    
    return 0;
}

// Deinitialize rigctld server
void rigctld_deinit(void) {
    rigctld_server_t* server = &g_rigctld_server;
    
    if (!server->running) {
        return;
    }
    
    server->stop_requested = true;
    
    // Close listen socket (will break accept)
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    
    // Disconnect client
    if (server->client_fd >= 0) {
        close(server->client_fd);
    }
    
    // Join listen thread
    pthread_join(server->listen_thread, NULL);
    
    // Destroy mutex
    pthread_mutex_destroy(&server->mutex);
    
    server->running = false;
}
