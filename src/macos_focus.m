#import "macos_focus.h"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>

#include <stdio.h>
#include <string.h>
#include <strings.h>

static bool starts_with_ci(const char *str, const char *prefix) {
    if (!str || !prefix) return false;
    return strncasecmp(str, prefix, strlen(prefix)) == 0;
}

bool macos_focus_get_frontmost(char *bundle_id, size_t bundle_size, char *app_name, size_t name_size) {
    if (bundle_id && bundle_size > 0) bundle_id[0] = '\0';
    if (app_name && name_size > 0) app_name[0] = '\0';

    @autoreleasepool {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
        NSRunningApplication *app = [[NSWorkspace sharedWorkspace] frontmostApplication];
        if (!app) {
            return false;
        }

        bool got_any = false;
        NSString *bid = app.bundleIdentifier;
        if (bid && bundle_id && bundle_size > 0) {
            const char *utf8 = bid.UTF8String;
            if (utf8 && utf8[0] != '\0') {
                snprintf(bundle_id, bundle_size, "%s", utf8);
                got_any = true;
            }
        }

        NSString *name = app.localizedName;
        if (name && app_name && name_size > 0) {
            const char *utf8 = name.UTF8String;
            if (utf8 && utf8[0] != '\0') {
                snprintf(app_name, name_size, "%s", utf8);
                got_any = true;
            }
        }

        return got_any;
    }
}

bool macos_is_chromium_browser(const char *bundle_id, const char *app_name) {
    if (bundle_id && bundle_id[0] != '\0') {
        static const char *const k_chromium_prefixes[] = {
            "com.microsoft.edgemac",
            "com.google.Chrome",
            "com.brave.Browser",
            "company.thebrowser.Browser",
            "com.vivaldi.Vivaldi",
            "org.chromium.Chromium",
            "com.operasoftware.Opera",
            NULL
        };
        for (int i = 0; k_chromium_prefixes[i] != NULL; i++) {
            if (starts_with_ci(bundle_id, k_chromium_prefixes[i])) {
                return true;
            }
        }
        return false;
    }

    if (app_name && app_name[0] != '\0') {
        static const char *const k_chromium_names[] = {
            "Microsoft Edge",
            "Google Chrome",
            "Brave Browser",
            "Chromium",
            "Vivaldi",
            "Arc",
            NULL
        };
        for (int i = 0; k_chromium_names[i] != NULL; i++) {
            if (strcasestr(app_name, k_chromium_names[i]) != NULL) {
                return true;
            }
        }
    }

    return false;
}

bool macos_is_firefox_browser(const char *bundle_id, const char *app_name) {
    if (bundle_id && bundle_id[0] != '\0') {
        static const char *const k_firefox_prefixes[] = {
            "org.mozilla.firefox",
            "org.mozilla.firefoxdeveloperedition",
            "org.mozilla.nightly",
            "org.mozilla.librewolf",
            "app.zen-browser.zen",
            "net.waterfox.waterfox",
            NULL
        };
        for (int i = 0; k_firefox_prefixes[i] != NULL; i++) {
            if (starts_with_ci(bundle_id, k_firefox_prefixes[i])) {
                return true;
            }
        }
        return false;
    }

    if (app_name && app_name[0] != '\0') {
        static const char *const k_firefox_names[] = {
            "Firefox",
            "LibreWolf",
            "Zen Browser",
            "Waterfox",
            NULL
        };
        for (int i = 0; k_firefox_names[i] != NULL; i++) {
            if (strcasestr(app_name, k_firefox_names[i]) != NULL) {
                return true;
            }
        }
    }

    return false;
}

bool macos_is_supported_browser(const char *bundle_id, const char *app_name) {
    return macos_is_chromium_browser(bundle_id, app_name) ||
           macos_is_firefox_browser(bundle_id, app_name);
}

bool bridge_should_run_keys(bridge_keys_mode_t mode, int ws_clients, bool frontmost_is_browser) {
    switch (mode) {
        case KEYS_MODE_OFF:
            return false;
        case KEYS_MODE_ALWAYS:
            return true;
        case KEYS_MODE_AUTO:
        default:
            return !(ws_clients > 0 && frontmost_is_browser);
    }
}
