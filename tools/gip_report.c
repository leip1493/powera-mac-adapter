#include "gip_report.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

typedef struct {
    uint8_t data[GIP_MAX_PACKET_SIZE];
    uint32_t len;
    uint64_t omitted_count;
    bool valid;
} gip_last_report_t;

typedef struct {
    bool seen;
    uint64_t total_count;
    uint64_t state_changes;
    uint32_t min_len;
    uint32_t max_len;
} gip_cmd_stats_t;

typedef struct {
    double rel_sec;
    char tag[8];
    uint8_t cmd;
    uint32_t len;
    uint32_t stored_len;
    uint8_t data[GIP_EVENT_MAX_BYTES];
    char decoded[192];
} gip_log_event_t;

struct gip_report {
    gip_cli_opts_t opts;
    gip_device_init_info_t init_info;

    time_t start_wall;
    double elapsed_sec;
    char finish_reason[256];

    uint64_t total_packets;
    uint64_t total_changes;
    uint64_t empty_packets;

    gip_last_report_t last_by_cmd[256];
    gip_cmd_stats_t cmd_stats[256];

    /* Decoded 0x20 input stats */
    bool has_input_0x20;
    uint8_t buttons1_seen;
    uint8_t buttons2_seen;
    uint8_t prev_buttons1;
    uint8_t prev_buttons2;
    bool has_prev_buttons;
    uint64_t buttons1_presses[8];
    uint64_t buttons2_presses[8];

    uint16_t lt_min, lt_max;
    uint16_t rt_min, rt_max;
    int16_t lx_min, lx_max;
    int16_t ly_min, ly_max;
    int16_t rx_min, rx_max;
    int16_t ry_min, ry_max;

    bool has_extra_bytes;
    uint32_t max_input_len;
    uint8_t extra_or_mask[GIP_MAX_EXTRA_BYTES];
    uint8_t extra_changed_mask[GIP_MAX_EXTRA_BYTES];
    uint8_t prev_extra[GIP_MAX_EXTRA_BYTES];
    uint32_t prev_extra_len;

    /* Decoded 0x07 Guide stats */
    uint64_t guide_events;
    uint64_t guide_presses;
    bool guide_prev_pressed;
    bool guide_ever_pressed;

    /* Relevant packet log */
    gip_log_event_t events[GIP_MAX_LOG_EVENTS];
    uint32_t event_count;
    uint64_t events_truncated;
};

static const char *kButtons1Names[8] = {
    "Rsv0(0x01)", "Rsv1(0x02)", "Menu", "View", "A", "B", "X", "Y"
};

static const char *kButtons2Names[8] = {
    "Up", "Down", "Left", "Right", "LB", "RB", "LS", "RS"
};

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t read_i16_le(const uint8_t *p) {
    uint16_t u = read_u16_le(p);
    int16_t s = 0;
    memcpy(&s, &u, sizeof(s));
    return s;
}

const char *gip_command_name(uint8_t cmd) {
    switch (cmd) {
        case 0x01: return "GIP_CMD_ACKNOWLEDGE";
        case 0x02: return "GIP_CMD_ANNOUNCE";
        case 0x03: return "GIP_CMD_STATUS";
        case 0x04: return "GIP_CMD_IDENTIFY";
        case 0x05: return "GIP_CMD_POWER";
        case 0x06: return "GIP_CMD_AUTHENTICATE";
        case 0x07: return "GIP_CMD_VIRTUAL_KEY";
        case 0x08: return "GIP_CMD_AUDIO_CONTROL";
        case 0x09: return "GIP_CMD_RUMBLE";
        case 0x0A: return "GIP_CMD_LED";
        case 0x20: return "GIP_CMD_INPUT";
        default:   return "GIP_CMD_UNKNOWN";
    }
}

bool gip_packets_same_state(const uint8_t *a, uint32_t len_a, const uint8_t *b, uint32_t len_b) {
    if (len_a != len_b) {
        return false;
    }
    if (len_a == 0) {
        return true;
    }
    if (a[0] != b[0]) {
        return false;
    }
    if (len_a >= 2 && a[1] != b[1]) {
        return false;
    }
    /* Ignora buf[2] (contador de secuencia GIP 0x00..0xFF) */
    if (len_a > 3) {
        uint32_t cmp_len = len_a;
        if (cmp_len > GIP_MAX_PACKET_SIZE) {
            cmp_len = GIP_MAX_PACKET_SIZE;
        }
        if (memcmp(a + 3, b + 3, cmp_len - 3) != 0) {
            return false;
        }
    }
    return true;
}

static void format_buttons_list(uint8_t b1, uint8_t b2, char *out, size_t out_size) {
    size_t pos = 0;
    bool any = false;
    out[0] = '\0';

    for (int bit = 0; bit < 8; bit++) {
        if (b1 & (1u << bit)) {
            int n = snprintf(out + pos, out_size - pos, "%s%s", any ? "," : "", kButtons1Names[bit]);
            if (n > 0 && (size_t)n < out_size - pos) {
                pos += (size_t)n;
            }
            any = true;
        }
    }
    for (int bit = 0; bit < 8; bit++) {
        if (b2 & (1u << bit)) {
            int n = snprintf(out + pos, out_size - pos, "%s%s", any ? "," : "", kButtons2Names[bit]);
            if (n > 0 && (size_t)n < out_size - pos) {
                pos += (size_t)n;
            }
            any = true;
        }
    }
    if (!any) {
        snprintf(out, out_size, "none");
    }
}

void gip_decode_summary(const uint8_t *buf, uint32_t len, char *out, size_t out_size) {
    if (!out || out_size == 0) {
        return;
    }
    out[0] = '\0';
    if (!buf || len == 0) {
        return;
    }

    uint8_t cmd = buf[0];
    if (cmd == 0x20 && len >= 18) {
        uint8_t b1 = buf[4];
        uint8_t b2 = buf[5];
        uint16_t lt = read_u16_le(buf + 6);
        uint16_t rt = read_u16_le(buf + 8);
        int16_t lx = read_i16_le(buf + 10);
        int16_t ly = read_i16_le(buf + 12);
        int16_t rx = read_i16_le(buf + 14);
        int16_t ry = read_i16_le(buf + 16);

        char btns[128];
        format_buttons_list(b1, b2, btns, sizeof(btns));

        int written = snprintf(
            out, out_size,
            "Btns=[%s] LT=%u RT=%u LX=%d LY=%d RX=%d RY=%d",
            btns, lt, rt, lx, ly, rx, ry
        );

        if (len > 18 && written > 0 && (size_t)written < out_size) {
            size_t pos = (size_t)written;
            int n = snprintf(out + pos, out_size - pos, " extra=");
            if (n > 0 && (size_t)n < out_size - pos) {
                pos += (size_t)n;
                uint32_t limit = len;
                bool truncated = false;
                if (limit > 18 + 12) {
                    limit = 18 + 12;
                    truncated = true;
                }
                for (uint32_t i = 18; i < limit && pos + 4 < out_size; i++) {
                    n = snprintf(out + pos, out_size - pos, "%s%02x", (i > 18) ? " " : "", buf[i]);
                    if (n > 0 && (size_t)n < out_size - pos) {
                        pos += (size_t)n;
                    }
                }
                if (truncated && pos + 4 < out_size) {
                    snprintf(out + pos, out_size - pos, "...");
                }
            }
        }
    } else if (cmd == 0x07 && len >= 5) {
        bool pressed = (buf[4] & 0x01) != 0;
        snprintf(out, out_size, "Guide=%s (b4=0x%02x)", pressed ? "PRESSED" : "RELEASED", buf[4]);
    }
}

gip_report_t *gip_report_create(const gip_cli_opts_t *opts) {
    gip_report_t *rep = (gip_report_t *)calloc(1, sizeof(*rep));
    if (!rep) {
        return NULL;
    }
    if (opts) {
        rep->opts = *opts;
    }
    rep->start_wall = time(NULL);
    snprintf(rep->finish_reason, sizeof(rep->finish_reason), "Desconocido");
    snprintf(rep->init_info.read_mode, sizeof(rep->init_info.read_mode), "No iniciado");
    snprintf(rep->init_info.dev_open_result, sizeof(rep->init_info.dev_open_result), "No intentado");
    snprintf(rep->init_info.config_result, sizeof(rep->init_info.config_result), "No consultado");
    snprintf(rep->init_info.intf_open_result, sizeof(rep->init_info.intf_open_result), "No intentado");
    snprintf(rep->init_info.init_gip_seq, sizeof(rep->init_info.init_gip_seq), "N/A");
    snprintf(rep->init_info.init_gip_result, sizeof(rep->init_info.init_gip_result), "No solicitado");
    return rep;
}

void gip_report_destroy(gip_report_t *rep) {
    free(rep);
}

gip_device_init_info_t *gip_report_init_info(gip_report_t *rep) {
    return rep ? &rep->init_info : NULL;
}

void gip_report_set_result(gip_report_t *rep, double elapsed_sec, const char *finish_reason) {
    if (!rep) {
        return;
    }
    rep->elapsed_sec = (elapsed_sec >= 0.0) ? elapsed_sec : 0.0;
    if (finish_reason && *finish_reason) {
        snprintf(rep->finish_reason, sizeof(rep->finish_reason), "%s", finish_reason);
    }
}

static void update_decoded_stats(gip_report_t *rep, const uint8_t *buf, uint32_t len, bool is_state_change) {
    uint8_t cmd = buf[0];
    if (cmd == 0x20 && len >= 18) {
        uint8_t b1 = buf[4];
        uint8_t b2 = buf[5];
        uint16_t lt = read_u16_le(buf + 6);
        uint16_t rt = read_u16_le(buf + 8);
        int16_t lx = read_i16_le(buf + 10);
        int16_t ly = read_i16_le(buf + 12);
        int16_t rx = read_i16_le(buf + 14);
        int16_t ry = read_i16_le(buf + 16);

        rep->buttons1_seen |= b1;
        rep->buttons2_seen |= b2;

        for (int bit = 0; bit < 8; bit++) {
            uint8_t mask = (uint8_t)(1u << bit);
            if ((b1 & mask) && (!rep->has_prev_buttons || !(rep->prev_buttons1 & mask))) {
                rep->buttons1_presses[bit]++;
            }
            if ((b2 & mask) && (!rep->has_prev_buttons || !(rep->prev_buttons2 & mask))) {
                rep->buttons2_presses[bit]++;
            }
        }
        rep->prev_buttons1 = b1;
        rep->prev_buttons2 = b2;
        rep->has_prev_buttons = true;

        if (!rep->has_input_0x20) {
            rep->has_input_0x20 = true;
            rep->lt_min = rep->lt_max = lt;
            rep->rt_min = rep->rt_max = rt;
            rep->lx_min = rep->lx_max = lx;
            rep->ly_min = rep->ly_max = ly;
            rep->rx_min = rep->rx_max = rx;
            rep->ry_min = rep->ry_max = ry;
            rep->max_input_len = len;
        } else {
            if (lt < rep->lt_min) rep->lt_min = lt;
            if (lt > rep->lt_max) rep->lt_max = lt;
            if (rt < rep->rt_min) rep->rt_min = rt;
            if (rt > rep->rt_max) rep->rt_max = rt;
            if (lx < rep->lx_min) rep->lx_min = lx;
            if (lx > rep->lx_max) rep->lx_max = lx;
            if (ly < rep->ly_min) rep->ly_min = ly;
            if (ly > rep->ly_max) rep->ly_max = ly;
            if (rx < rep->rx_min) rep->rx_min = rx;
            if (rx > rep->rx_max) rep->rx_max = rx;
            if (ry < rep->ry_min) rep->ry_min = ry;
            if (ry > rep->ry_max) rep->ry_max = ry;
            if (len > rep->max_input_len) rep->max_input_len = len;
        }

        if (len > 18) {
            rep->has_extra_bytes = true;
            uint32_t extra_len = len - 18;
            if (extra_len > GIP_MAX_EXTRA_BYTES) {
                extra_len = GIP_MAX_EXTRA_BYTES;
            }
            for (uint32_t i = 0; i < extra_len; i++) {
                uint8_t val = buf[18 + i];
                rep->extra_or_mask[i] |= val;
                if (i < rep->prev_extra_len) {
                    rep->extra_changed_mask[i] |= (uint8_t)(val ^ rep->prev_extra[i]);
                }
                rep->prev_extra[i] = val;
            }
            rep->prev_extra_len = extra_len;
        }
    } else if (cmd == 0x07 && len >= 5) {
        bool pressed = (buf[4] & 0x01) != 0;
        if (is_state_change) {
            rep->guide_events++;
        }
        if (pressed) {
            rep->guide_ever_pressed = true;
            if (!rep->guide_prev_pressed) {
                rep->guide_presses++;
            }
        }
        rep->guide_prev_pressed = pressed;
    }
}

static void print_hex_stdout(const uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        printf("%02x%s", buf[i], (i + 1 < len) ? " " : "");
    }
}

void gip_report_handle_packet(
    gip_report_t *rep,
    const uint8_t *buf,
    uint32_t len,
    double rel_sec,
    bool show_all
) {
    if (!rep) {
        return;
    }
    rep->total_packets++;

    if (len == 0) {
        rep->empty_packets++;
        printf("[%7.3fs] len=0 (paquete vacio)\n", rel_sec);
        fflush(stdout);
        return;
    }

    uint8_t cmd = buf[0];
    gip_cmd_stats_t *st = &rep->cmd_stats[cmd];
    if (!st->seen) {
        st->seen = true;
        st->min_len = len;
        st->max_len = len;
    } else {
        if (len < st->min_len) st->min_len = len;
        if (len > st->max_len) st->max_len = len;
    }
    st->total_count++;

    gip_last_report_t *slot = &rep->last_by_cmd[cmd];
    bool same_as_prev = slot->valid &&
                        gip_packets_same_state(slot->data, slot->len, buf, len);
    bool is_state_change = !same_as_prev;

    if (is_state_change) {
        st->state_changes++;
        rep->total_changes++;
    }

    update_decoded_stats(rep, buf, len, is_state_change);

    char decoded[192];
    decoded[0] = '\0';
    if (is_state_change || show_all) {
        gip_decode_summary(buf, len, decoded, sizeof(decoded));
    }

    if (is_state_change) {
        if (rep->event_count < GIP_MAX_LOG_EVENTS) {
            gip_log_event_t *ev = &rep->events[rep->event_count++];
            ev->rel_sec = rel_sec;
            snprintf(ev->tag, sizeof(ev->tag), "%s", !slot->valid ? "NEW" : "CHANGE");
            ev->cmd = cmd;
            ev->len = len;
            ev->stored_len = (len <= GIP_EVENT_MAX_BYTES) ? len : GIP_EVENT_MAX_BYTES;
            memcpy(ev->data, buf, ev->stored_len);
            snprintf(ev->decoded, sizeof(ev->decoded), "%s", decoded);
        } else {
            rep->events_truncated++;
        }
    }

    if (same_as_prev && !show_all) {
        slot->omitted_count++;
        return;
    }

    if (slot->omitted_count > 0) {
        printf("          (omitidos %llu paquetes sin cambio de estado de cmd=0x%02x)\n",
               (unsigned long long)slot->omitted_count, cmd);
        slot->omitted_count = 0;
    }

    const char *tag = !slot->valid ? "NEW" : (same_as_prev ? "SAME" : "CHANGE");
    printf("[%7.3fs] [%-6s] cmd=0x%02x (%-21s) len=%-2u | ",
           rel_sec, tag, cmd, gip_command_name(cmd), len);
    print_hex_stdout(buf, len);
    if (decoded[0] != '\0') {
        printf(" | %s", decoded);
    }
    printf("\n");
    fflush(stdout);

    uint32_t copy_len = (len <= GIP_MAX_PACKET_SIZE) ? len : GIP_MAX_PACKET_SIZE;
    memcpy(slot->data, buf, copy_len);
    slot->len = copy_len;
    slot->valid = true;
}

void gip_report_flush_omitted(gip_report_t *rep) {
    if (!rep) {
        return;
    }
    for (int cmd = 0; cmd < 256; cmd++) {
        if (rep->last_by_cmd[cmd].omitted_count > 0) {
            printf("          (omitidos %llu paquetes sin cambio de estado de cmd=0x%02x)\n",
                   (unsigned long long)rep->last_by_cmd[cmd].omitted_count, cmd);
            rep->last_by_cmd[cmd].omitted_count = 0;
        }
    }
}

uint64_t gip_report_total_packets(const gip_report_t *rep) {
    return rep ? rep->total_packets : 0;
}

uint64_t gip_report_total_changes(const gip_report_t *rep) {
    return rep ? rep->total_changes : 0;
}

static void fprint_md_cell(FILE *fp, const char *s) {
    if (!s || !*s) {
        fputs("-", fp);
        return;
    }
    for (const char *p = s; *p; p++) {
        if (*p == '|') {
            fputs("\\|", fp);
        } else if (*p == '\n' || *p == '\r') {
            fputc(' ', fp);
        } else {
            fputc(*p, fp);
        }
    }
}

static bool ensure_dir_exists(const char *dir) {
    if (!dir || !*dir) {
        return true;
    }
    if (mkdir(dir, 0755) == 0 || errno == EEXIST) {
        return true;
    }
    return false;
}

static bool ensure_parent_dirs(const char *filepath) {
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof(tmp), "%s", filepath) >= (int)sizeof(tmp)) {
        return false;
    }
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (!ensure_dir_exists(tmp)) {
                return false;
            }
            *p = '/';
        }
    }
    return true;
}

static void write_cli_options(FILE *fp, const gip_cli_opts_t *opts) {
    fputs("`--monitor", fp);
    if (opts->has_vid) fprintf(fp, " --vid 0x%04x", opts->vid);
    if (opts->has_pid) fprintf(fp, " --pid 0x%04x", opts->pid);
    if (opts->init_gip) fputs(" --init-gip", fp);
    fprintf(fp, " --duration %d", opts->duration_sec);
    if (opts->force_seize) fputs(" --seize", fp);
    if (opts->show_all) fputs(" --show-all", fp);
    if (opts->report_path && *opts->report_path) {
        fprintf(fp, " --report %s", opts->report_path);
    }
    fputs("`", fp);
}

static bool write_markdown_to_file(const gip_report_t *rep, const char *path) {
    if (!ensure_parent_dirs(path)) {
        fprintf(stderr, "Error: no se pudo crear directorio para '%s': %s\n", path, strerror(errno));
        return false;
    }

    FILE *fp = fopen(path, "w");
    if (!fp) {
        fprintf(stderr, "Error: no se pudo abrir informe '%s' para escritura: %s\n", path, strerror(errno));
        return false;
    }

    struct tm local_tm;
    localtime_r(&rep->start_wall, &local_tm);
    char date_buf[64];
    strftime(date_buf, sizeof(date_buf), "%Y-%m-%d %H:%M:%S %Z", &local_tm);

    /* 1. Encabezado general */
    fprintf(fp, "# Informe de corrida usb_probe\n\n");
    fprintf(fp, "- **Fecha y hora local:** %s\n", date_buf);
    fprintf(fp, "- **Opciones CLI:** ");
    write_cli_options(fp, &rep->opts);
    fprintf(fp, "\n");
    fprintf(fp, "- **Duración real:** %.2f s\n", rep->elapsed_sec);
    fprintf(fp, "- **Motivo de finalización:** %s\n", rep->finish_reason);
    fprintf(fp, "- **Total de paquetes recibidos:** %llu\n", (unsigned long long)rep->total_packets);
    fprintf(fp, "- **Cambios de estado relevantes (`NEW`/`CHANGE`, ignorando `buf[2]`):** %llu\n\n",
            (unsigned long long)rep->total_changes);

    /* 2. Dispositivo USB e inicialización */
    const gip_device_init_info_t *di = &rep->init_info;
    fprintf(fp, "## Dispositivo USB e inicialización\n\n");
    if (!di->found) {
        fprintf(fp, "- **Estado:** No se encontró el dispositivo USB objetivo.\n\n");
    } else {
        fprintf(fp, "| Campo | Valor |\n");
        fprintf(fp, "| --- | --- |\n");
        fprintf(fp, "| Product | "); fprint_md_cell(fp, di->product); fprintf(fp, " |\n");
        fprintf(fp, "| Vendor | "); fprint_md_cell(fp, di->vendor); fprintf(fp, " |\n");
        fprintf(fp, "| Serial | "); fprint_md_cell(fp, di->serial); fprintf(fp, " |\n");
        fprintf(fp, "| VID / PID | `0x%04x` / `0x%04x` |\n", di->id_vendor, di->id_product);
        fprintf(fp, "| bcdDevice | `0x%04x` |\n", di->bcd_device);
        fprintf(fp, "| locationID | `0x%08x` |\n", di->location_id);
        fprintf(fp, "| Apertura de dispositivo | "); fprint_md_cell(fp, di->dev_open_result); fprintf(fp, " |\n");
        if (di->has_initial_config) {
            fprintf(fp, "| Configuración inicial | `%u` |\n", di->initial_config);
        } else {
            fprintf(fp, "| Configuración inicial | No disponible |\n");
        }
        if (di->has_final_config) {
            fprintf(fp, "| Configuración final | `%u` (", di->final_config);
            fprint_md_cell(fp, di->config_result);
            fprintf(fp, ") |\n");
        } else {
            fprintf(fp, "| Configuración final | "); fprint_md_cell(fp, di->config_result); fprintf(fp, " |\n");
        }
        if (di->intf_selected) {
            fprintf(fp, "| Interfaz seleccionada | `#%u` (`class=0x%02x subclass=0x%02x protocol=0x%02x`) — ",
                    di->intf_num, di->intf_class, di->intf_subclass, di->intf_protocol);
            fprint_md_cell(fp, di->intf_open_result);
            fprintf(fp, " |\n");
        } else {
            fprintf(fp, "| Interfaz seleccionada | Ninguna — ");
            fprint_md_cell(fp, di->intf_open_result);
            fprintf(fp, " |\n");
        }
        fprintf(fp, "| Pipe Interrupt IN | `pipeRef=%u` (`maxPacketSize=%u`, modo: `%s`) |\n",
                di->in_pipe, di->in_max_pkt, di->read_mode);
        fprintf(fp, "| Pipe Interrupt OUT | `pipeRef=%u` |\n", di->out_pipe);
        fprintf(fp, "| Secuencia `--init-gip` | `%s` — ", di->init_gip_seq);
        fprint_md_cell(fp, di->init_gip_result);
        fprintf(fp, " |\n\n");
    }

    /* 3. Resumen por comando GIP */
    fprintf(fp, "## Resumen por comando GIP\n\n");
    bool any_cmd = false;
    for (int c = 0; c < 256; c++) {
        if (rep->cmd_stats[c].seen) {
            any_cmd = true;
            break;
        }
    }
    if (!any_cmd) {
        fprintf(fp, "_No se recibieron paquetes GIP durante la corrida._\n\n");
    } else {
        fprintf(fp, "| Cmd | Nombre | Total recibidos | Cambios de estado | Min len | Max len |\n");
        fprintf(fp, "| --- | --- | ---: | ---: | ---: | ---: |\n");
        for (int c = 0; c < 256; c++) {
            const gip_cmd_stats_t *st = &rep->cmd_stats[c];
            if (!st->seen) continue;
            fprintf(fp, "| `0x%02x` | `%s` | %llu | %llu | %u | %u |\n",
                    c, gip_command_name((uint8_t)c),
                    (unsigned long long)st->total_count,
                    (unsigned long long)st->state_changes,
                    st->min_len, st->max_len);
        }
        if (rep->empty_packets > 0) {
            fprintf(fp, "\n- Paquetes vacíos (`len=0`): %llu\n", (unsigned long long)rep->empty_packets);
        }
        fprintf(fp, "\n");
    }

    /* 4. Entradas decodificadas */
    fprintf(fp, "## Entradas decodificadas\n\n");

    fprintf(fp, "### Botones observados (`cmd 0x20`)\n\n");
    if (!rep->has_input_0x20) {
        fprintf(fp, "_No se recibieron paquetes `GIP_CMD_INPUT` (`0x20`, `len >= 18`)._\n\n");
    } else {
        bool any_btn = false;
        fprintf(fp, "- **Máscaras acumuladas:** `buttons1=0x%02x`, `buttons2=0x%02x`\n",
                rep->buttons1_seen, rep->buttons2_seen);
        fprintf(fp, "- **Botones presionados:** ");
        for (int bit = 0; bit < 8; bit++) {
            if (rep->buttons1_seen & (1u << bit)) {
                fprintf(fp, "%s`%s` (%llu)", any_btn ? ", " : "",
                        kButtons1Names[bit], (unsigned long long)rep->buttons1_presses[bit]);
                any_btn = true;
            }
        }
        for (int bit = 0; bit < 8; bit++) {
            if (rep->buttons2_seen & (1u << bit)) {
                fprintf(fp, "%s`%s` (%llu)", any_btn ? ", " : "",
                        kButtons2Names[bit], (unsigned long long)rep->buttons2_presses[bit]);
                any_btn = true;
            }
        }
        if (!any_btn) {
            fprintf(fp, "Ninguno");
        }
        fprintf(fp, "\n\n");

        fprintf(fp, "### Gatillos y sticks (`cmd 0x20`)\n\n");
        fprintf(fp, "| Eje | Mínimo | Máximo |\n");
        fprintf(fp, "| --- | ---: | ---: |\n");
        fprintf(fp, "| `LT` (`uint16_le`) | %u | %u |\n", rep->lt_min, rep->lt_max);
        fprintf(fp, "| `RT` (`uint16_le`) | %u | %u |\n", rep->rt_min, rep->rt_max);
        fprintf(fp, "| `LX` (`int16_le`) | %d | %d |\n", rep->lx_min, rep->lx_max);
        fprintf(fp, "| `LY` (`int16_le`) | %d | %d |\n", rep->ly_min, rep->ly_max);
        fprintf(fp, "| `RX` (`int16_le`) | %d | %d |\n", rep->rx_min, rep->rx_max);
        fprintf(fp, "| `RY` (`int16_le`) | %d | %d |\n\n", rep->ry_min, rep->ry_max);

        fprintf(fp, "### Bytes extra en `cmd 0x20` (`len > 18`)\n\n");
        if (!rep->has_extra_bytes) {
            fprintf(fp, "_No se observaron bytes extra (`len <= 18`)._\n\n");
        } else {
            uint32_t extra_len = (rep->max_input_len > 18) ? (rep->max_input_len - 18) : 0;
            if (extra_len > GIP_MAX_EXTRA_BYTES) extra_len = GIP_MAX_EXTRA_BYTES;
            fprintf(fp, "- **Longitud máxima observada:** %u bytes (`%u` bytes extra desde `buf[18]`)\n",
                    rep->max_input_len, rep->max_input_len - 18);
            bool any_nonzero = false;
            for (uint32_t i = 0; i < extra_len; i++) {
                if (rep->extra_or_mask[i] != 0 || rep->extra_changed_mask[i] != 0) {
                    if (!any_nonzero) {
                        fprintf(fp, "\n| Offset | Bits activados (OR) | Bits con cambio (XOR) |\n");
                        fprintf(fp, "| --- | --- | --- |\n");
                        any_nonzero = true;
                    }
                    fprintf(fp, "| `buf[%u]` | `0x%02x` | `0x%02x` |\n",
                            18 + i, rep->extra_or_mask[i], rep->extra_changed_mask[i]);
                }
            }
            if (!any_nonzero) {
                fprintf(fp, "- Todos los bytes extra observados permanecieron en `0x00`.\n");
            }
            fprintf(fp, "\n");
        }
    }

    fprintf(fp, "### Eventos Guide (`cmd 0x07`)\n\n");
    if (rep->cmd_stats[0x07].seen) {
        fprintf(fp, "- **Total de paquetes `0x07`:** %llu\n",
                (unsigned long long)rep->cmd_stats[0x07].total_count);
        fprintf(fp, "- **Cambios de estado `0x07`:** %llu\n",
                (unsigned long long)rep->guide_events);
        fprintf(fp, "- **Pulsaciones de Guide detectadas:** %llu\n\n",
                (unsigned long long)rep->guide_presses);
    } else {
        fprintf(fp, "_No se observaron eventos `GIP_CMD_VIRTUAL_KEY` (`0x07`)._\n\n");
    }

    /* 5. Registro de paquetes relevantes */
    fprintf(fp, "## Registro de paquetes relevantes\n\n");
    if (rep->event_count == 0) {
        fprintf(fp, "_Sin paquetes relevantes registrados._\n");
    } else {
        fprintf(fp, "| Tiempo | Tipo | Cmd | Len | Hex | Decodificación |\n");
        fprintf(fp, "| ---: | --- | --- | ---: | --- | --- |\n");
        for (uint32_t i = 0; i < rep->event_count; i++) {
            const gip_log_event_t *ev = &rep->events[i];
            fprintf(fp, "| `%.3fs` | `%s` | `0x%02x` | %u | `",
                    ev->rel_sec, ev->tag, ev->cmd, ev->len);
            for (uint32_t j = 0; j < ev->stored_len; j++) {
                fprintf(fp, "%02x%s", ev->data[j], (j + 1 < ev->stored_len) ? " " : "");
            }
            if (ev->len > ev->stored_len) {
                fputs(" ...", fp);
            }
            fputs("` | ", fp);
            if (ev->decoded[0] != '\0') {
                fprint_md_cell(fp, ev->decoded);
            } else {
                fputs("-", fp);
            }
            fputs(" |\n", fp);
        }
        if (rep->events_truncated > 0) {
            fprintf(fp, "\n> Nota: Se omitieron **%llu** eventos relevantes adicionales (límite máximo del informe: %u eventos).\n",
                    (unsigned long long)rep->events_truncated, (unsigned int)GIP_MAX_LOG_EVENTS);
        }
    }

    if (fclose(fp) != 0) {
        fprintf(stderr, "Error al cerrar informe '%s': %s\n", path, strerror(errno));
        return false;
    }
    return true;
}

bool gip_report_write(
    const gip_report_t *rep,
    char *out_primary_path,
    size_t primary_size,
    char *out_secondary_path,
    size_t secondary_size
) {
    if (out_primary_path && primary_size > 0) out_primary_path[0] = '\0';
    if (out_secondary_path && secondary_size > 0) out_secondary_path[0] = '\0';
    if (!rep) {
        return false;
    }

    if (rep->opts.report_path && *rep->opts.report_path) {
        if (!write_markdown_to_file(rep, rep->opts.report_path)) {
            return false;
        }
        if (out_primary_path && primary_size > 0) {
            snprintf(out_primary_path, primary_size, "%s", rep->opts.report_path);
        }
        return true;
    }

    if (!ensure_dir_exists("reports")) {
        fprintf(stderr, "Error: no se pudo crear directorio 'reports': %s\n", strerror(errno));
        return false;
    }

    struct tm local_tm;
    localtime_r(&rep->start_wall, &local_tm);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local_tm);

    char run_path[128];
    snprintf(run_path, sizeof(run_path), "reports/run-%s.md", stamp);
    const char *latest_path = "reports/latest.md";

    bool ok_run = write_markdown_to_file(rep, run_path);
    bool ok_latest = write_markdown_to_file(rep, latest_path);

    if (ok_run && out_primary_path && primary_size > 0) {
        snprintf(out_primary_path, primary_size, "%s", run_path);
    }
    if (ok_latest && out_secondary_path && secondary_size > 0) {
        snprintf(out_secondary_path, secondary_size, "%s", latest_path);
    }
    return ok_run && ok_latest;
}
