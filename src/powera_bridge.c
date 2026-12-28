/*
 * powera_bridge.c - Puente unificado USB (IOKit GIP) -> WebSocket (W3C Gamepad)
 *                   + mapeador opcional teclado/raton (CGEvent) para apps nativas.
 *
 * Un solo dueno del USB:
 * - Si el navegador Chromium esta en foco y conectado por WebSocket: envia Gamepad W3C + rumble
 *   y pausa automaticamente CGEvent (liberando teclas).
 * - Si el foco cambia a una app nativa de macOS: activa automaticamente CGEvent.
 */

#include "cg_mapper.h"
#include "gip_usb.h"
#include "keymap_profile.h"
#include "macos_focus.h"
#include "ws_server.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define HEARTBEAT_INTERVAL_MS   2000
#define FOCUS_POLL_INTERVAL_MS  150
#define KEYS_POLL_TIMEOUT_MS    8
#define WS_ONLY_POLL_TIMEOUT_MS 100

static volatile sig_atomic_t g_stop_requested = 0;

typedef struct {
    uint16_t port;
    double deadzone;
    bool has_vid;
    bool has_pid;
    uint16_t vid;
    uint16_t pid;
    bool force_seize;
    bool invert_y;
    bool share_as_guide;
    bool verbose;

    const char *keys_profile_path;
    bool has_keys_mode;
    bridge_keys_mode_t keys_mode;
    bool has_keys_sensitivity;
    double keys_sensitivity;
    bool keys_dry_run;
    bool prompt_accessibility;
} bridge_opts_t;

typedef struct {
    bridge_opts_t opts;
    ws_server_t *ws;
    gip_usb_t *usb;

    pthread_mutex_t lock;
    gip_gamepad_state_t state;
    bool state_dirty;
    bool was_connected;
} bridge_ctx_t;

static void handle_signal(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static void install_signal_handlers(void) {
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

static int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static int64_t epoch_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void json_escape_string(const char *src, char *dst, size_t dst_size) {
    if (!dst || dst_size == 0) {
        return;
    }
    size_t pos = 0;
    for (size_t i = 0; src && src[i] != '\0' && pos + 1 < dst_size; i++) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '"' || ch == '\\') {
            if (pos + 2 >= dst_size) break;
            dst[pos++] = '\\';
            dst[pos++] = (char)ch;
        } else if (ch < 0x20) {
            if (pos + 6 >= dst_size) break;
            int n = snprintf(dst + pos, dst_size - pos, "\\u%04x", (unsigned int)ch);
            if (n > 0) pos += (size_t)n;
        } else {
            dst[pos++] = (char)ch;
        }
    }
    dst[pos] = '\0';
}

static size_t format_state_json(const gip_gamepad_state_t *st, char *out, size_t out_size) {
    int64_t ts = epoch_ms();
    if (!st->connected) {
        int n = snprintf(
            out, out_size,
            "{\"t\":\"state\",\"connected\":false,\"device\":\"\",\"vid\":\"\",\"pid\":\"\","
            "\"axes\":[0,0,0,0],"
            "\"buttons\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],"
            "\"ts\":%lld}",
            (long long)ts
        );
        return (n > 0 && (size_t)n < out_size) ? (size_t)n : 0;
    }

    char escaped_name[512];
    json_escape_string(st->device_name, escaped_name, sizeof(escaped_name));

    int n = snprintf(
        out, out_size,
        "{\"t\":\"state\",\"connected\":true,\"device\":\"%s\","
        "\"vid\":\"0x%04x\",\"pid\":\"0x%04x\","
        "\"axes\":[%.4f,%.4f,%.4f,%.4f],"
        "\"buttons\":[%d,%d,%d,%d,%d,%d,%.4f,%.4f,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d],"
        "\"ts\":%lld}",
        escaped_name,
        st->vid, st->pid,
        st->axes[0], st->axes[1], st->axes[2], st->axes[3],
        (int)(st->buttons[0] >= 0.5),
        (int)(st->buttons[1] >= 0.5),
        (int)(st->buttons[2] >= 0.5),
        (int)(st->buttons[3] >= 0.5),
        (int)(st->buttons[4] >= 0.5),
        (int)(st->buttons[5] >= 0.5),
        st->buttons[6],
        st->buttons[7],
        (int)(st->buttons[8] >= 0.5),
        (int)(st->buttons[9] >= 0.5),
        (int)(st->buttons[10] >= 0.5),
        (int)(st->buttons[11] >= 0.5),
        (int)(st->buttons[12] >= 0.5),
        (int)(st->buttons[13] >= 0.5),
        (int)(st->buttons[14] >= 0.5),
        (int)(st->buttons[15] >= 0.5),
        (int)(st->buttons[16] >= 0.5),
        (int)(st->buttons[17] >= 0.5),
        (long long)ts
    );
    return (n > 0 && (size_t)n < out_size) ? (size_t)n : 0;
}

/* ==================== Parseo simple y seguro de Rumble JSON ==================== */

static const char *find_json_key(const char *json, const char *key) {
    char pattern[64];
    int n = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (n <= 0 || (size_t)n >= sizeof(pattern)) {
        return NULL;
    }
    const char *p = json;
    while ((p = strstr(p, pattern)) != NULL) {
        p += (size_t)n;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == ':') {
            p++;
            while (*p && isspace((unsigned char)*p)) p++;
            return p;
        }
    }
    return NULL;
}

static bool json_has_string_value(const char *json, const char *key, const char *expected) {
    const char *val = find_json_key(json, key);
    if (!val || *val != '"') {
        return false;
    }
    val++;
    size_t elen = strlen(expected);
    return strncmp(val, expected, elen) == 0 && val[elen] == '"';
}

static bool json_get_double(const char *json, const char *key, double *out) {
    const char *val = find_json_key(json, key);
    if (!val) {
        return false;
    }
    char *end = NULL;
    double v = strtod(val, &end);
    if (!end || end == val || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool parse_rumble_message(
    const char *msg,
    uint8_t *out_left,
    uint8_t *out_right,
    uint8_t *out_dur_10ms
) {
    if (!msg || !json_has_string_value(msg, "t", "rumble")) {
        return false;
    }

    double strong = 0.0;
    double weak = 0.0;
    double duration = 0.0;
    (void)json_get_double(msg, "strong", &strong);
    (void)json_get_double(msg, "weak", &weak);
    bool has_dur = json_get_double(msg, "duration", &duration);

    if (strong < 0.0) strong = 0.0;
    if (strong > 1.0) strong = 1.0;
    if (weak < 0.0) weak = 0.0;
    if (weak > 1.0) weak = 1.0;

    if (!has_dur) {
        duration = (strong > 0.0 || weak > 0.0) ? 200.0 : 0.0;
    }
    if (duration < 0.0) duration = 0.0;
    if (duration > 2550.0) duration = 2550.0;

    long left_i = lround(strong * 100.0);
    long right_i = lround(weak * 100.0);
    long dur_i = lround(duration / 10.0);
    if (duration > 0.0 && dur_i == 0) {
        dur_i = 1;
    }
    if (left_i < 0) left_i = 0;
    if (left_i > 100) left_i = 100;
    if (right_i < 0) right_i = 0;
    if (right_i > 100) right_i = 100;
    if (dur_i < 0) dur_i = 0;
    if (dur_i > 255) dur_i = 255;

    *out_left = (uint8_t)left_i;
    *out_right = (uint8_t)right_i;
    *out_dur_10ms = (uint8_t)dur_i;
    return true;
}

/* ==================== Dry-run emitter ==================== */

static void dry_run_send_key(uint16_t keycode, uint8_t modifiers, bool is_down, void *ctx) {
    (void)ctx;
    printf("[keys-dry-run] KEY %-4s keycode=0x%02x mods=0x%02x\n",
           is_down ? "DOWN" : "UP", keycode, modifiers);
    fflush(stdout);
}

static const char *mouse_btn_label(keymap_mouse_btn_t btn) {
    switch (btn) {
        case KEYMAP_MOUSE_RIGHT:  return "right";
        case KEYMAP_MOUSE_MIDDLE: return "middle";
        default:                  return "left";
    }
}

static void dry_run_send_mouse_button(keymap_mouse_btn_t btn, bool is_down, void *ctx) {
    (void)ctx;
    printf("[keys-dry-run] MOUSE %-4s button=%s\n",
           is_down ? "DOWN" : "UP", mouse_btn_label(btn));
    fflush(stdout);
}

static void dry_run_send_mouse_move(int32_t dx, int32_t dy, uint8_t held_mouse_mask, void *ctx) {
    (void)ctx;
    printf("[keys-dry-run] MOUSE MOVE dx=%d dy=%d held=0x%02x\n", dx, dy, held_mouse_mask);
    fflush(stdout);
}

static void dry_run_send_scroll(int32_t dx, int32_t dy, void *ctx) {
    (void)ctx;
    printf("[keys-dry-run] SCROLL dx=%d dy=%d\n", dx, dy);
    fflush(stdout);
}

/* ==================== Callbacks USB & WebSocket ==================== */

static void on_usb_state(const gip_gamepad_state_t *snap, void *user_data) {
    bridge_ctx_t *ctx = (bridge_ctx_t *)user_data;
    if (!ctx || !snap) return;

    bool log_connect = false;
    bool log_disconnect = false;

    pthread_mutex_lock(&ctx->lock);
    ctx->state = *snap;
    ctx->state_dirty = true;
    if (snap->connected && !ctx->was_connected) {
        ctx->was_connected = true;
        log_connect = true;
    } else if (!snap->connected && ctx->was_connected) {
        ctx->was_connected = false;
        log_disconnect = true;
    }
    pthread_mutex_unlock(&ctx->lock);

    if (log_connect) {
        printf("[usb] Control conectado: %s (0x%04x:0x%04x)\n",
               snap->device_name, snap->vid, snap->pid);
        fflush(stdout);
    } else if (log_disconnect) {
        printf("[usb] Control desconectado. Esperando reconexion...\n");
        fflush(stdout);
    } else if (ctx->opts.verbose && snap->connected) {
        printf("[usb] axes=[%.2f,%.2f,%.2f,%.2f] LT=%.2f RT=%.2f A=%d B=%d X=%d Y=%d Guide=%d Share=%d\n",
               snap->axes[0], snap->axes[1], snap->axes[2], snap->axes[3],
               snap->buttons[6], snap->buttons[7],
               (int)snap->buttons[0], (int)snap->buttons[1],
               (int)snap->buttons[2], (int)snap->buttons[3],
               (int)snap->buttons[16], (int)snap->buttons[17]);
        fflush(stdout);
    }

    if (ctx->ws) {
        ws_server_wake(ctx->ws);
    }
}

static void on_ws_connect(ws_server_t *srv, int client_id, void *user_data) {
    bridge_ctx_t *ctx = (bridge_ctx_t *)user_data;
    gip_gamepad_state_t snap;

    pthread_mutex_lock(&ctx->lock);
    snap = ctx->state;
    pthread_mutex_unlock(&ctx->lock);

    char json[1024];
    size_t len = format_state_json(&snap, json, sizeof(json));
    if (len > 0) {
        (void)ws_server_send_text(srv, client_id, json, len);
    }

    if (ctx->opts.verbose) {
        printf("[ws] Cliente #%d conectado (activos: %d)\n",
               client_id, ws_server_client_count(srv));
        fflush(stdout);
    }
}

static void on_ws_disconnect(ws_server_t *srv, int client_id, void *user_data) {
    bridge_ctx_t *ctx = (bridge_ctx_t *)user_data;
    if (ctx->opts.verbose) {
        printf("[ws] Cliente #%d desconectado (activos: %d)\n",
               client_id, ws_server_client_count(srv));
        fflush(stdout);
    }
}

static void on_ws_message(
    ws_server_t *srv,
    int client_id,
    const char *msg,
    size_t len,
    void *user_data
) {
    (void)srv;
    (void)len;
    bridge_ctx_t *ctx = (bridge_ctx_t *)user_data;

    uint8_t left = 0, right = 0, dur_10ms = 0;
    if (!parse_rumble_message(msg, &left, &right, &dur_10ms)) {
        return;
    }

    if (ctx->usb) {
        gip_usb_request_rumble(ctx->usb, left, right, dur_10ms);
    }

    if (ctx->opts.verbose) {
        printf("[ws] Rumble desde cliente #%d: strong=%u%% weak=%u%% dur=%ums\n",
               client_id, left, right, (unsigned int)dur_10ms * 10u);
        fflush(stdout);
    }
}

/* ==================== CLI ==================== */

static const char *keys_mode_name(bridge_keys_mode_t m) {
    switch (m) {
        case KEYS_MODE_AUTO:   return "auto";
        case KEYS_MODE_ALWAYS: return "always";
        default:               return "off";
    }
}

static void print_usage(const char *prog) {
    printf("Uso: %s [opciones]\n\n", prog);
    printf("Puente unificado USB (IOKit GIP) -> WebSocket (W3C Gamepad) + teclado/raton (CGEvent).\n\n");
    printf("Opciones WebSocket / USB:\n");
    printf("  --port <num>             Puerto TCP en 127.0.0.1 (por defecto %u; 0 = efimero).\n",
           WS_DEFAULT_PORT);
    printf("  --deadzone <0.0..0.4>    Zona muerta suavizada para sticks (por defecto 0.10).\n");
    printf("  --vid <hex>              Filtra por idVendor (ej. 0x20d6).\n");
    printf("  --pid <hex>              Filtra por idProduct (ej. 0x200a).\n");
    printf("  --seize                  Usa USBDeviceOpenSeize / USBInterfaceOpenSeize.\n");
    printf("  --no-invert-y            No invierte los ejes Y (por defecto Y se invierte a W3C).\n");
    printf("  --share-as-guide         Mapea el boton Share tambien al indice 16 (Guide).\n");
    printf("  --verbose                Muestra logs de conexiones, rumble y cambios de estado.\n\n");
    printf("Opciones apps nativas (un solo dueno USB):\n");
    printf("  --keys-profile <ruta>    Activa mapeo CGEvent con perfil JSON (implica --keys-mode auto).\n");
    printf("  --keys-mode <auto|always|off>\n");
    printf("                           auto: pausa CGEvent en navegador con WebSocket conectado.\n");
    printf("                           always: emite CGEvent siempre en paralelo al WebSocket.\n");
    printf("                           off: solo WebSocket (por defecto sin --keys-profile).\n");
    printf("  --keys-sensitivity <n>   Sobrescribe sensibilidad de sticks mouse/scroll (0.1..200).\n");
    printf("  --keys-dry-run           Imprime eventos CGEvent por stdout sin requerir Accesibilidad.\n");
    printf("  --prompt-accessibility   Abre el dialogo de Accesibilidad si falta permiso.\n");
    printf("  -h, --help               Muestra esta ayuda.\n");
}

static bool parse_u16_arg(const char *str, uint16_t *out) {
    if (!str || !*str) return false;
    char *end = NULL;
    unsigned long val = strtoul(str, &end, 0);
    if (!end || *end != '\0' || val > 0xFFFFul) return false;
    *out = (uint16_t)val;
    return true;
}

static bool parse_double_range(const char *str, double min_v, double max_v, double *out) {
    if (!str || !*str) return false;
    char *end = NULL;
    double v = strtod(str, &end);
    if (!end || *end != '\0' || !isfinite(v) || v < min_v || v > max_v) return false;
    *out = v;
    return true;
}

static bool parse_keys_mode(const char *str, bridge_keys_mode_t *out) {
    if (!str) return false;
    if (strcasecmp(str, "auto") == 0) {
        *out = KEYS_MODE_AUTO;
        return true;
    }
    if (strcasecmp(str, "always") == 0) {
        *out = KEYS_MODE_ALWAYS;
        return true;
    }
    if (strcasecmp(str, "off") == 0) {
        *out = KEYS_MODE_OFF;
        return true;
    }
    return false;
}

int main(int argc, char **argv) {
    bridge_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.port = WS_DEFAULT_PORT;
    opts.deadzone = 0.10;
    opts.invert_y = true;
    opts.keys_mode = KEYS_MODE_OFF;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.port)) {
                fprintf(stderr, "Error: --port requiere un numero valido (0..65535).\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--deadzone") == 0) {
            if (i + 1 >= argc || !parse_double_range(argv[++i], 0.0, 0.4, &opts.deadzone)) {
                fprintf(stderr, "Error: --deadzone debe estar entre 0.0 y 0.4.\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--vid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.vid)) {
                fprintf(stderr, "Error: --vid requiere un valor hex/entero de 16 bits (ej. 0x20d6).\n");
                return 2;
            }
            opts.has_vid = true;
        } else if (strcmp(argv[i], "--pid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.pid)) {
                fprintf(stderr, "Error: --pid requiere un valor hex/entero de 16 bits (ej. 0x200a).\n");
                return 2;
            }
            opts.has_pid = true;
        } else if (strcmp(argv[i], "--seize") == 0) {
            opts.force_seize = true;
        } else if (strcmp(argv[i], "--no-invert-y") == 0) {
            opts.invert_y = false;
        } else if (strcmp(argv[i], "--share-as-guide") == 0) {
            opts.share_as_guide = true;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            opts.verbose = true;
        } else if (strcmp(argv[i], "--keys-profile") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --keys-profile requiere una ruta.\n");
                return 2;
            }
            opts.keys_profile_path = argv[++i];
        } else if (strcmp(argv[i], "--keys-mode") == 0) {
            if (i + 1 >= argc || !parse_keys_mode(argv[++i], &opts.keys_mode)) {
                fprintf(stderr, "Error: --keys-mode debe ser 'auto', 'always' o 'off'.\n");
                return 2;
            }
            opts.has_keys_mode = true;
        } else if (strcmp(argv[i], "--keys-sensitivity") == 0) {
            if (i + 1 >= argc || !parse_double_range(argv[++i], 0.1, 200.0, &opts.keys_sensitivity)) {
                fprintf(stderr, "Error: --keys-sensitivity debe estar entre 0.1 y 200.0.\n");
                return 2;
            }
            opts.has_keys_sensitivity = true;
        } else if (strcmp(argv[i], "--keys-dry-run") == 0) {
            opts.keys_dry_run = true;
        } else if (strcmp(argv[i], "--prompt-accessibility") == 0) {
            opts.prompt_accessibility = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Error: opcion desconocida '%s'\n\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    if (opts.keys_profile_path && !opts.has_keys_mode) {
        opts.keys_mode = KEYS_MODE_AUTO;
    }

    bool keys_enabled = (opts.keys_profile_path != NULL && opts.keys_mode != KEYS_MODE_OFF);
    keymap_profile_t keys_profile;
    memset(&keys_profile, 0, sizeof(keys_profile));

    if (keys_enabled) {
        char err[256];
        if (!keymap_profile_load_file(opts.keys_profile_path, &keys_profile, err, sizeof(err))) {
            fprintf(stderr, "Error cargando perfil '%s': %s\n", opts.keys_profile_path, err);
            return 1;
        }
        if (opts.has_keys_sensitivity) {
            if (keys_profile.left_stick.mode == KEYMAP_STICK_MOUSE ||
                keys_profile.left_stick.mode == KEYMAP_STICK_SCROLL) {
                keys_profile.left_stick.sensitivity = opts.keys_sensitivity;
            }
            if (keys_profile.right_stick.mode == KEYMAP_STICK_MOUSE ||
                keys_profile.right_stick.mode == KEYMAP_STICK_SCROLL) {
                keys_profile.right_stick.sensitivity = opts.keys_sensitivity;
            }
        }
        if (!opts.keys_dry_run && !cg_is_accessibility_trusted(opts.prompt_accessibility)) {
            fprintf(stderr,
                    "[aviso] Este proceso no tiene permiso de Accesibilidad en macOS.\n"
                    "        Abre: Ajustes del Sistema -> Privacidad y seguridad -> Accesibilidad\n"
                    "        y activa la app de terminal que ejecuta powera_bridge.\n"
                    "        (Puedes probar sin permisos usando --keys-dry-run.)\n\n");
        }
    }

    install_signal_handlers();

    bridge_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.opts = opts;
    if (pthread_mutex_init(&ctx.lock, NULL) != 0) {
        fprintf(stderr, "Error: no se pudo inicializar mutex.\n");
        return 1;
    }

    ws_server_config_t ws_cfg;
    memset(&ws_cfg, 0, sizeof(ws_cfg));
    ws_cfg.port = opts.port;
    ws_cfg.on_connect = on_ws_connect;
    ws_cfg.on_disconnect = on_ws_disconnect;
    ws_cfg.on_message = on_ws_message;
    ws_cfg.user_data = &ctx;

    ctx.ws = ws_server_create(&ws_cfg);
    if (!ctx.ws) {
        fprintf(stderr, "Error: no se pudo abrir servidor WebSocket en 127.0.0.1:%u (%s).\n",
                opts.port, strerror(errno));
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }

    cg_macos_emitter_t *mac_em = NULL;
    cg_mapper_t mapper;
    memset(&mapper, 0, sizeof(mapper));

    if (keys_enabled) {
        cg_emitter_t em;
        memset(&em, 0, sizeof(em));
        if (opts.keys_dry_run) {
            em.send_key = dry_run_send_key;
            em.send_mouse_button = dry_run_send_mouse_button;
            em.send_mouse_move = dry_run_send_mouse_move;
            em.send_scroll = dry_run_send_scroll;
        } else {
            mac_em = cg_macos_emitter_create();
            if (!mac_em) {
                fprintf(stderr, "Error: no se pudo crear emisor CGEvent.\n");
                ws_server_destroy(ctx.ws);
                pthread_mutex_destroy(&ctx.lock);
                return 1;
            }
            em = cg_macos_emitter_as_emitter(mac_em);
        }
        cg_mapper_init(&mapper, &keys_profile, &em);
    }

    uint16_t bound_port = ws_server_port(ctx.ws);
    printf("============================================================\n");
    printf(" PowerA Mac Adapter - Puente Unificado USB\n");
    printf("------------------------------------------------------------\n");
    printf(" WebSocket   : ws://127.0.0.1:%u\n", bound_port);
    printf(" Deadzone    : %.2f | Invertir Y: %s | Share->Guide: %s\n",
           opts.deadzone,
           opts.invert_y ? "si" : "no",
           opts.share_as_guide ? "si" : "no");
    if (keys_enabled) {
        printf(" CGEvent     : %s | Perfil: %s (%s)%s\n",
               keys_mode_name(opts.keys_mode),
               keys_profile.name,
               opts.keys_profile_path,
               opts.keys_dry_run ? " [dry-run]" : "");
    } else {
        printf(" CGEvent     : off (usa --keys-profile <ruta> para apps nativas)\n");
    }
    if (opts.has_vid || opts.has_pid) {
        char vid_str[16] = "cualquiera";
        char pid_str[16] = "cualquiera";
        if (opts.has_vid) snprintf(vid_str, sizeof(vid_str), "0x%04x", opts.vid);
        if (opts.has_pid) snprintf(pid_str, sizeof(pid_str), "0x%04x", opts.pid);
        printf(" Filtro USB  : VID=%s PID=%s\n", vid_str, pid_str);
    } else {
        printf(" Filtro USB  : Autodeteccion Xbox/PowerA\n");
    }
    printf(" Estado      : Buscando control... (Ctrl+C para detener)\n");
    printf("============================================================\n");
    fflush(stdout);

    gip_usb_opts_t usb_opts;
    memset(&usb_opts, 0, sizeof(usb_opts));
    usb_opts.deadzone = opts.deadzone;
    usb_opts.has_vid = opts.has_vid;
    usb_opts.has_pid = opts.has_pid;
    usb_opts.vid = opts.vid;
    usb_opts.pid = opts.pid;
    usb_opts.force_seize = opts.force_seize;
    usb_opts.invert_y = opts.invert_y;
    usb_opts.share_as_guide = opts.share_as_guide;
    usb_opts.verbose = opts.verbose;

    ctx.usb = gip_usb_start(&usb_opts, on_usb_state, &ctx);
    if (!ctx.usb) {
        fprintf(stderr, "Error: no se pudo iniciar el lector USB GIP.\n");
        cg_macos_emitter_destroy(mac_em);
        ws_server_destroy(ctx.ws);
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }

    int64_t last_broadcast_ms = monotonic_ms();
    int64_t last_focus_poll_ms = 0;
    bool frontmost_is_browser = false;
    char front_bundle[256] = "";
    char front_app[256] = "";
    bool keys_active = false;
    bool focus_initialized = false;
    char json_buf[1024];

    int poll_timeout = keys_enabled ? KEYS_POLL_TIMEOUT_MS : WS_ONLY_POLL_TIMEOUT_MS;

    while (!g_stop_requested) {
        int rc = ws_server_poll(ctx.ws, poll_timeout);
        if (rc < 0) {
            break;
        }

        int64_t now = monotonic_ms();
        bool should_broadcast = false;
        gip_gamepad_state_t snap;

        pthread_mutex_lock(&ctx.lock);
        snap = ctx.state;
        if (ctx.state_dirty) {
            ctx.state_dirty = false;
            should_broadcast = true;
        } else if (now - last_broadcast_ms >= HEARTBEAT_INTERVAL_MS &&
                   ws_server_client_count(ctx.ws) > 0) {
            should_broadcast = true;
        }
        pthread_mutex_unlock(&ctx.lock);

        if (should_broadcast) {
            size_t len = format_state_json(&snap, json_buf, sizeof(json_buf));
            if (len > 0 && ws_server_client_count(ctx.ws) > 0) {
                (void)ws_server_broadcast_text(ctx.ws, json_buf, len);
            }
            last_broadcast_ms = now;
        }

        if (keys_enabled) {
            if (!focus_initialized || now - last_focus_poll_ms >= FOCUS_POLL_INTERVAL_MS) {
                (void)macos_focus_get_frontmost(
                    front_bundle, sizeof(front_bundle), front_app, sizeof(front_app)
                );
                frontmost_is_browser = macos_is_chromium_browser(front_bundle, front_app);
                last_focus_poll_ms = now;
            }

            int ws_clients = ws_server_client_count(ctx.ws);
            bool want_keys = bridge_should_run_keys(opts.keys_mode, ws_clients, frontmost_is_browser);

            if (!focus_initialized || want_keys != keys_active) {
                const char *app_label = front_app[0] ? front_app : (front_bundle[0] ? front_bundle : "app");
                if (!want_keys) {
                    if (keys_active) {
                        cg_mapper_release_all(&mapper);
                    }
                    printf("[mode] Foco en navegador (%s) + WebSocket activo -> modo Gamepad WebSocket (teclado/raton pausado)\n",
                           app_label);
                } else {
                    printf("[mode] Foco en app nativa (%s) -> modo teclado/raton CGEvent activo (%s)\n",
                           app_label, keys_profile.name);
                }
                fflush(stdout);
                keys_active = want_keys;
                focus_initialized = true;
            }

            if (keys_active) {
                cg_mapper_tick(&mapper, &snap);
            }
        }
    }

    printf("\nDeteniendo powera_bridge...\n");
    fflush(stdout);

    if (keys_enabled) {
        cg_mapper_release_all(&mapper);
    }
    gip_usb_stop(ctx.usb);
    ctx.usb = NULL;
    ws_server_destroy(ctx.ws);
    ctx.ws = NULL;
    cg_macos_emitter_destroy(mac_em);
    pthread_mutex_destroy(&ctx.lock);

    printf("powera_bridge detenido limpiamente.\n");
    return 0;
}
