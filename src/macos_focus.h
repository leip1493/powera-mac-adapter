#ifndef MACOS_FOCUS_H
#define MACOS_FOCUS_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    KEYS_MODE_OFF = 0,
    KEYS_MODE_AUTO,
    KEYS_MODE_ALWAYS
} bridge_keys_mode_t;

bool macos_focus_get_frontmost(char *bundle_id, size_t bundle_size, char *app_name, size_t name_size);
bool macos_is_chromium_browser(const char *bundle_id, const char *app_name);
bool macos_is_firefox_browser(const char *bundle_id, const char *app_name);
bool macos_is_supported_browser(const char *bundle_id, const char *app_name);
bool bridge_should_run_keys(bridge_keys_mode_t mode, int ws_clients, bool frontmost_is_browser);

#endif /* MACOS_FOCUS_H */
