#include "ws_server.h"

#include <CommonCrypto/CommonDigest.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define WS_RX_BUF_SIZE  8192
#define WS_TX_BUF_SIZE  16384
#define WS_MSG_BUF_SIZE 8192
#define WS_GUID         "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

typedef enum {
    WS_STATE_UNUSED = 0,
    WS_STATE_HANDSHAKE,
    WS_STATE_OPEN,
    WS_STATE_CLOSING
} ws_client_state_t;

typedef struct {
    int fd;
    ws_client_state_t state;

    uint8_t rx_buf[WS_RX_BUF_SIZE];
    size_t rx_len;

    uint8_t tx_buf[WS_TX_BUF_SIZE];
    size_t tx_len;

    char msg_buf[WS_MSG_BUF_SIZE + 1];
    size_t msg_len;
    bool msg_active;
} ws_client_t;

struct ws_server {
    int listen_fd;
    int wake_pipe[2];
    uint16_t port;

    ws_on_connect_fn on_connect;
    ws_on_disconnect_fn on_disconnect;
    ws_on_message_fn on_message;
    void *user_data;

    ws_client_t clients[WS_MAX_CLIENTS];
};

static bool set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static void configure_client_socket(int fd) {
    (void)set_nonblocking(fd);
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

static void base64_encode(const uint8_t *in, size_t len, char *out, size_t out_size) {
    static const char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t j = 0;
    for (size_t i = 0; i < len && j + 4 < out_size; i += 3) {
        uint32_t v = ((uint32_t)in[i]) << 16;
        if (i + 1 < len) {
            v |= ((uint32_t)in[i + 1]) << 8;
        }
        if (i + 2 < len) {
            v |= (uint32_t)in[i + 2];
        }

        out[j++] = kTable[(v >> 18) & 0x3F];
        out[j++] = kTable[(v >> 12) & 0x3F];
        out[j++] = (i + 1 < len) ? kTable[(v >> 6) & 0x3F] : '=';
        out[j++] = (i + 2 < len) ? kTable[v & 0x3F] : '=';
    }
    if (j < out_size) {
        out[j] = '\0';
    }
}

static void compute_accept_key(const char *client_key, char *out, size_t out_size) {
    char combined[256];
    int n = snprintf(combined, sizeof(combined), "%s%s", client_key, WS_GUID);
    if (n < 0 || (size_t)n >= sizeof(combined)) {
        if (out_size > 0) {
            out[0] = '\0';
        }
        return;
    }

    unsigned char digest[CC_SHA1_DIGEST_LENGTH];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA1(combined, (CC_LONG)n, digest);
#pragma clang diagnostic pop

    base64_encode(digest, sizeof(digest), out, out_size);
}

static bool extract_http_header(
    const char *req,
    size_t req_len,
    const char *header_name,
    char *out_val,
    size_t out_size
) {
    size_t name_len = strlen(header_name);
    const char *p = req;
    const char *end = req + req_len;

    while (p < end) {
        const char *line_end = memchr(p, '\n', (size_t)(end - p));
        if (!line_end) {
            line_end = end;
        }
        size_t line_len = (size_t)(line_end - p);
        if (line_len > 0 && p[line_len - 1] == '\r') {
            line_len--;
        }

        if (line_len > name_len + 1 &&
            strncasecmp(p, header_name, name_len) == 0 &&
            p[name_len] == ':') {
            const char *val_start = p + name_len + 1;
            const char *val_end = p + line_len;
            while (val_start < val_end && (*val_start == ' ' || *val_start == '\t')) {
                val_start++;
            }
            while (val_end > val_start && (val_end[-1] == ' ' || val_end[-1] == '\t')) {
                val_end--;
            }
            size_t vlen = (size_t)(val_end - val_start);
            if (vlen == 0 || vlen >= out_size) {
                return false;
            }
            memcpy(out_val, val_start, vlen);
            out_val[vlen] = '\0';
            return true;
        }

        p = (line_end < end) ? (line_end + 1) : end;
    }
    return false;
}

static void close_client(ws_server_t *srv, int idx) {
    ws_client_t *c = &srv->clients[idx];
    if (c->state == WS_STATE_UNUSED) {
        return;
    }
    bool was_open = (c->state == WS_STATE_OPEN || c->state == WS_STATE_CLOSING);
    if (c->fd >= 0) {
        close(c->fd);
    }
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->state = WS_STATE_UNUSED;

    if (was_open && srv->on_disconnect) {
        srv->on_disconnect(srv, idx, srv->user_data);
    }
}

static bool flush_client_tx(ws_server_t *srv, int idx) {
    ws_client_t *c = &srv->clients[idx];
    while (c->tx_len > 0) {
        ssize_t n = send(c->fd, c->tx_buf, c->tx_len, 0);
        if (n > 0) {
            size_t sent = (size_t)n;
            if (sent < c->tx_len) {
                memmove(c->tx_buf, c->tx_buf + sent, c->tx_len - sent);
            }
            c->tx_len -= sent;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return true;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            close_client(srv, idx);
            return false;
        }
    }

    if (c->state == WS_STATE_CLOSING && c->tx_len == 0) {
        close_client(srv, idx);
        return false;
    }
    return true;
}

static bool queue_raw(ws_server_t *srv, int idx, const uint8_t *data, size_t len) {
    ws_client_t *c = &srv->clients[idx];
    if (c->state == WS_STATE_UNUSED || c->fd < 0) {
        return false;
    }
    if (len == 0) {
        return true;
    }

    /* Si no hay cola pendiente, intenta envio directo para latencia minima */
    size_t offset = 0;
    if (c->tx_len == 0) {
        while (offset < len) {
            ssize_t n = send(c->fd, data + offset, len - offset, 0);
            if (n > 0) {
                offset += (size_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            } else {
                close_client(srv, idx);
                return false;
            }
        }
        if (offset == len) {
            return true;
        }
    }

    size_t rem = len - offset;
    if (c->tx_len + rem > WS_TX_BUF_SIZE) {
        /* Cliente demasiado lento o bloqueado: cerrar para no afectar a otros */
        close_client(srv, idx);
        return false;
    }
    memcpy(c->tx_buf + c->tx_len, data + offset, rem);
    c->tx_len += rem;
    return true;
}

static bool send_frame(
    ws_server_t *srv,
    int idx,
    uint8_t opcode,
    const uint8_t *payload,
    size_t len
) {
    ws_client_t *c = &srv->clients[idx];
    if (c->state != WS_STATE_OPEN && c->state != WS_STATE_CLOSING) {
        return false;
    }

    uint8_t header[10];
    size_t header_len = 0;

    header[0] = (uint8_t)(0x80u | (opcode & 0x0Fu));
    if (len <= 125) {
        header[1] = (uint8_t)len;
        header_len = 2;
    } else if (len <= 65535) {
        header[1] = 126;
        header[2] = (uint8_t)((len >> 8) & 0xFFu);
        header[3] = (uint8_t)(len & 0xFFu);
        header_len = 4;
    } else {
        header[1] = 127;
        uint64_t l64 = (uint64_t)len;
        for (int i = 0; i < 8; i++) {
            header[2 + i] = (uint8_t)((l64 >> (56 - i * 8)) & 0xFFu);
        }
        header_len = 10;
    }

    if (!queue_raw(srv, idx, header, header_len)) {
        return false;
    }
    if (len > 0 && payload != NULL) {
        if (!queue_raw(srv, idx, payload, len)) {
            return false;
        }
    }
    return true;
}

static void consume_rx(ws_client_t *c, size_t n) {
    if (n >= c->rx_len) {
        c->rx_len = 0;
        return;
    }
    memmove(c->rx_buf, c->rx_buf + n, c->rx_len - n);
    c->rx_len -= n;
}

static bool process_handshake(ws_server_t *srv, int idx) {
    ws_client_t *c = &srv->clients[idx];
    if (c->rx_len < 4) {
        return true;
    }

    /* Buscar fin de cabeceras HTTP "\r\n\r\n" */
    size_t header_end = 0;
    for (size_t i = 0; i + 3 < c->rx_len; i++) {
        if (c->rx_buf[i] == '\r' && c->rx_buf[i + 1] == '\n' &&
            c->rx_buf[i + 2] == '\r' && c->rx_buf[i + 3] == '\n') {
            header_end = i + 4;
            break;
        }
    }

    if (header_end == 0) {
        if (c->rx_len >= WS_RX_BUF_SIZE) {
            close_client(srv, idx);
            return false;
        }
        return true;
    }

    const char *req = (const char *)c->rx_buf;
    char ws_key[128];
    char upgrade[64];

    bool valid = (header_end >= 4 && strncmp(req, "GET ", 4) == 0) &&
                 extract_http_header(req, header_end, "Sec-WebSocket-Key", ws_key, sizeof(ws_key)) &&
                 extract_http_header(req, header_end, "Upgrade", upgrade, sizeof(upgrade)) &&
                 (strcasecmp(upgrade, "websocket") == 0);

    if (!valid) {
        const char *bad_req =
            "HTTP/1.1 400 Bad Request\r\n"
            "Content-Type: text/plain\r\n"
            "Connection: close\r\n"
            "\r\n"
            "Expected WebSocket upgrade\r\n";
        c->state = WS_STATE_CLOSING;
        if (queue_raw(srv, idx, (const uint8_t *)bad_req, strlen(bad_req))) {
            (void)flush_client_tx(srv, idx);
        }
        return false;
    }

    char accept_key[64];
    compute_accept_key(ws_key, accept_key, sizeof(accept_key));
    if (accept_key[0] == '\0') {
        close_client(srv, idx);
        return false;
    }

    char resp[256];
    int resp_len = snprintf(
        resp, sizeof(resp),
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n"
        "\r\n",
        accept_key
    );
    if (resp_len <= 0 || (size_t)resp_len >= sizeof(resp)) {
        close_client(srv, idx);
        return false;
    }

    consume_rx(c, header_end);
    if (!queue_raw(srv, idx, (const uint8_t *)resp, (size_t)resp_len)) {
        return false;
    }

    c->state = WS_STATE_OPEN;
    if (srv->on_connect) {
        srv->on_connect(srv, idx, srv->user_data);
    }
    return (c->state == WS_STATE_OPEN);
}

static bool process_frames(ws_server_t *srv, int idx) {
    ws_client_t *c = &srv->clients[idx];

    while (c->state == WS_STATE_OPEN && c->rx_len >= 2) {
        uint8_t b0 = c->rx_buf[0];
        uint8_t b1 = c->rx_buf[1];

        bool fin = (b0 & 0x80u) != 0;
        uint8_t opcode = b0 & 0x0Fu;
        bool masked = (b1 & 0x80u) != 0;
        uint64_t payload_len = b1 & 0x7Fu;
        size_t pos = 2;

        if (payload_len == 126) {
            if (c->rx_len < pos + 2) {
                return true;
            }
            payload_len = ((uint64_t)c->rx_buf[pos] << 8) | (uint64_t)c->rx_buf[pos + 1];
            pos += 2;
        } else if (payload_len == 127) {
            if (c->rx_len < pos + 8) {
                return true;
            }
            payload_len = 0;
            for (int i = 0; i < 8; i++) {
                payload_len = (payload_len << 8) | (uint64_t)c->rx_buf[pos + (size_t)i];
            }
            pos += 8;
        }

        uint8_t mask_key[4] = {0, 0, 0, 0};
        if (masked) {
            if (c->rx_len < pos + 4) {
                return true;
            }
            memcpy(mask_key, c->rx_buf + pos, 4);
            pos += 4;
        }

        if (payload_len > WS_RX_BUF_SIZE - pos) {
            close_client(srv, idx);
            return false;
        }

        size_t frame_total = pos + (size_t)payload_len;
        if (c->rx_len < frame_total) {
            return true;
        }

        uint8_t *payload = c->rx_buf + pos;
        size_t plen = (size_t)payload_len;
        if (masked) {
            for (size_t i = 0; i < plen; i++) {
                payload[i] ^= mask_key[i & 3u];
            }
        }

        if (opcode == 0x08) {
            /* Close */
            uint8_t close_payload[2];
            size_t close_len = 0;
            if (plen >= 2) {
                close_payload[0] = payload[0];
                close_payload[1] = payload[1];
                close_len = 2;
            }
            c->state = WS_STATE_CLOSING;
            consume_rx(c, frame_total);
            if (send_frame(srv, idx, 0x08, close_payload, close_len)) {
                (void)flush_client_tx(srv, idx);
            }
            return false;
        } else if (opcode == 0x09) {
            /* Ping -> Pong con el mismo payload (RFC 6455 <= 125 bytes) */
            uint8_t pong_buf[125];
            size_t pong_len = (plen <= sizeof(pong_buf)) ? plen : sizeof(pong_buf);
            if (pong_len > 0) {
                memcpy(pong_buf, payload, pong_len);
            }
            consume_rx(c, frame_total);
            if (!send_frame(srv, idx, 0x0A, pong_buf, pong_len)) {
                return false;
            }
        } else if (opcode == 0x0A) {
            /* Pong */
            consume_rx(c, frame_total);
        } else if (opcode == 0x01 || opcode == 0x00) {
            /* Text o Continuation */
            if (opcode == 0x01) {
                c->msg_len = 0;
                c->msg_active = true;
            }
            if (c->msg_active) {
                if (c->msg_len + plen > WS_MSG_BUF_SIZE) {
                    close_client(srv, idx);
                    return false;
                }
                if (plen > 0) {
                    memcpy(c->msg_buf + c->msg_len, payload, plen);
                    c->msg_len += plen;
                }
                c->msg_buf[c->msg_len] = '\0';
            }
            consume_rx(c, frame_total);

            if (fin && c->msg_active) {
                size_t mlen = c->msg_len;
                c->msg_active = false;
                c->msg_len = 0;
                if (srv->on_message) {
                    srv->on_message(srv, idx, c->msg_buf, mlen, srv->user_data);
                }
            }
        } else {
            /* Opcode binario o no soportado: ignorar frame */
            consume_rx(c, frame_total);
        }
    }

    return (c->state == WS_STATE_OPEN);
}

static void handle_client_read(ws_server_t *srv, int idx) {
    ws_client_t *c = &srv->clients[idx];
    while (c->state == WS_STATE_HANDSHAKE || c->state == WS_STATE_OPEN) {
        if (c->rx_len >= WS_RX_BUF_SIZE) {
            close_client(srv, idx);
            return;
        }
        ssize_t n = recv(c->fd, c->rx_buf + c->rx_len, WS_RX_BUF_SIZE - c->rx_len, 0);
        if (n > 0) {
            c->rx_len += (size_t)n;
            if (c->state == WS_STATE_HANDSHAKE) {
                if (!process_handshake(srv, idx)) {
                    return;
                }
            }
            if (c->state == WS_STATE_OPEN) {
                if (!process_frames(srv, idx)) {
                    return;
                }
            }
        } else if (n == 0) {
            close_client(srv, idx);
            return;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        } else {
            close_client(srv, idx);
            return;
        }
    }
}

static void accept_new_clients(ws_server_t *srv) {
    for (;;) {
        struct sockaddr_in addr;
        socklen_t addr_len = sizeof(addr);
        int fd = accept(srv->listen_fd, (struct sockaddr *)&addr, &addr_len);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        int free_slot = -1;
        for (int i = 0; i < WS_MAX_CLIENTS; i++) {
            if (srv->clients[i].state == WS_STATE_UNUSED) {
                free_slot = i;
                break;
            }
        }

        if (free_slot < 0) {
            const char *busy =
                "HTTP/1.1 503 Service Unavailable\r\n"
                "Connection: close\r\n"
                "\r\n";
            (void)send(fd, busy, strlen(busy), 0);
            close(fd);
            continue;
        }

        configure_client_socket(fd);
        ws_client_t *c = &srv->clients[free_slot];
        memset(c, 0, sizeof(*c));
        c->fd = fd;
        c->state = WS_STATE_HANDSHAKE;
    }
}

static void drain_wake_pipe(ws_server_t *srv) {
    uint8_t tmp[64];
    for (;;) {
        ssize_t n = read(srv->wake_pipe[0], tmp, sizeof(tmp));
        if (n <= 0) {
            break;
        }
    }
}

ws_server_t *ws_server_create(const ws_server_config_t *cfg) {
    signal(SIGPIPE, SIG_IGN);

    ws_server_t *srv = (ws_server_t *)calloc(1, sizeof(*srv));
    if (!srv) {
        return NULL;
    }
    srv->listen_fd = -1;
    srv->wake_pipe[0] = -1;
    srv->wake_pipe[1] = -1;
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        srv->clients[i].fd = -1;
    }

    if (cfg) {
        srv->port = cfg->port;
        srv->on_connect = cfg->on_connect;
        srv->on_disconnect = cfg->on_disconnect;
        srv->on_message = cfg->on_message;
        srv->user_data = cfg->user_data;
    } else {
        srv->port = WS_DEFAULT_PORT;
    }

    if (pipe(srv->wake_pipe) != 0) {
        ws_server_destroy(srv);
        return NULL;
    }
    (void)set_nonblocking(srv->wake_pipe[0]);
    (void)set_nonblocking(srv->wake_pipe[1]);

    srv->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (srv->listen_fd < 0) {
        ws_server_destroy(srv);
        return NULL;
    }

    int one = 1;
    (void)setsockopt(srv->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    (void)setsockopt(srv->listen_fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    if (!set_nonblocking(srv->listen_fd)) {
        ws_server_destroy(srv);
        return NULL;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(srv->port);

    if (bind(srv->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ws_server_destroy(srv);
        return NULL;
    }

    struct sockaddr_in bound;
    socklen_t bound_len = sizeof(bound);
    if (getsockname(srv->listen_fd, (struct sockaddr *)&bound, &bound_len) == 0) {
        srv->port = ntohs(bound.sin_port);
    }

    if (listen(srv->listen_fd, 16) != 0) {
        ws_server_destroy(srv);
        return NULL;
    }

    return srv;
}

void ws_server_destroy(ws_server_t *srv) {
    if (!srv) {
        return;
    }
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (srv->clients[i].fd >= 0) {
            close(srv->clients[i].fd);
            srv->clients[i].fd = -1;
            srv->clients[i].state = WS_STATE_UNUSED;
        }
    }
    if (srv->listen_fd >= 0) {
        close(srv->listen_fd);
    }
    if (srv->wake_pipe[0] >= 0) {
        close(srv->wake_pipe[0]);
    }
    if (srv->wake_pipe[1] >= 0) {
        close(srv->wake_pipe[1]);
    }
    free(srv);
}

uint16_t ws_server_port(const ws_server_t *srv) {
    return srv ? srv->port : 0;
}

int ws_server_client_count(const ws_server_t *srv) {
    if (!srv) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (srv->clients[i].state == WS_STATE_OPEN) {
            count++;
        }
    }
    return count;
}

void ws_server_wake(ws_server_t *srv) {
    if (!srv || srv->wake_pipe[1] < 0) {
        return;
    }
    uint8_t byte = 1;
    ssize_t unused = write(srv->wake_pipe[1], &byte, 1);
    (void)unused;
}

bool ws_server_send_text(ws_server_t *srv, int client_id, const char *msg, size_t len) {
    if (!srv || !msg || client_id < 0 || client_id >= WS_MAX_CLIENTS) {
        return false;
    }
    if (srv->clients[client_id].state != WS_STATE_OPEN) {
        return false;
    }
    return send_frame(srv, client_id, 0x01, (const uint8_t *)msg, len);
}

int ws_server_broadcast_text(ws_server_t *srv, const char *msg, size_t len) {
    if (!srv || !msg) {
        return 0;
    }
    int sent = 0;
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (srv->clients[i].state == WS_STATE_OPEN) {
            if (send_frame(srv, i, 0x01, (const uint8_t *)msg, len)) {
                sent++;
            }
        }
    }
    return sent;
}

int ws_server_poll(ws_server_t *srv, int timeout_ms) {
    if (!srv) {
        return -1;
    }

    struct pollfd fds[2 + WS_MAX_CLIENTS];
    int slot_map[2 + WS_MAX_CLIENTS];
    nfds_t nfds = 0;

    fds[nfds].fd = srv->listen_fd;
    fds[nfds].events = POLLIN;
    fds[nfds].revents = 0;
    slot_map[nfds] = -1;
    nfds++;

    fds[nfds].fd = srv->wake_pipe[0];
    fds[nfds].events = POLLIN;
    fds[nfds].revents = 0;
    slot_map[nfds] = -2;
    nfds++;

    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (srv->clients[i].state != WS_STATE_UNUSED && srv->clients[i].fd >= 0) {
            fds[nfds].fd = srv->clients[i].fd;
            fds[nfds].events = POLLIN;
            if (srv->clients[i].tx_len > 0) {
                fds[nfds].events |= POLLOUT;
            }
            fds[nfds].revents = 0;
            slot_map[nfds] = i;
            nfds++;
        }
    }

    int ready = poll(fds, nfds, timeout_ms);
    if (ready < 0) {
        if (errno == EINTR) {
            return 0;
        }
        return -1;
    }
    if (ready == 0) {
        return 0;
    }

    for (nfds_t i = 0; i < nfds; i++) {
        short rev = fds[i].revents;
        if (rev == 0) {
            continue;
        }
        int slot = slot_map[i];
        if (slot == -1) {
            if (rev & POLLIN) {
                accept_new_clients(srv);
            }
        } else if (slot == -2) {
            if (rev & POLLIN) {
                drain_wake_pipe(srv);
            }
        } else {
            if (srv->clients[slot].state == WS_STATE_UNUSED) {
                continue;
            }
            if (rev & (POLLERR | POLLNVAL)) {
                close_client(srv, slot);
                continue;
            }
            if (rev & POLLOUT) {
                if (!flush_client_tx(srv, slot)) {
                    continue;
                }
            }
            if (rev & (POLLIN | POLLHUP)) {
                handle_client_read(srv, slot);
            }
        }
    }

    return ready;
}
