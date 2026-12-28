#include "bridge_proto.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int64_t proto_epoch_ms(void) {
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

size_t bridge_format_state_json(const gip_gamepad_state_t *st, char *out, size_t out_size) {
    int64_t ts = proto_epoch_ms();
    if (!st || !st->connected) {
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

bool bridge_parse_rumble_message(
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
