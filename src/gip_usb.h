#ifndef GIP_USB_H
#define GIP_USB_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool connected;
    char device_name[256];
    uint16_t vid;
    uint16_t pid;

    double axes[4];     /* [lx, ly, rx, ry] */
    double buttons[18]; /* W3C Standard Gamepad + [17]=Share */
    bool guide_raw;
    bool share_raw;
} gip_gamepad_state_t;

typedef struct {
    double deadzone;
    bool has_vid;
    bool has_pid;
    uint16_t vid;
    uint16_t pid;
    bool force_seize;
    bool invert_y;
    bool share_as_guide;
    bool verbose;
} gip_usb_opts_t;

typedef struct gip_usb gip_usb_t;

typedef void (*gip_state_cb_t)(const gip_gamepad_state_t *state, void *user_data);

gip_usb_t *gip_usb_start(const gip_usb_opts_t *opts, gip_state_cb_t on_state, void *user_data);
void gip_usb_get_state(gip_usb_t *usb, gip_gamepad_state_t *out);
void gip_usb_request_rumble(gip_usb_t *usb, uint8_t left, uint8_t right, uint8_t dur_10ms);
void gip_usb_stop(gip_usb_t *usb);

#endif /* GIP_USB_H */
