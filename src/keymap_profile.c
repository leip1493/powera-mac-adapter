#include "keymap_profile.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const char *name;
    uint16_t keycode;
} key_entry_t;

/* macOS ANSI virtual keycodes verified against Carbon HIToolbox Events.h */
static const key_entry_t k_key_table[] = {
    /* Letters */
    {"a", 0x00}, {"s", 0x01}, {"d", 0x02}, {"f", 0x03}, {"h", 0x04},
    {"g", 0x05}, {"z", 0x06}, {"x", 0x07}, {"c", 0x08}, {"v", 0x09},
    {"b", 0x0B}, {"q", 0x0C}, {"w", 0x0D}, {"e", 0x0E}, {"r", 0x0F},
    {"y", 0x10}, {"t", 0x11}, {"o", 0x1F}, {"u", 0x20}, {"i", 0x22},
    {"p", 0x23}, {"l", 0x25}, {"j", 0x26}, {"k", 0x28}, {"n", 0x2D},
    {"m", 0x2E},

    /* Digits */
    {"1", 0x12}, {"2", 0x13}, {"3", 0x14}, {"4", 0x15}, {"6", 0x16},
    {"5", 0x17}, {"9", 0x19}, {"7", 0x1A}, {"8", 0x1C}, {"0", 0x1D},

    /* Symbols */
    {"equal", 0x18}, {"minus", 0x1B}, {"right_bracket", 0x1E},
    {"left_bracket", 0x21}, {"quote", 0x27}, {"semicolon", 0x29},
    {"backslash", 0x2A}, {"comma", 0x2B}, {"slash", 0x2C},
    {"period", 0x2F}, {"grave", 0x32},

    /* Special */
    {"return", 0x24}, {"enter", 0x24}, {"tab", 0x30}, {"space", 0x31},
    {"backspace", 0x33}, {"delete", 0x33}, {"escape", 0x35}, {"esc", 0x35},
    {"forward_delete", 0x75}, {"home", 0x73}, {"page_up", 0x74},
    {"end", 0x77}, {"page_down", 0x79},
    {"left", 0x7B}, {"right", 0x7C}, {"down", 0x7D}, {"up", 0x7E},

    /* Modifiers as standalone keys */
    {"cmd", 0x37}, {"command", 0x37}, {"left_cmd", 0x37}, {"right_cmd", 0x36},
    {"shift", 0x38}, {"left_shift", 0x38}, {"right_shift", 0x3C},
    {"alt", 0x3A}, {"option", 0x3A}, {"left_alt", 0x3A}, {"right_alt", 0x3D},
    {"ctrl", 0x3B}, {"control", 0x3B}, {"left_ctrl", 0x3B}, {"right_ctrl", 0x3E},

    /* Function keys */
    {"f1", 0x7A}, {"f2", 0x78}, {"f3", 0x63}, {"f4", 0x76},
    {"f5", 0x60}, {"f6", 0x61}, {"f7", 0x62}, {"f8", 0x64},
    {"f9", 0x65}, {"f10", 0x6D}, {"f11", 0x67}, {"f12", 0x6F},

    {NULL, 0}
};

static const char *k_button_names[KEYMAP_BUTTON_COUNT] = {
    "a", "b", "x", "y",
    "lb", "rb", "lt", "rt",
    "view", "menu", "ls", "rs",
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
    "guide", "share"
};

static void set_err(char *err, size_t err_size, const char *fmt, ...) {
    if (!err || err_size == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, err_size, fmt, ap);
    va_end(ap);
}

const char *keymap_button_name(int index) {
    if (index < 0 || index >= KEYMAP_BUTTON_COUNT) {
        return "unknown";
    }
    return k_button_names[index];
}

static int button_index_from_name(const char *name) {
    for (int i = 0; i < KEYMAP_BUTTON_COUNT; i++) {
        if (strcasecmp(name, k_button_names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

static bool lookup_keycode(const char *name, uint16_t *out) {
    for (int i = 0; k_key_table[i].name != NULL; i++) {
        if (strcasecmp(name, k_key_table[i].name) == 0) {
            *out = k_key_table[i].keycode;
            return true;
        }
    }
    return false;
}

static uint8_t modifier_bit_from_name(const char *name) {
    if (strcasecmp(name, "cmd") == 0 ||
        strcasecmp(name, "command") == 0 ||
        strcasecmp(name, "meta") == 0 ||
        strcasecmp(name, "super") == 0) {
        return KEYMAP_MOD_CMD;
    }
    if (strcasecmp(name, "shift") == 0) {
        return KEYMAP_MOD_SHIFT;
    }
    if (strcasecmp(name, "alt") == 0 ||
        strcasecmp(name, "option") == 0 ||
        strcasecmp(name, "opt") == 0) {
        return KEYMAP_MOD_ALT;
    }
    if (strcasecmp(name, "ctrl") == 0 ||
        strcasecmp(name, "control") == 0) {
        return KEYMAP_MOD_CTRL;
    }
    return 0;
}

static void trim_inplace(char *s) {
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    char *start = s;
    while (*start && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
}

bool keymap_parse_action(const char *spec, keymap_action_t *out, char *err, size_t err_size) {
    if (!out) {
        set_err(err, err_size, "Internal error: NULL action output");
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!spec) {
        return true;
    }

    char buf[128];
    snprintf(buf, sizeof(buf), "%s", spec);
    trim_inplace(buf);

    if (buf[0] == '\0' ||
        strcasecmp(buf, "none") == 0 ||
        strcasecmp(buf, "disabled") == 0) {
        out->type = KEYMAP_ACTION_NONE;
        snprintf(out->label, sizeof(out->label), "none");
        return true;
    }

    if (strcasecmp(buf, "mouse_left") == 0 || strcasecmp(buf, "lmb") == 0) {
        out->type = KEYMAP_ACTION_MOUSE_BUTTON;
        out->mouse_btn = KEYMAP_MOUSE_LEFT;
        snprintf(out->label, sizeof(out->label), "mouse_left");
        return true;
    }
    if (strcasecmp(buf, "mouse_right") == 0 || strcasecmp(buf, "rmb") == 0) {
        out->type = KEYMAP_ACTION_MOUSE_BUTTON;
        out->mouse_btn = KEYMAP_MOUSE_RIGHT;
        snprintf(out->label, sizeof(out->label), "mouse_right");
        return true;
    }
    if (strcasecmp(buf, "mouse_middle") == 0 || strcasecmp(buf, "mmb") == 0) {
        out->type = KEYMAP_ACTION_MOUSE_BUTTON;
        out->mouse_btn = KEYMAP_MOUSE_MIDDLE;
        snprintf(out->label, sizeof(out->label), "mouse_middle");
        return true;
    }

    /* Split combo tokens by '+' */
    char work[128];
    snprintf(work, sizeof(work), "%s", buf);
    char *tokens[8];
    int token_count = 0;

    char *cursor = work;
    while (token_count < 8) {
        char *plus = strchr(cursor, '+');
        if (plus) {
            *plus = '\0';
        }
        trim_inplace(cursor);
        if (cursor[0] == '\0') {
            set_err(err, err_size, "Invalid empty token in action '%s'", spec);
            return false;
        }
        tokens[token_count++] = cursor;
        if (!plus) {
            break;
        }
        cursor = plus + 1;
    }

    if (token_count > 1) {
        uint8_t mods = 0;
        for (int i = 0; i < token_count - 1; i++) {
            uint8_t bit = modifier_bit_from_name(tokens[i]);
            if (bit == 0) {
                set_err(err, err_size, "Unknown modifier '%s' in action '%s'", tokens[i], spec);
                return false;
            }
            mods |= bit;
        }
        uint16_t kc = 0;
        if (!lookup_keycode(tokens[token_count - 1], &kc)) {
            set_err(err, err_size, "Unknown key '%s' in action '%s'", tokens[token_count - 1], spec);
            return false;
        }
        out->type = KEYMAP_ACTION_KEY;
        out->keycode = kc;
        out->modifiers = mods;
        snprintf(out->label, sizeof(out->label), "%s", buf);
        return true;
    }

    uint16_t kc = 0;
    if (!lookup_keycode(tokens[0], &kc)) {
        set_err(err, err_size, "Unknown key or action '%s'", spec);
        return false;
    }
    out->type = KEYMAP_ACTION_KEY;
    out->keycode = kc;
    out->modifiers = 0;
    snprintf(out->label, sizeof(out->label), "%s", buf);
    return true;
}

static void must_set_action(keymap_action_t *dst, const char *spec) {
    (void)keymap_parse_action(spec, dst, NULL, 0);
}

void keymap_profile_init_default(keymap_profile_t *out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "FPS WASD");
    snprintf(out->description, sizeof(out->description),
             "WASD on left stick, smooth mouse look on right stick, triggers for aim/fire.");
    out->deadzone = 0.10;
    out->trigger_threshold = 0.35;

    out->left_stick.mode = KEYMAP_STICK_KEYS;
    out->left_stick.threshold = 0.35;
    out->left_stick.sensitivity = 14.0;
    out->left_stick.curve = 1.6;
    must_set_action(&out->left_stick.up, "w");
    must_set_action(&out->left_stick.down, "s");
    must_set_action(&out->left_stick.left, "a");
    must_set_action(&out->left_stick.right, "d");

    out->right_stick.mode = KEYMAP_STICK_MOUSE;
    out->right_stick.threshold = 0.35;
    out->right_stick.sensitivity = 16.0;
    out->right_stick.curve = 1.6;
    out->right_stick.invert_y = false;

    must_set_action(&out->buttons[0], "space");       /* a */
    must_set_action(&out->buttons[1], "c");           /* b */
    must_set_action(&out->buttons[2], "r");           /* x */
    must_set_action(&out->buttons[3], "e");           /* y */
    must_set_action(&out->buttons[4], "q");           /* lb */
    must_set_action(&out->buttons[5], "f");           /* rb */
    must_set_action(&out->buttons[6], "mouse_right"); /* lt */
    must_set_action(&out->buttons[7], "mouse_left");  /* rt */
    must_set_action(&out->buttons[8], "tab");         /* view */
    must_set_action(&out->buttons[9], "escape");      /* menu */
    must_set_action(&out->buttons[10], "left_shift"); /* ls */
    must_set_action(&out->buttons[11], "v");          /* rs */
    must_set_action(&out->buttons[12], "1");          /* dpad_up */
    must_set_action(&out->buttons[13], "2");          /* dpad_down */
    must_set_action(&out->buttons[14], "3");          /* dpad_left */
    must_set_action(&out->buttons[15], "4");          /* dpad_right */
    must_set_action(&out->buttons[16], "none");       /* guide */
    must_set_action(&out->buttons[17], "m");          /* share */
}

/* ==================== Strict recursive-descent JSON parser ==================== */

typedef struct {
    const char *p;
    char *err;
    size_t err_size;
} json_cursor_t;

static void skip_ws(json_cursor_t *c) {
    while (*c->p && isspace((unsigned char)*c->p)) {
        c->p++;
    }
}

static bool parse_json_string(json_cursor_t *c, char *out, size_t out_size) {
    skip_ws(c);
    if (*c->p != '"') {
        set_err(c->err, c->err_size, "Expected JSON string");
        return false;
    }
    c->p++;
    size_t pos = 0;
    while (*c->p && *c->p != '"') {
        char ch = *c->p++;
        if (ch == '\\') {
            char esc = *c->p++;
            switch (esc) {
                case '"':  ch = '"'; break;
                case '\\': ch = '\\'; break;
                case '/':  ch = '/'; break;
                case 'n':  ch = '\n'; break;
                case 'r':  ch = '\r'; break;
                case 't':  ch = '\t'; break;
                case 'b':  ch = '\b'; break;
                case 'f':  ch = '\f'; break;
                default:
                    set_err(c->err, c->err_size, "Unsupported escape '\\%c' in string", esc);
                    return false;
            }
        } else if ((unsigned char)ch < 0x20) {
            set_err(c->err, c->err_size, "Unescaped control character in string");
            return false;
        }
        if (pos + 1 < out_size) {
            out[pos++] = ch;
        }
    }
    if (*c->p != '"') {
        set_err(c->err, c->err_size, "Unterminated JSON string");
        return false;
    }
    c->p++;
    if (out_size > 0) {
        out[pos] = '\0';
    }
    return true;
}

static bool parse_json_number(json_cursor_t *c, double *out) {
    skip_ws(c);
    char *end = NULL;
    errno = 0;
    double val = strtod(c->p, &end);
    if (!end || end == c->p || errno == ERANGE || !isfinite(val)) {
        set_err(c->err, c->err_size, "Invalid JSON number");
        return false;
    }
    c->p = end;
    *out = val;
    return true;
}

static bool parse_json_bool(json_cursor_t *c, bool *out) {
    skip_ws(c);
    if (strncmp(c->p, "true", 4) == 0) {
        c->p += 4;
        *out = true;
        return true;
    }
    if (strncmp(c->p, "false", 5) == 0) {
        c->p += 5;
        *out = false;
        return true;
    }
    set_err(c->err, c->err_size, "Expected JSON boolean");
    return false;
}

static bool skip_json_value(json_cursor_t *c, int depth) {
    if (depth > 32) {
        set_err(c->err, c->err_size, "JSON nesting too deep");
        return false;
    }
    skip_ws(c);
    if (*c->p == '"') {
        char dummy[16];
        return parse_json_string(c, dummy, sizeof(dummy));
    }
    if (*c->p == '{') {
        c->p++;
        skip_ws(c);
        if (*c->p == '}') {
            c->p++;
            return true;
        }
        while (true) {
            char key[64];
            if (!parse_json_string(c, key, sizeof(key))) return false;
            skip_ws(c);
            if (*c->p != ':') {
                set_err(c->err, c->err_size, "Expected ':' in JSON object");
                return false;
            }
            c->p++;
            if (!skip_json_value(c, depth + 1)) return false;
            skip_ws(c);
            if (*c->p == ',') {
                c->p++;
                continue;
            }
            if (*c->p == '}') {
                c->p++;
                return true;
            }
            set_err(c->err, c->err_size, "Expected ',' or '}' in JSON object");
            return false;
        }
    }
    if (*c->p == '[') {
        c->p++;
        skip_ws(c);
        if (*c->p == ']') {
            c->p++;
            return true;
        }
        while (true) {
            if (!skip_json_value(c, depth + 1)) return false;
            skip_ws(c);
            if (*c->p == ',') {
                c->p++;
                continue;
            }
            if (*c->p == ']') {
                c->p++;
                return true;
            }
            set_err(c->err, c->err_size, "Expected ',' or ']' in JSON array");
            return false;
        }
    }
    if (strncmp(c->p, "true", 4) == 0) {
        c->p += 4;
        return true;
    }
    if (strncmp(c->p, "false", 5) == 0) {
        c->p += 5;
        return true;
    }
    if (strncmp(c->p, "null", 4) == 0) {
        c->p += 4;
        return true;
    }
    double dummy_num = 0.0;
    return parse_json_number(c, &dummy_num);
}

static bool parse_stick_mode(const char *s, keymap_stick_mode_t *out) {
    if (strcasecmp(s, "disabled") == 0 || strcasecmp(s, "none") == 0) {
        *out = KEYMAP_STICK_DISABLED;
        return true;
    }
    if (strcasecmp(s, "keys") == 0) {
        *out = KEYMAP_STICK_KEYS;
        return true;
    }
    if (strcasecmp(s, "mouse") == 0) {
        *out = KEYMAP_STICK_MOUSE;
        return true;
    }
    if (strcasecmp(s, "scroll") == 0) {
        *out = KEYMAP_STICK_SCROLL;
        return true;
    }
    return false;
}

static bool parse_stick_object(json_cursor_t *c, keymap_stick_cfg_t *stick, const char *stick_name) {
    skip_ws(c);
    if (*c->p != '{') {
        set_err(c->err, c->err_size, "Expected object for '%s'", stick_name);
        return false;
    }
    c->p++;
    skip_ws(c);
    if (*c->p == '}') {
        c->p++;
        return true;
    }

    while (true) {
        char key[64];
        if (!parse_json_string(c, key, sizeof(key))) return false;
        skip_ws(c);
        if (*c->p != ':') {
            set_err(c->err, c->err_size, "Expected ':' after '%s.%s'", stick_name, key);
            return false;
        }
        c->p++;

        if (strcmp(key, "mode") == 0) {
            char mode_str[32];
            if (!parse_json_string(c, mode_str, sizeof(mode_str))) return false;
            if (!parse_stick_mode(mode_str, &stick->mode)) {
                set_err(c->err, c->err_size, "Unknown stick mode '%s' in '%s'", mode_str, stick_name);
                return false;
            }
        } else if (strcmp(key, "threshold") == 0) {
            double v = 0.0;
            if (!parse_json_number(c, &v)) return false;
            if (v < 0.05 || v > 0.95) {
                set_err(c->err, c->err_size, "%s.threshold must be between 0.05 and 0.95", stick_name);
                return false;
            }
            stick->threshold = v;
        } else if (strcmp(key, "sensitivity") == 0) {
            double v = 0.0;
            if (!parse_json_number(c, &v)) return false;
            if (v < 0.1 || v > 200.0) {
                set_err(c->err, c->err_size, "%s.sensitivity must be between 0.1 and 200.0", stick_name);
                return false;
            }
            stick->sensitivity = v;
        } else if (strcmp(key, "curve") == 0) {
            double v = 0.0;
            if (!parse_json_number(c, &v)) return false;
            if (v < 1.0 || v > 4.0) {
                set_err(c->err, c->err_size, "%s.curve must be between 1.0 and 4.0", stick_name);
                return false;
            }
            stick->curve = v;
        } else if (strcmp(key, "invert_y") == 0) {
            bool b = false;
            if (!parse_json_bool(c, &b)) return false;
            stick->invert_y = b;
        } else if (strcmp(key, "up") == 0 || strcmp(key, "down") == 0 ||
                   strcmp(key, "left") == 0 || strcmp(key, "right") == 0) {
            char action_str[64];
            if (!parse_json_string(c, action_str, sizeof(action_str))) return false;
            keymap_action_t *dst = &stick->up;
            if (strcmp(key, "down") == 0) dst = &stick->down;
            else if (strcmp(key, "left") == 0) dst = &stick->left;
            else if (strcmp(key, "right") == 0) dst = &stick->right;
            if (!keymap_parse_action(action_str, dst, c->err, c->err_size)) return false;
        } else {
            if (!skip_json_value(c, 1)) return false;
        }

        skip_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == '}') {
            c->p++;
            return true;
        }
        set_err(c->err, c->err_size, "Expected ',' or '}' in '%s'", stick_name);
        return false;
    }
}

static bool parse_buttons_object(json_cursor_t *c, keymap_profile_t *p) {
    skip_ws(c);
    if (*c->p != '{') {
        set_err(c->err, c->err_size, "Expected object for 'buttons'");
        return false;
    }
    c->p++;
    skip_ws(c);
    if (*c->p == '}') {
        c->p++;
        return true;
    }

    while (true) {
        char key[64];
        if (!parse_json_string(c, key, sizeof(key))) return false;
        skip_ws(c);
        if (*c->p != ':') {
            set_err(c->err, c->err_size, "Expected ':' after 'buttons.%s'", key);
            return false;
        }
        c->p++;

        int idx = button_index_from_name(key);
        if (idx < 0) {
            set_err(c->err, c->err_size, "Unknown button key '%s' in 'buttons'", key);
            return false;
        }

        char action_str[64];
        if (!parse_json_string(c, action_str, sizeof(action_str))) return false;
        if (!keymap_parse_action(action_str, &p->buttons[idx], c->err, c->err_size)) {
            return false;
        }

        skip_ws(c);
        if (*c->p == ',') {
            c->p++;
            continue;
        }
        if (*c->p == '}') {
            c->p++;
            return true;
        }
        set_err(c->err, c->err_size, "Expected ',' or '}' in 'buttons'");
        return false;
    }
}

bool keymap_profile_load_json_string(const char *json, keymap_profile_t *out, char *err, size_t err_size) {
    if (!json || !out) {
        set_err(err, err_size, "NULL json or output profile");
        return false;
    }

    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "Custom");
    out->deadzone = 0.10;
    out->trigger_threshold = 0.35;
    out->left_stick.mode = KEYMAP_STICK_DISABLED;
    out->left_stick.threshold = 0.35;
    out->left_stick.sensitivity = 14.0;
    out->left_stick.curve = 1.6;
    out->right_stick.mode = KEYMAP_STICK_DISABLED;
    out->right_stick.threshold = 0.35;
    out->right_stick.sensitivity = 14.0;
    out->right_stick.curve = 1.6;

    json_cursor_t c = { json, err, err_size };
    skip_ws(&c);
    if (*c.p != '{') {
        set_err(err, err_size, "Profile JSON must start with '{'");
        return false;
    }
    c.p++;
    skip_ws(&c);
    if (*c.p != '}') {
        while (true) {
            char key[64];
            if (!parse_json_string(&c, key, sizeof(key))) return false;
            skip_ws(&c);
            if (*c.p != ':') {
                set_err(err, err_size, "Expected ':' after key '%s'", key);
                return false;
            }
            c.p++;

            if (strcmp(key, "name") == 0) {
                if (!parse_json_string(&c, out->name, sizeof(out->name))) return false;
            } else if (strcmp(key, "description") == 0) {
                if (!parse_json_string(&c, out->description, sizeof(out->description))) return false;
            } else if (strcmp(key, "deadzone") == 0) {
                double v = 0.0;
                if (!parse_json_number(&c, &v)) return false;
                if (v < 0.0 || v > 0.4) {
                    set_err(err, err_size, "deadzone must be between 0.0 and 0.4");
                    return false;
                }
                out->deadzone = v;
            } else if (strcmp(key, "trigger_threshold") == 0) {
                double v = 0.0;
                if (!parse_json_number(&c, &v)) return false;
                if (v < 0.05 || v > 0.95) {
                    set_err(err, err_size, "trigger_threshold must be between 0.05 and 0.95");
                    return false;
                }
                out->trigger_threshold = v;
            } else if (strcmp(key, "left_stick") == 0) {
                if (!parse_stick_object(&c, &out->left_stick, "left_stick")) return false;
            } else if (strcmp(key, "right_stick") == 0) {
                if (!parse_stick_object(&c, &out->right_stick, "right_stick")) return false;
            } else if (strcmp(key, "buttons") == 0) {
                if (!parse_buttons_object(&c, out)) return false;
            } else {
                if (!skip_json_value(&c, 1)) return false;
            }

            skip_ws(&c);
            if (*c.p == ',') {
                c.p++;
                continue;
            }
            if (*c.p == '}') {
                break;
            }
            set_err(err, err_size, "Expected ',' or '}' at root of JSON profile");
            return false;
        }
    }
    c.p++;
    skip_ws(&c);
    if (*c.p != '\0') {
        set_err(err, err_size, "Unexpected trailing characters after JSON object");
        return false;
    }
    return true;
}

bool keymap_profile_load_file(const char *path, keymap_profile_t *out, char *err, size_t err_size) {
    if (!path || !out) {
        set_err(err, err_size, "NULL path or output profile");
        return false;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        set_err(err, err_size, "Could not open '%s': %s", path, strerror(errno));
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        set_err(err, err_size, "Could not seek '%s'", path);
        return false;
    }
    long size = ftell(fp);
    if (size < 0 || size > 1024 * 1024) {
        fclose(fp);
        set_err(err, err_size, "Profile file size invalid or exceeds 1 MiB");
        return false;
    }
    rewind(fp);

    char *buf = (char *)malloc((size_t)size + 1);
    if (!buf) {
        fclose(fp);
        set_err(err, err_size, "Out of memory reading '%s'", path);
        return false;
    }
    size_t read_n = fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    buf[read_n] = '\0';

    bool ok = keymap_profile_load_json_string(buf, out, err, err_size);
    free(buf);
    return ok;
}

static const char *stick_mode_name(keymap_stick_mode_t m) {
    switch (m) {
        case KEYMAP_STICK_KEYS:   return "keys";
        case KEYMAP_STICK_MOUSE:  return "mouse";
        case KEYMAP_STICK_SCROLL: return "scroll";
        default:                  return "disabled";
    }
}

static void print_stick_summary(const char *label, const keymap_stick_cfg_t *s, FILE *fp) {
    fprintf(fp, "  %-11s : %s", label, stick_mode_name(s->mode));
    if (s->mode == KEYMAP_STICK_KEYS) {
        fprintf(fp, " (thr=%.2f, up=%s, down=%s, left=%s, right=%s)",
                s->threshold,
                s->up.label[0] ? s->up.label : "none",
                s->down.label[0] ? s->down.label : "none",
                s->left.label[0] ? s->left.label : "none",
                s->right.label[0] ? s->right.label : "none");
    } else if (s->mode == KEYMAP_STICK_MOUSE || s->mode == KEYMAP_STICK_SCROLL) {
        fprintf(fp, " (sens=%.1f, curve=%.2f, invert_y=%s)",
                s->sensitivity, s->curve, s->invert_y ? "true" : "false");
    }
    fprintf(fp, "\n");
}

void keymap_profile_print_summary(const keymap_profile_t *p, FILE *fp) {
    if (!p || !fp) return;
    fprintf(fp, "Profile       : %s\n", p->name);
    if (p->description[0]) {
        fprintf(fp, "Description   : %s\n", p->description);
    }
    fprintf(fp, "Deadzone      : %.2f | Trigger threshold: %.2f\n",
            p->deadzone, p->trigger_threshold);
    print_stick_summary("left_stick", &p->left_stick, fp);
    print_stick_summary("right_stick", &p->right_stick, fp);
    fprintf(fp, "  buttons     :\n");
    for (int i = 0; i < KEYMAP_BUTTON_COUNT; i++) {
        if (p->buttons[i].type == KEYMAP_ACTION_NONE) continue;
        fprintf(fp, "    %-11s -> %s\n", k_button_names[i], p->buttons[i].label);
    }
}
