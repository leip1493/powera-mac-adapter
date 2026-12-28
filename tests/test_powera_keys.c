#include "../src/cg_mapper.h"
#include "../src/keymap_profile.h"
#include "../src/macos_focus.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    EV_KEY = 1,
    EV_MOUSE_BTN = 2,
    EV_MOUSE_MOVE = 3,
    EV_SCROLL = 4
} ev_kind_t;

typedef struct {
    ev_kind_t kind;
    uint16_t keycode;
    uint8_t modifiers;
    bool is_down;
    keymap_mouse_btn_t mouse_btn;
    int32_t dx;
    int32_t dy;
    uint8_t held_mask;
} recorded_ev_t;

typedef struct {
    recorded_ev_t events[256];
    int count;
} mock_ctx_t;

static void mock_reset(mock_ctx_t *ctx) {
    memset(ctx, 0, sizeof(*ctx));
}

static void mock_send_key(uint16_t keycode, uint8_t modifiers, bool is_down, void *user_data) {
    mock_ctx_t *ctx = (mock_ctx_t *)user_data;
    assert(ctx->count < 256);
    recorded_ev_t *ev = &ctx->events[ctx->count++];
    ev->kind = EV_KEY;
    ev->keycode = keycode;
    ev->modifiers = modifiers;
    ev->is_down = is_down;
}

static void mock_send_mouse_btn(keymap_mouse_btn_t btn, bool is_down, void *user_data) {
    mock_ctx_t *ctx = (mock_ctx_t *)user_data;
    assert(ctx->count < 256);
    recorded_ev_t *ev = &ctx->events[ctx->count++];
    ev->kind = EV_MOUSE_BTN;
    ev->mouse_btn = btn;
    ev->is_down = is_down;
}

static void mock_send_mouse_move(int32_t dx, int32_t dy, uint8_t held_mask, void *user_data) {
    mock_ctx_t *ctx = (mock_ctx_t *)user_data;
    assert(ctx->count < 256);
    recorded_ev_t *ev = &ctx->events[ctx->count++];
    ev->kind = EV_MOUSE_MOVE;
    ev->dx = dx;
    ev->dy = dy;
    ev->held_mask = held_mask;
}

static void mock_send_scroll(int32_t dx, int32_t dy, void *user_data) {
    mock_ctx_t *ctx = (mock_ctx_t *)user_data;
    assert(ctx->count < 256);
    recorded_ev_t *ev = &ctx->events[ctx->count++];
    ev->kind = EV_SCROLL;
    ev->dx = dx;
    ev->dy = dy;
}

static cg_emitter_t make_mock_emitter(mock_ctx_t *ctx) {
    cg_emitter_t e;
    memset(&e, 0, sizeof(e));
    e.send_key = mock_send_key;
    e.send_mouse_button = mock_send_mouse_btn;
    e.send_mouse_move = mock_send_mouse_move;
    e.send_scroll = mock_send_scroll;
    e.ctx = ctx;
    return e;
}

static void test_load_repo_profiles(void) {
    const char *paths[] = {
        "profiles/fps-wasd.json",
        "profiles/platformer-arrows.json",
        "profiles/desktop-media.json"
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        keymap_profile_t p;
        char err[256] = {0};
        bool ok = keymap_profile_load_file(paths[i], &p, err, sizeof(err));
        if (!ok) {
            fprintf(stderr, "Failed to load %s: %s\n", paths[i], err);
        }
        assert(ok);
        assert(p.name[0] != '\0');
    }
    printf("  [PASS] repo profiles load cleanly\n");
}

static void test_invalid_json_and_validation(void) {
    keymap_profile_t p;
    char err[256];

    assert(!keymap_profile_load_json_string("{bad json", &p, err, sizeof(err)));
    assert(!keymap_profile_load_json_string("{\"buttons\":{\"nonexistent\":\"a\"}}", &p, err, sizeof(err)));
    assert(!keymap_profile_load_json_string("{\"buttons\":{\"a\":\"not_a_real_key\"}}", &p, err, sizeof(err)));
    assert(!keymap_profile_load_json_string("{\"deadzone\":0.9}", &p, err, sizeof(err)));
    assert(!keymap_profile_load_json_string("{\"left_stick\":{\"mode\":\"teleport\"}}", &p, err, sizeof(err)));

    printf("  [PASS] invalid JSON/buttons/keys/deadzone rejected\n");
}

static void test_action_parsing_combos_and_standalone_mod(void) {
    keymap_action_t a;
    char err[256];

    assert(keymap_parse_action("cmd+left_bracket", &a, err, sizeof(err)));
    assert(a.type == KEYMAP_ACTION_KEY);
    assert(a.modifiers == KEYMAP_MOD_CMD);
    assert(a.keycode == 0x21);

    assert(keymap_parse_action("ctrl+shift+tab", &a, err, sizeof(err)));
    assert(a.type == KEYMAP_ACTION_KEY);
    assert(a.modifiers == (KEYMAP_MOD_CTRL | KEYMAP_MOD_SHIFT));
    assert(a.keycode == 0x30);

    assert(keymap_parse_action("left_shift", &a, err, sizeof(err)));
    assert(a.type == KEYMAP_ACTION_KEY);
    assert(a.modifiers == 0);
    assert(a.keycode == 0x38);

    assert(keymap_parse_action("mouse_right", &a, err, sizeof(err)));
    assert(a.type == KEYMAP_ACTION_MOUSE_BUTTON);
    assert(a.mouse_btn == KEYMAP_MOUSE_RIGHT);

    assert(keymap_parse_action("none", &a, err, sizeof(err)));
    assert(a.type == KEYMAP_ACTION_NONE);

    printf("  [PASS] action combo & standalone modifier parsing\n");
}

static void test_refcounting_shared_keys(void) {
    keymap_profile_t p;
    char err[256];
    assert(keymap_profile_load_file("profiles/platformer-arrows.json", &p, err, sizeof(err)));

    mock_ctx_t ctx;
    mock_reset(&ctx);
    cg_emitter_t em = make_mock_emitter(&ctx);
    cg_mapper_t m;
    cg_mapper_init(&m, &p, &em);

    gip_gamepad_state_t st;
    memset(&st, 0, sizeof(st));
    st.connected = true;

    /* Press D-Pad Up -> 1 KEY DOWN (0x7E) */
    st.buttons[12] = 1.0;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == 1);
    assert(ctx.events[0].kind == EV_KEY && ctx.events[0].keycode == 0x7E && ctx.events[0].is_down);

    /* Also push Left Stick Up -> no duplicate KEY DOWN */
    st.axes[1] = -1.0;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == 1);

    /* Release D-Pad Up while stick still held -> no KEY UP yet */
    st.buttons[12] = 0.0;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == 1);

    /* Release Left Stick Up -> 1 KEY UP (0x7E) */
    st.axes[1] = 0.0;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == 2);
    assert(ctx.events[1].kind == EV_KEY && ctx.events[1].keycode == 0x7E && !ctx.events[1].is_down);

    printf("  [PASS] refcounting on shared D-Pad/stick keys\n");
}

static void test_trigger_hysteresis_and_mouse_scroll(void) {
    keymap_profile_t p;
    char err[256];
    assert(keymap_profile_load_file("profiles/desktop-media.json", &p, err, sizeof(err)));

    mock_ctx_t ctx;
    mock_reset(&ctx);
    cg_emitter_t em = make_mock_emitter(&ctx);
    cg_mapper_t m;
    cg_mapper_init(&m, &p, &em);

    gip_gamepad_state_t st;
    memset(&st, 0, sizeof(st));
    st.connected = true;

    /* RT = 0.34 (< 0.35): should not activate */
    st.buttons[7] = 0.34;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == 0);

    /* RT = 0.36 (>= 0.35): activates mouse_left DOWN */
    st.buttons[7] = 0.36;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == 1);
    assert(ctx.events[0].kind == EV_MOUSE_BTN &&
           ctx.events[0].mouse_btn == KEYMAP_MOUSE_LEFT &&
           ctx.events[0].is_down);

    /* RT = 0.32 (>= 0.30 hysteresis off threshold): stays down */
    st.buttons[7] = 0.32;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == 1);

    /* Small left stick deflection accumulates sub-pixel movement with held_mask=0x01 */
    st.axes[0] = 0.25;
    for (int i = 0; i < 6; i++) {
        cg_mapper_tick(&m, &st);
    }
    bool saw_drag = false;
    for (int i = 0; i < ctx.count; i++) {
        if (ctx.events[i].kind == EV_MOUSE_MOVE) {
            assert(ctx.events[i].dx > 0);
            assert(ctx.events[i].held_mask == 0x01);
            saw_drag = true;
        }
    }
    assert(saw_drag);

    /* Right stick up (axes[3] < 0) produces positive natural scroll dy */
    int before_scroll = ctx.count;
    st.axes[0] = 0.0;
    st.axes[3] = -0.8;
    cg_mapper_tick(&m, &st);
    bool saw_scroll = false;
    for (int i = before_scroll; i < ctx.count; i++) {
        if (ctx.events[i].kind == EV_SCROLL) {
            assert(ctx.events[i].dy > 0);
            saw_scroll = true;
        }
    }
    assert(saw_scroll);

    /* RT = 0.20 (< 0.30): releases mouse_left UP */
    int before_up = ctx.count;
    st.buttons[7] = 0.20;
    st.axes[3] = 0.0;
    cg_mapper_tick(&m, &st);
    assert(ctx.count == before_up + 1);
    assert(ctx.events[before_up].kind == EV_MOUSE_BTN &&
           ctx.events[before_up].mouse_btn == KEYMAP_MOUSE_LEFT &&
           !ctx.events[before_up].is_down);

    printf("  [PASS] trigger hysteresis, sub-pixel mouse drag & scroll\n");
}

static void test_release_all_on_disconnect(void) {
    keymap_profile_t p;
    char err[256];
    assert(keymap_profile_load_file("profiles/desktop-media.json", &p, err, sizeof(err)));

    mock_ctx_t ctx;
    mock_reset(&ctx);
    cg_emitter_t em = make_mock_emitter(&ctx);
    cg_mapper_t m;
    cg_mapper_init(&m, &p, &em);

    gip_gamepad_state_t st;
    memset(&st, 0, sizeof(st));
    st.connected = true;
    st.buttons[4] = 1.0; /* LB = cmd+left_bracket */
    st.buttons[7] = 1.0; /* RT = mouse_left */
    cg_mapper_tick(&m, &st);

    bool saw_cmd_down = false, saw_bracket_down = false, saw_mouse_down = false;
    for (int i = 0; i < ctx.count; i++) {
        if (ctx.events[i].kind == EV_KEY && ctx.events[i].keycode == 0x37 && ctx.events[i].is_down) {
            saw_cmd_down = true;
        }
        if (ctx.events[i].kind == EV_KEY && ctx.events[i].keycode == 0x21 && ctx.events[i].is_down) {
            saw_bracket_down = true;
        }
        if (ctx.events[i].kind == EV_MOUSE_BTN && ctx.events[i].is_down) {
            saw_mouse_down = true;
        }
    }
    assert(saw_cmd_down && saw_bracket_down && saw_mouse_down);

    /* Disconnect controller */
    int before_disc = ctx.count;
    st.connected = false;
    cg_mapper_tick(&m, &st);

    bool saw_cmd_up = false, saw_bracket_up = false, saw_mouse_up = false;
    for (int i = before_disc; i < ctx.count; i++) {
        if (ctx.events[i].kind == EV_KEY && ctx.events[i].keycode == 0x37 && !ctx.events[i].is_down) {
            saw_cmd_up = true;
        }
        if (ctx.events[i].kind == EV_KEY && ctx.events[i].keycode == 0x21 && !ctx.events[i].is_down) {
            saw_bracket_up = true;
        }
        if (ctx.events[i].kind == EV_MOUSE_BTN && !ctx.events[i].is_down) {
            saw_mouse_up = true;
        }
    }
    assert(saw_cmd_up && saw_bracket_up && saw_mouse_up);

    /* Calling release_all again should emit nothing */
    int after_disc = ctx.count;
    cg_mapper_release_all(&m);
    assert(ctx.count == after_disc);

    printf("  [PASS] release_all on disconnect cleans up keys/mods/mouse\n");
}

static void test_focus_detection_and_auto_switch(void) {
    /* Chromium browsers -> true */
    assert(macos_is_chromium_browser("com.microsoft.edgemac", "Microsoft Edge"));
    assert(macos_is_chromium_browser("com.google.Chrome", "Google Chrome"));
    assert(macos_is_chromium_browser("com.brave.Browser", "Brave Browser"));
    assert(macos_is_chromium_browser("company.thebrowser.Browser", "Arc"));
    assert(macos_is_chromium_browser("", "Google Chrome"));

    /* Firefox browsers -> true */
    assert(macos_is_firefox_browser("org.mozilla.firefox", "Firefox"));
    assert(macos_is_firefox_browser("org.mozilla.firefoxdeveloperedition", "Firefox Developer Edition"));
    assert(macos_is_firefox_browser("app.zen-browser.zen", "Zen Browser"));
    assert(macos_is_firefox_browser("", "Firefox"));
    assert(macos_is_supported_browser("org.mozilla.firefox", "Firefox"));
    assert(macos_is_supported_browser("org.mozilla.firefoxdeveloperedition", "Firefox Developer Edition"));
    assert(macos_is_supported_browser("app.zen-browser.zen", "Zen Browser"));
    assert(macos_is_supported_browser("", "Firefox"));
    assert(macos_is_supported_browser("com.microsoft.edgemac", "Microsoft Edge"));

    /* Native apps / unsupported browsers -> false */
    assert(!macos_is_chromium_browser("com.apple.Safari", "Safari"));
    assert(!macos_is_chromium_browser("com.apple.finder", "Finder"));
    assert(!macos_is_chromium_browser("com.valvesoftware.steam", "Steam"));
    assert(!macos_is_chromium_browser("com.apple.Terminal", "Terminal"));
    assert(!macos_is_firefox_browser("com.apple.Safari", "Safari"));
    assert(!macos_is_firefox_browser("com.apple.finder", "Finder"));
    assert(!macos_is_firefox_browser("com.valvesoftware.steam", "Steam"));
    assert(!macos_is_firefox_browser("com.apple.Terminal", "Terminal"));
    assert(!macos_is_supported_browser("com.apple.Safari", "Safari"));
    assert(!macos_is_supported_browser("com.apple.finder", "Finder"));
    assert(!macos_is_supported_browser("com.valvesoftware.steam", "Steam"));
    assert(!macos_is_supported_browser("com.apple.Terminal", "Terminal"));

    /* Policy matrix */
    assert(!bridge_should_run_keys(KEYS_MODE_OFF, 0, false));
    assert(!bridge_should_run_keys(KEYS_MODE_OFF, 1, true));
    assert(bridge_should_run_keys(KEYS_MODE_ALWAYS, 1, true));
    assert(bridge_should_run_keys(KEYS_MODE_ALWAYS, 0, false));
    assert(bridge_should_run_keys(KEYS_MODE_AUTO, 0, true));
    assert(bridge_should_run_keys(KEYS_MODE_AUTO, 1, false));
    assert(!bridge_should_run_keys(KEYS_MODE_AUTO, 1, true));

    /* Switching to browser with WS client active releases held keys */
    keymap_profile_t p;
    char err[256];
    assert(keymap_profile_load_file("profiles/fps-wasd.json", &p, err, sizeof(err)));

    mock_ctx_t ctx;
    mock_reset(&ctx);
    cg_emitter_t em = make_mock_emitter(&ctx);
    cg_mapper_t m;
    cg_mapper_init(&m, &p, &em);

    gip_gamepad_state_t st;
    memset(&st, 0, sizeof(st));
    st.connected = true;
    st.buttons[0] = 1.0; /* A = space */

    if (bridge_should_run_keys(KEYS_MODE_AUTO, 1, false)) {
        cg_mapper_tick(&m, &st);
    }
    assert(ctx.count == 1 && ctx.events[0].is_down && ctx.events[0].keycode == 0x31);

    if (!bridge_should_run_keys(KEYS_MODE_AUTO, 1, true)) {
        cg_mapper_release_all(&m);
    }
    assert(ctx.count == 2 && !ctx.events[1].is_down && ctx.events[1].keycode == 0x31);

    printf("  [PASS] focus detection & auto-switch releases held keys\n");
}

int main(void) {
    printf("Running powera_keys unit tests...\n");
    test_load_repo_profiles();
    test_invalid_json_and_validation();
    test_action_parsing_combos_and_standalone_mod();
    test_refcounting_shared_keys();
    test_trigger_hysteresis_and_mouse_scroll();
    test_release_all_on_disconnect();
    test_focus_detection_and_auto_switch();
    printf("All powera_keys tests passed.\n");
    return 0;
}
