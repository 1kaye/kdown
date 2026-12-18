#ifndef KDOWN_IPC_H
#define KDOWN_IPC_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>

#define IPC_MAX_CLIENTS      4
#define IPC_CLIENT_BUF_SIZE  16384
#define IPC_NATIVE_MAX_FRAME (1024u * 1024u)

typedef struct {
    char url[KDOWN_MAX_URL];
    char title[KDOWN_MAX_TITLE];
    char filename[KDOWN_MAX_TITLE];
    char kind[16]; /* "file", "media", "auto", or "" */
    char media[KDOWN_MAX_EXTRA_MEDIA][KDOWN_MAX_URL];
    size_t media_count;
} ipc_native_msg_t;

typedef struct {
    int fd;
    char buf[IPC_CLIENT_BUF_SIZE];
    size_t len;
} ipc_client_t;

typedef struct {
    int listen_fd;
    char sock_path[KDOWN_MAX_PATH];
    ipc_client_t clients[IPC_MAX_CLIENTS];
} ipc_server_t;

typedef void (*ipc_line_cb)(const char *line, void *user);

/* Socket path helper */
bool ipc_socket_path(char *buf, size_t cap);

/* Pure protocol helpers (unit/fuzz testable) */
bool ipc_parse_native_json(const char *json, size_t len, ipc_native_msg_t *out);
bool ipc_format_add_cmd(const ipc_native_msg_t *msg, char *buf, size_t cap,
                        size_t *out_len);
bool ipc_parse_line(const char *line, bool *is_raise, ipc_native_msg_t *out_add);

/* Firefox Native Messaging binary framing (4-byte native-endian uint32 + UTF-8 JSON) */
bool ipc_read_native_frame(int fd, char **out_buf, size_t *out_len);
bool ipc_write_native_frame(int fd, const char *json, size_t len);

/* Non-blocking Unix socket server (polled from main event loop) */
void ipc_server_reset(ipc_server_t *srv);
bool ipc_server_init(ipc_server_t *srv, const char *path_override);
void ipc_server_close(ipc_server_t *srv);
void ipc_server_accept(ipc_server_t *srv);
void ipc_server_read_client(ipc_server_t *srv, int slot, ipc_line_cb cb, void *user);

/* Client send & auto-launch helper */
bool ipc_send_line(const char *sock_path, const char *line, size_t len);
bool ipc_launch_and_send(const char *sock_path, const char *line, size_t len);

#endif /* KDOWN_IPC_H */
