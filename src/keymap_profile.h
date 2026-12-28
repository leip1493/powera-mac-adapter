#ifndef KEYMAP_PROFILE_H
#define KEYMAP_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define KEYMAP_BUTTON_COUNT 18

#define KEYMAP_MOD_CMD   (1u << 0)
#define KEYMAP_MOD_SHIFT (1u << 1)
#define KEYMAP_MOD_ALT   (1u << 2)
#define KEYMAP_MOD_CTRL  (1u << 3)

typedef enum {
    KEYMAP_ACTION_NONE = 0,
    KEYMAP_ACTION_KEY,
    KEYMAP_ACTION_MOUSE_BUTTON
} keymap_action_type_t;

typedef enum {
    KEYMAP_MOUSE_LEFT = 0,
    KEYMAP_MOUSE_RIGHT = 1,
    KEYMAP_MOUSE_MIDDLE = 2
} keymap_mouse_btn_t;

typedef struct {
    keymap_action_type_t type;
    uint16_t keycode;
    uint8_t modifiers;
    keymap_mouse_btn_t mouse_btn;
    char label[48];
} keymap_action_t;

typedef enum {
    KEYMAP_STICK_DISABLED = 0,
    KEYMAP_STICK_KEYS,
    KEYMAP_STICK_MOUSE,
    KEYMAP_STICK_SCROLL
} keymap_stick_mode_t;

typedef struct {
    keymap_stick_mode_t mode;
    double threshold;
    double sensitivity;
    double curve;
    bool invert_y;
    keymap_action_t up;
    keymap_action_t down;
    keymap_action_t left;
    keymap_action_t right;
} keymap_stick_cfg_t;

typedef struct {
    char name[64];
    char description[256];
    double deadzone;
    double trigger_threshold;
    keymap_stick_cfg_t left_stick;
    keymap_stick_cfg_t right_stick;
    keymap_action_t buttons[KEYMAP_BUTTON_COUNT];
} keymap_profile_t;

void keymap_profile_init_default(keymap_profile_t *out);
bool keymap_parse_action(const char *spec, keymap_action_t *out, char *err, size_t err_size);
bool keymap_profile_load_json_string(const char *json, keymap_profile_t *out, char *err, size_t err_size);
bool keymap_profile_load_file(const char *path, keymap_profile_t *out, char *err, size_t err_size);
void keymap_profile_print_summary(const keymap_profile_t *p, FILE *fp);
const char *keymap_button_name(int index);

#endif /* KEYMAP_PROFILE_H */
