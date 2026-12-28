#ifndef BRIDGE_PROTO_H
#define BRIDGE_PROTO_H

#include "gip_usb.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

size_t bridge_format_state_json(const gip_gamepad_state_t *st, char *out, size_t out_size);
bool bridge_parse_rumble_message(
    const char *msg,
    uint8_t *out_left,
    uint8_t *out_right,
    uint8_t *out_dur_10ms
);

#endif /* BRIDGE_PROTO_H */
