#ifndef WS_SERVER_H
#define WS_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WS_MAX_CLIENTS  8
#define WS_DEFAULT_PORT 19876

typedef struct ws_server ws_server_t;

typedef void (*ws_on_connect_fn)(ws_server_t *srv, int client_id, void *user_data);
typedef void (*ws_on_disconnect_fn)(ws_server_t *srv, int client_id, void *user_data);
typedef void (*ws_on_message_fn)(
    ws_server_t *srv,
    int client_id,
    const char *msg,
    size_t len,
    void *user_data
);

typedef struct {
    uint16_t port;
    ws_on_connect_fn on_connect;
    ws_on_disconnect_fn on_disconnect;
    ws_on_message_fn on_message;
    void *user_data;
} ws_server_config_t;

ws_server_t *ws_server_create(const ws_server_config_t *cfg);
void ws_server_destroy(ws_server_t *srv);

uint16_t ws_server_port(const ws_server_t *srv);
int ws_server_client_count(const ws_server_t *srv);

/*
 * Procesa eventos de red y wakeup pipe durante hasta timeout_ms ms.
 * Devuelve >= 0 en exito, -1 en error fatal.
 */
int ws_server_poll(ws_server_t *srv, int timeout_ms);

/* Seguro entre hilos: despierta inmediatamente a ws_server_poll(). */
void ws_server_wake(ws_server_t *srv);

/* Envia un frame de texto UTF-8 a un cliente concreto (llamar desde el hilo de poll). */
bool ws_server_send_text(ws_server_t *srv, int client_id, const char *msg, size_t len);

/* Envia un frame de texto UTF-8 a todos los clientes abiertos (llamar desde el hilo de poll). */
int ws_server_broadcast_text(ws_server_t *srv, const char *msg, size_t len);

#endif /* WS_SERVER_H */
