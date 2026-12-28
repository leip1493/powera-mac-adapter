#include "cg_mapper.h"

#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const uint16_t k_mod_keycodes[4] = {
    0x37, /* KEYMAP_MOD_CMD   -> kVK_Command */
    0x38, /* KEYMAP_MOD_SHIFT -> kVK_Shift */
    0x3A, /* KEYMAP_MOD_ALT   -> kVK_Option */
    0x3B  /* KEYMAP_MOD_CTRL  -> kVK_Control */
};

static uint8_t current_active_mods(const cg_mapper_t *m) {
    uint8_t mask = 0;
    for (int i = 0; i < 4; i++) {
        if (m->mod_refcount[i] > 0) {
            mask |= (uint8_t)(1u << i);
        }
    }
    return mask;
}

static uint8_t current_mouse_mask(const cg_mapper_t *m) {
    uint8_t mask = 0;
    for (int i = 0; i < 3; i++) {
        if (m->mouse_refcount[i] > 0) {
            mask |= (uint8_t)(1u << i);
        }
    }
    return mask;
}

static void emit_key(const cg_mapper_t *m, uint16_t keycode, uint8_t mods, bool is_down) {
    if (m->emitter.send_key) {
        m->emitter.send_key(keycode, mods, is_down, m->emitter.ctx);
    }
}

static void emit_mouse_btn(const cg_mapper_t *m, keymap_mouse_btn_t btn, bool is_down) {
    if (m->emitter.send_mouse_button) {
        m->emitter.send_mouse_button(btn, is_down, m->emitter.ctx);
    }
}

static void press_action(cg_mapper_t *m, const keymap_action_t *a) {
    if (!a || a->type == KEYMAP_ACTION_NONE) {
        return;
    }

    if (a->type == KEYMAP_ACTION_KEY) {
        for (int i = 0; i < 4; i++) {
            uint8_t bit = (uint8_t)(1u << i);
            if (a->modifiers & bit) {
                if (m->mod_refcount[i] == 0) {
                    uint8_t mods = current_active_mods(m) | bit;
                    emit_key(m, k_mod_keycodes[i], mods, true);
                }
                if (m->mod_refcount[i] < 255) {
                    m->mod_refcount[i]++;
                }
            }
        }
        uint16_t kc = a->keycode;
        if (kc < 128) {
            if (m->key_refcount[kc] == 0) {
                emit_key(m, kc, current_active_mods(m), true);
            }
            if (m->key_refcount[kc] < 255) {
                m->key_refcount[kc]++;
            }
        }
    } else if (a->type == KEYMAP_ACTION_MOUSE_BUTTON) {
        int idx = (int)a->mouse_btn;
        if (idx >= 0 && idx < 3) {
            if (m->mouse_refcount[idx] == 0) {
                emit_mouse_btn(m, a->mouse_btn, true);
            }
            if (m->mouse_refcount[idx] < 255) {
                m->mouse_refcount[idx]++;
            }
        }
    }
}

static void release_action(cg_mapper_t *m, const keymap_action_t *a) {
    if (!a || a->type == KEYMAP_ACTION_NONE) {
        return;
    }

    if (a->type == KEYMAP_ACTION_KEY) {
        uint16_t kc = a->keycode;
        if (kc < 128 && m->key_refcount[kc] > 0) {
            m->key_refcount[kc]--;
            if (m->key_refcount[kc] == 0) {
                emit_key(m, kc, current_active_mods(m), false);
            }
        }
        for (int i = 3; i >= 0; i--) {
            uint8_t bit = (uint8_t)(1u << i);
            if ((a->modifiers & bit) && m->mod_refcount[i] > 0) {
                m->mod_refcount[i]--;
                if (m->mod_refcount[i] == 0) {
                    emit_key(m, k_mod_keycodes[i], current_active_mods(m), false);
                }
            }
        }
    } else if (a->type == KEYMAP_ACTION_MOUSE_BUTTON) {
        int idx = (int)a->mouse_btn;
        if (idx >= 0 && idx < 3 && m->mouse_refcount[idx] > 0) {
            m->mouse_refcount[idx]--;
            if (m->mouse_refcount[idx] == 0) {
                emit_mouse_btn(m, a->mouse_btn, false);
            }
        }
    }
}

static void update_slot(cg_mapper_t *m, int slot, const keymap_action_t *action, bool active) {
    if (slot < 0 || slot >= CG_MAPPER_SLOT_COUNT) {
        return;
    }
    if (active == m->slot_active[slot]) {
        return;
    }
    m->slot_active[slot] = active;
    if (active) {
        press_action(m, action);
    } else {
        release_action(m, action);
    }
}

static bool eval_hysteresis_positive(double value, double threshold, bool was_active) {
    double off_thr = threshold - 0.05;
    if (off_thr < 0.02) off_thr = 0.02;
    return was_active ? (value >= off_thr) : (value >= threshold);
}

static bool eval_hysteresis_negative(double value, double threshold, bool was_active) {
    double off_thr = threshold - 0.05;
    if (off_thr < 0.02) off_thr = 0.02;
    return was_active ? (value <= -off_thr) : (value <= -threshold);
}

static void process_analog_stick(
    cg_mapper_t *m,
    const keymap_stick_cfg_t *cfg,
    int base_slot,
    double x,
    double y
) {
    if (cfg->mode == KEYMAP_STICK_DISABLED) {
        update_slot(m, base_slot + 0, &cfg->up, false);
        update_slot(m, base_slot + 1, &cfg->down, false);
        update_slot(m, base_slot + 2, &cfg->left, false);
        update_slot(m, base_slot + 3, &cfg->right, false);
        return;
    }

    if (cfg->mode == KEYMAP_STICK_KEYS) {
        bool up_act    = eval_hysteresis_negative(y, cfg->threshold, m->slot_active[base_slot + 0]);
        bool down_act  = eval_hysteresis_positive(y, cfg->threshold, m->slot_active[base_slot + 1]);
        bool left_act  = eval_hysteresis_negative(x, cfg->threshold, m->slot_active[base_slot + 2]);
        bool right_act = eval_hysteresis_positive(x, cfg->threshold, m->slot_active[base_slot + 3]);

        update_slot(m, base_slot + 0, &cfg->up, up_act);
        update_slot(m, base_slot + 1, &cfg->down, down_act);
        update_slot(m, base_slot + 2, &cfg->left, left_act);
        update_slot(m, base_slot + 3, &cfg->right, right_act);
        return;
    }

    /* Ensure digital slots are cleared for analog modes */
    update_slot(m, base_slot + 0, &cfg->up, false);
    update_slot(m, base_slot + 1, &cfg->down, false);
    update_slot(m, base_slot + 2, &cfg->left, false);
    update_slot(m, base_slot + 3, &cfg->right, false);

    double r = hypot(x, y);
    if (r <= 0.0001) {
        return;
    }
    double clamped_r = (r > 1.0) ? 1.0 : r;
    double curve = (cfg->curve >= 1.0) ? cfg->curve : 1.0;
    double mag = pow(clamped_r, curve) * cfg->sensitivity;
    double vx = (x / r) * mag;
    double vy = (y / r) * mag;

    if (cfg->mode == KEYMAP_STICK_MOUSE) {
        if (cfg->invert_y) {
            vy = -vy;
        }
        m->mouse_acc_x += vx;
        m->mouse_acc_y += vy;

        int32_t dx = (int32_t)trunc(m->mouse_acc_x);
        int32_t dy = (int32_t)trunc(m->mouse_acc_y);
        m->mouse_acc_x -= (double)dx;
        m->mouse_acc_y -= (double)dy;

        if ((dx != 0 || dy != 0) && m->emitter.send_mouse_move) {
            m->emitter.send_mouse_move(dx, dy, current_mouse_mask(m), m->emitter.ctx);
        }
    } else if (cfg->mode == KEYMAP_STICK_SCROLL) {
        /* Natural macOS scroll direction: stick up (y < 0) -> scroll up (dy > 0) */
        double svy = cfg->invert_y ? vy : -vy;
        m->scroll_acc_x += vx;
        m->scroll_acc_y += svy;

        int32_t dx = (int32_t)trunc(m->scroll_acc_x);
        int32_t dy = (int32_t)trunc(m->scroll_acc_y);
        m->scroll_acc_x -= (double)dx;
        m->scroll_acc_y -= (double)dy;

        if ((dx != 0 || dy != 0) && m->emitter.send_scroll) {
            m->emitter.send_scroll(dx, dy, m->emitter.ctx);
        }
    }
}

void cg_mapper_init(cg_mapper_t *m, const keymap_profile_t *profile, const cg_emitter_t *emitter) {
    memset(m, 0, sizeof(*m));
    if (profile) {
        m->profile = *profile;
    } else {
        keymap_profile_init_default(&m->profile);
    }
    if (emitter) {
        m->emitter = *emitter;
    }
}

void cg_mapper_tick(cg_mapper_t *m, const gip_gamepad_state_t *state) {
    if (!m) {
        return;
    }
    if (!state || !state->connected) {
        cg_mapper_release_all(m);
        return;
    }

    for (int i = 0; i < KEYMAP_BUTTON_COUNT; i++) {
        bool active = false;
        if (i == 6 || i == 7) {
            active = eval_hysteresis_positive(
                state->buttons[i], m->profile.trigger_threshold, m->slot_active[i]
            );
        } else {
            active = (state->buttons[i] >= 0.5);
        }
        update_slot(m, i, &m->profile.buttons[i], active);
    }

    process_analog_stick(m, &m->profile.left_stick, KEYMAP_BUTTON_COUNT,
                         state->axes[0], state->axes[1]);
    process_analog_stick(m, &m->profile.right_stick, KEYMAP_BUTTON_COUNT + 4,
                         state->axes[2], state->axes[3]);
}

void cg_mapper_release_all(cg_mapper_t *m) {
    if (!m) {
        return;
    }

    for (int i = 0; i < KEYMAP_BUTTON_COUNT; i++) {
        if (m->slot_active[i]) {
            m->slot_active[i] = false;
            release_action(m, &m->profile.buttons[i]);
        }
    }

    const keymap_action_t *ls_actions[4] = {
        &m->profile.left_stick.up,
        &m->profile.left_stick.down,
        &m->profile.left_stick.left,
        &m->profile.left_stick.right
    };
    const keymap_action_t *rs_actions[4] = {
        &m->profile.right_stick.up,
        &m->profile.right_stick.down,
        &m->profile.right_stick.left,
        &m->profile.right_stick.right
    };

    for (int i = 0; i < 4; i++) {
        int slot = KEYMAP_BUTTON_COUNT + i;
        if (m->slot_active[slot]) {
            m->slot_active[slot] = false;
            release_action(m, ls_actions[i]);
        }
    }
    for (int i = 0; i < 4; i++) {
        int slot = KEYMAP_BUTTON_COUNT + 4 + i;
        if (m->slot_active[slot]) {
            m->slot_active[slot] = false;
            release_action(m, rs_actions[i]);
        }
    }

    memset(m->key_refcount, 0, sizeof(m->key_refcount));
    memset(m->mod_refcount, 0, sizeof(m->mod_refcount));
    memset(m->mouse_refcount, 0, sizeof(m->mouse_refcount));
    m->mouse_acc_x = 0.0;
    m->mouse_acc_y = 0.0;
    m->scroll_acc_x = 0.0;
    m->scroll_acc_y = 0.0;
}

/* ==================== macOS CGEvent Emitter ==================== */

struct cg_macos_emitter {
    CGEventSourceRef source;
};

bool cg_is_accessibility_trusted(bool prompt) {
    if (!prompt) {
        return AXIsProcessTrusted();
    }
    const void *keys[1] = { kAXTrustedCheckOptionPrompt };
    const void *vals[1] = { kCFBooleanTrue };
    CFDictionaryRef opts = CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    bool trusted = AXIsProcessTrustedWithOptions(opts);
    if (opts) {
        CFRelease(opts);
    }
    return trusted;
}

static CGEventFlags modifiers_to_cg_flags(uint8_t modifiers) {
    CGEventFlags flags = 0;
    if (modifiers & KEYMAP_MOD_CMD)   flags |= kCGEventFlagMaskCommand;
    if (modifiers & KEYMAP_MOD_SHIFT) flags |= kCGEventFlagMaskShift;
    if (modifiers & KEYMAP_MOD_ALT)   flags |= kCGEventFlagMaskAlternate;
    if (modifiers & KEYMAP_MOD_CTRL)  flags |= kCGEventFlagMaskControl;
    return flags;
}

static CGPoint current_cursor_location(void) {
    CGEventRef probe = CGEventCreate(NULL);
    if (!probe) {
        return CGPointMake(0, 0);
    }
    CGPoint loc = CGEventGetLocation(probe);
    CFRelease(probe);
    return loc;
}

static CGPoint clamp_to_displays(CGPoint target, CGPoint fallback) {
    CGDirectDisplayID disp = 0;
    uint32_t count = 0;
    if (CGGetDisplaysWithPoint(target, 1, &disp, &count) == kCGErrorSuccess && count > 0) {
        return target;
    }

    CGRect bounds;
    if (CGGetDisplaysWithPoint(fallback, 1, &disp, &count) == kCGErrorSuccess && count > 0) {
        bounds = CGDisplayBounds(disp);
    } else {
        bounds = CGDisplayBounds(CGMainDisplayID());
    }

    if (target.x < bounds.origin.x) target.x = bounds.origin.x;
    if (target.y < bounds.origin.y) target.y = bounds.origin.y;
    if (target.x >= bounds.origin.x + bounds.size.width) {
        target.x = bounds.origin.x + bounds.size.width - 1.0;
    }
    if (target.y >= bounds.origin.y + bounds.size.height) {
        target.y = bounds.origin.y + bounds.size.height - 1.0;
    }
    return target;
}

static void macos_send_key(uint16_t keycode, uint8_t modifiers, bool is_down, void *ctx) {
    cg_macos_emitter_t *em = (cg_macos_emitter_t *)ctx;
    if (!em) return;
    CGEventRef ev = CGEventCreateKeyboardEvent(em->source, (CGKeyCode)keycode, is_down);
    if (!ev) return;
    CGEventSetFlags(ev, modifiers_to_cg_flags(modifiers));
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

static void macos_send_mouse_button(keymap_mouse_btn_t btn, bool is_down, void *ctx) {
    cg_macos_emitter_t *em = (cg_macos_emitter_t *)ctx;
    if (!em) return;

    CGEventType type = kCGEventLeftMouseDown;
    CGMouseButton cg_btn = kCGMouseButtonLeft;

    if (btn == KEYMAP_MOUSE_RIGHT) {
        type = is_down ? kCGEventRightMouseDown : kCGEventRightMouseUp;
        cg_btn = kCGMouseButtonRight;
    } else if (btn == KEYMAP_MOUSE_MIDDLE) {
        type = is_down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
        cg_btn = kCGMouseButtonCenter;
    } else {
        type = is_down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp;
        cg_btn = kCGMouseButtonLeft;
    }

    CGPoint loc = current_cursor_location();
    CGEventRef ev = CGEventCreateMouseEvent(em->source, type, loc, cg_btn);
    if (!ev) return;
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

static void macos_send_mouse_move(int32_t dx, int32_t dy, uint8_t held_mouse_mask, void *ctx) {
    cg_macos_emitter_t *em = (cg_macos_emitter_t *)ctx;
    if (!em) return;

    CGPoint cur = current_cursor_location();
    CGPoint next = clamp_to_displays(CGPointMake(cur.x + dx, cur.y + dy), cur);

    CGEventType type = kCGEventMouseMoved;
    CGMouseButton cg_btn = kCGMouseButtonLeft;
    if (held_mouse_mask & 0x01u) {
        type = kCGEventLeftMouseDragged;
        cg_btn = kCGMouseButtonLeft;
    } else if (held_mouse_mask & 0x02u) {
        type = kCGEventRightMouseDragged;
        cg_btn = kCGMouseButtonRight;
    } else if (held_mouse_mask & 0x04u) {
        type = kCGEventOtherMouseDragged;
        cg_btn = kCGMouseButtonCenter;
    }

    CGEventRef ev = CGEventCreateMouseEvent(em->source, type, next, cg_btn);
    if (!ev) return;
    CGEventSetIntegerValueField(ev, kCGMouseEventDeltaX, dx);
    CGEventSetIntegerValueField(ev, kCGMouseEventDeltaY, dy);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

static void macos_send_scroll(int32_t dx, int32_t dy, void *ctx) {
    cg_macos_emitter_t *em = (cg_macos_emitter_t *)ctx;
    if (!em) return;

    CGEventRef ev = CGEventCreateScrollWheelEvent2(
        em->source, kCGScrollEventUnitPixel, 2, dy, dx, 0
    );
    if (!ev) return;
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

cg_macos_emitter_t *cg_macos_emitter_create(void) {
    cg_macos_emitter_t *em = (cg_macos_emitter_t *)calloc(1, sizeof(*em));
    if (!em) return NULL;
    em->source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    return em;
}

cg_emitter_t cg_macos_emitter_as_emitter(cg_macos_emitter_t *em) {
    cg_emitter_t out;
    memset(&out, 0, sizeof(out));
    out.send_key = macos_send_key;
    out.send_mouse_button = macos_send_mouse_button;
    out.send_mouse_move = macos_send_mouse_move;
    out.send_scroll = macos_send_scroll;
    out.ctx = em;
    return out;
}

void cg_macos_emitter_destroy(cg_macos_emitter_t *em) {
    if (!em) return;
    if (em->source) {
        CFRelease(em->source);
    }
    free(em);
}
