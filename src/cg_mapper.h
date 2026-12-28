#ifndef CG_MAPPER_H
#define CG_MAPPER_H

#include "gip_usb.h"
#include "keymap_profile.h"

#include <stdbool.h>
#include <stdint.h>

#define CG_MAPPER_SLOT_COUNT (KEYMAP_BUTTON_COUNT + 8)

typedef struct {
    void (*send_key)(uint16_t keycode, uint8_t modifiers, bool is_down, void *ctx);
    void (*send_mouse_button)(keymap_mouse_btn_t btn, bool is_down, void *ctx);
    void (*send_mouse_move)(int32_t dx, int32_t dy, uint8_t held_mouse_mask, void *ctx);
    void (*send_scroll)(int32_t dx, int32_t dy, void *ctx);
    void *ctx;
} cg_emitter_t;

typedef struct {
    keymap_profile_t profile;
    cg_emitter_t emitter;

    bool slot_active[CG_MAPPER_SLOT_COUNT];
    uint8_t key_refcount[128];
    uint8_t mod_refcount[4];
    uint8_t mouse_refcount[3];

    double mouse_acc_x;
    double mouse_acc_y;
    double scroll_acc_x;
    double scroll_acc_y;
} cg_mapper_t;

void cg_mapper_init(cg_mapper_t *m, const keymap_profile_t *profile, const cg_emitter_t *emitter);
void cg_mapper_tick(cg_mapper_t *m, const gip_gamepad_state_t *state);
void cg_mapper_release_all(cg_mapper_t *m);

/* macOS CGEvent emitter */
bool cg_is_accessibility_trusted(bool prompt);

typedef struct cg_macos_emitter cg_macos_emitter_t;
cg_macos_emitter_t *cg_macos_emitter_create(void);
cg_emitter_t cg_macos_emitter_as_emitter(cg_macos_emitter_t *em);
void cg_macos_emitter_destroy(cg_macos_emitter_t *em);

#endif /* CG_MAPPER_H */
