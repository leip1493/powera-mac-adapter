/*
 * powera_bridge.c - Puente nativo USB (IOKit GIP) -> WebSocket (W3C Gamepad) para macOS.
 *
 * Expone un control PowerA / Xbox Series X|S en ws://127.0.0.1:<port> con latencia minima,
 * reconexion hot-plug y soporte de vibracion (rumble) desde el navegador.
 */

#include "ws_server.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOReturn.h>
#include <IOKit/usb/IOUSBLib.h>

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define GIP_CLASS              0xFF
#define GIP_SUBCLASS           0x47
#define GIP_PROTOCOL           0xD0
#define MAX_USB_PACKET_SIZE    512
#define HEARTBEAT_INTERVAL_MS  2000
#define RECONNECT_INTERVAL_MS  1000
#define USB_RUNLOOP_SLICE_SEC  0.05

static volatile sig_atomic_t g_stop_requested = 0;

typedef struct {
    uint16_t port;
    double deadzone;
    bool has_vid;
    bool has_pid;
    uint16_t vid;
    uint16_t pid;
    bool force_seize;
    bool invert_y;
    bool share_as_guide;
    bool verbose;
} bridge_opts_t;

typedef struct {
    char product[256];
    char vendor[256];
    uint16_t id_vendor;
    uint16_t id_product;
} usb_device_info_t;

typedef struct {
    bool connected;
    char device_name[256];
    uint16_t vid;
    uint16_t pid;

    double axes[4];    /* [lx, ly, rx, ry] */
    double buttons[18]; /* W3C Standard Gamepad + [17]=Share */
    bool guide_raw;
    bool share_raw;
} gamepad_state_t;

typedef struct {
    bool pending;
    uint8_t left;
    uint8_t right;
    uint8_t duration_10ms;
} rumble_cmd_t;

typedef struct {
    bridge_opts_t opts;
    ws_server_t *ws;

    pthread_mutex_t lock;
    gamepad_state_t state;
    bool state_dirty;

    rumble_cmd_t rumble;
    CFRunLoopRef usb_runloop;
} bridge_ctx_t;

typedef struct {
    bool completed;
    IOReturn result;
    uint32_t bytes_read;
} async_read_state_t;

static void handle_signal(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static void install_signal_handlers(void) {
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

static int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static int64_t epoch_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t read_i16_le(const uint8_t *p) {
    uint16_t u = read_u16_le(p);
    int16_t s = 0;
    memcpy(&s, &u, sizeof(s));
    return s;
}

static double clean_zero(double v) {
    return (fabs(v) < 0.00005) ? 0.0 : v;
}

static double normalize_stick_axis(int16_t raw, double deadzone) {
    double v = (raw < 0) ? ((double)raw / 32768.0) : ((double)raw / 32767.0);
    if (v > 1.0) v = 1.0;
    if (v < -1.0) v = -1.0;

    if (deadzone > 0.0) {
        double av = fabs(v);
        if (av <= deadzone) {
            return 0.0;
        }
        double scaled = (av - deadzone) / (1.0 - deadzone);
        if (scaled > 1.0) {
            scaled = 1.0;
        }
        v = (v < 0.0) ? -scaled : scaled;
    }
    return clean_zero(v);
}

static double normalize_trigger(uint16_t raw) {
    if (raw > 1023) {
        raw = 1023;
    }
    return clean_zero((double)raw / 1023.0);
}

static bool gamepad_states_equal(const gamepad_state_t *a, const gamepad_state_t *b) {
    if (a->connected != b->connected) {
        return false;
    }
    if (!a->connected) {
        return true;
    }
    if (a->vid != b->vid || a->pid != b->pid) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (fabs(a->axes[i] - b->axes[i]) >= 0.00005) {
            return false;
        }
    }
    for (int i = 0; i < 18; i++) {
        if (fabs(a->buttons[i] - b->buttons[i]) >= 0.00005) {
            return false;
        }
    }
    return true;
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

static size_t format_state_json(const gamepad_state_t *st, char *out, size_t out_size) {
    int64_t ts = epoch_ms();
    if (!st->connected) {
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

/* ==================== Parseo simple y seguro de Rumble JSON ==================== */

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

static bool parse_rumble_message(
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

/* ==================== Callbacks de WebSocket ==================== */

static void on_ws_connect(ws_server_t *srv, int client_id, void *user_data) {
    bridge_ctx_t *ctx = (bridge_ctx_t *)user_data;
    gamepad_state_t snap;

    pthread_mutex_lock(&ctx->lock);
    snap = ctx->state;
    pthread_mutex_unlock(&ctx->lock);

    char json[1024];
    size_t len = format_state_json(&snap, json, sizeof(json));
    if (len > 0) {
        (void)ws_server_send_text(srv, client_id, json, len);
    }

    if (ctx->opts.verbose) {
        printf("[ws] Cliente #%d conectado (activos: %d)\n",
               client_id, ws_server_client_count(srv));
        fflush(stdout);
    }
}

static void on_ws_disconnect(ws_server_t *srv, int client_id, void *user_data) {
    bridge_ctx_t *ctx = (bridge_ctx_t *)user_data;
    if (ctx->opts.verbose) {
        printf("[ws] Cliente #%d desconectado (activos: %d)\n",
               client_id, ws_server_client_count(srv));
        fflush(stdout);
    }
}

static void on_ws_message(
    ws_server_t *srv,
    int client_id,
    const char *msg,
    size_t len,
    void *user_data
) {
    (void)srv;
    (void)len;
    bridge_ctx_t *ctx = (bridge_ctx_t *)user_data;

    uint8_t left = 0, right = 0, dur_10ms = 0;
    if (!parse_rumble_message(msg, &left, &right, &dur_10ms)) {
        return;
    }

    CFRunLoopRef rl = NULL;
    pthread_mutex_lock(&ctx->lock);
    ctx->rumble.pending = true;
    ctx->rumble.left = left;
    ctx->rumble.right = right;
    ctx->rumble.duration_10ms = dur_10ms;
    rl = ctx->usb_runloop;
    if (rl) {
        CFRetain(rl);
    }
    pthread_mutex_unlock(&ctx->lock);

    if (rl) {
        CFRunLoopStop(rl);
        CFRelease(rl);
    }

    if (ctx->opts.verbose) {
        printf("[ws] Rumble desde cliente #%d: strong=%u%% weak=%u%% dur=%ums\n",
               client_id, left, right, (unsigned int)dur_10ms * 10u);
        fflush(stdout);
    }
}

/* ==================== Helpers IOKit USB ==================== */

static bool get_registry_string(io_service_t service, CFStringRef key, char *out, size_t out_size) {
    out[0] = '\0';
    CFTypeRef prop = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
    if (!prop) {
        return false;
    }
    bool ok = false;
    if (CFGetTypeID(prop) == CFStringGetTypeID()) {
        ok = CFStringGetCString((CFStringRef)prop, out, (CFIndex)out_size, kCFStringEncodingUTF8);
    }
    CFRelease(prop);
    return ok;
}

static bool get_registry_u32(io_service_t service, CFStringRef key, uint32_t *out) {
    CFTypeRef prop = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
    if (!prop) {
        return false;
    }
    bool ok = false;
    if (CFGetTypeID(prop) == CFNumberGetTypeID()) {
        int64_t val = 0;
        if (CFNumberGetValue((CFNumberRef)prop, kCFNumberSInt64Type, &val)) {
            *out = (uint32_t)val;
            ok = true;
        }
    }
    CFRelease(prop);
    return ok;
}

static void read_device_registry_info(io_service_t service, usb_device_info_t *info) {
    memset(info, 0, sizeof(*info));

    if (!get_registry_string(service, CFSTR("USB Product Name"), info->product, sizeof(info->product)) &&
        !get_registry_string(service, CFSTR("kUSBProductString"), info->product, sizeof(info->product))) {
        io_name_t entry_name;
        if (IORegistryEntryGetName(service, entry_name) == KERN_SUCCESS) {
            snprintf(info->product, sizeof(info->product), "%s", entry_name);
        } else {
            snprintf(info->product, sizeof(info->product), "Xbox Controller");
        }
    }

    if (!get_registry_string(service, CFSTR("USB Vendor Name"), info->vendor, sizeof(info->vendor))) {
        (void)get_registry_string(service, CFSTR("kUSBVendorString"), info->vendor, sizeof(info->vendor));
    }

    uint32_t tmp = 0;
    if (get_registry_u32(service, CFSTR(kUSBVendorID), &tmp))  info->id_vendor = (uint16_t)tmp;
    if (get_registry_u32(service, CFSTR(kUSBProductID), &tmp)) info->id_product = (uint16_t)tmp;
}

static bool is_known_xbox_or_powera(const usb_device_info_t *info) {
    if (info->id_vendor == 0x20d6 ||
        info->id_vendor == 0x24c6 ||
        info->id_vendor == 0x0e6f ||
        info->id_vendor == 0x045e) {
        return true;
    }
    if (strcasestr(info->product, "xbox") != NULL ||
        strcasestr(info->product, "powera") != NULL ||
        strcasestr(info->vendor, "xbox") != NULL ||
        strcasestr(info->vendor, "powera") != NULL) {
        return true;
    }
    return false;
}

static bool matches_target(const usb_device_info_t *info, const bridge_opts_t *opts) {
    if (opts->has_vid || opts->has_pid) {
        if (opts->has_vid && info->id_vendor != opts->vid) return false;
        if (opts->has_pid && info->id_product != opts->pid) return false;
        return true;
    }
    return is_known_xbox_or_powera(info);
}

static io_service_t find_target_device(const bridge_opts_t *opts, usb_device_info_t *out_info) {
    CFMutableDictionaryRef matching = IOServiceMatching(kIOUSBDeviceClassName);
    if (!matching) {
        return IO_OBJECT_NULL;
    }

    io_iterator_t iter = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter);
    if (kr != kIOReturnSuccess) {
        return IO_OBJECT_NULL;
    }

    io_service_t matched = IO_OBJECT_NULL;
    io_service_t service = IO_OBJECT_NULL;
    while ((service = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        usb_device_info_t info;
        read_device_registry_info(service, &info);
        if (matches_target(&info, opts)) {
            matched = service;
            *out_info = info;
            break;
        }
        IOObjectRelease(service);
    }

    IOObjectRelease(iter);
    return matched;
}

static IOReturn create_usb_device_interface(io_service_t service, IOUSBDeviceInterface320 ***out_dev) {
    *out_dev = NULL;
    IOCFPlugInInterface **plug_in = NULL;
    SInt32 score = 0;

    kern_return_t kr = IOCreatePlugInInterfaceForService(
        service, kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID, &plug_in, &score
    );
    if (kr != kIOReturnSuccess || !plug_in) {
        return (kr != kIOReturnSuccess) ? kr : kIOReturnError;
    }

    HRESULT hr = (*plug_in)->QueryInterface(
        plug_in, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID320), (LPVOID *)out_dev
    );
    (*plug_in)->Release(plug_in);

    if (hr != S_OK || !*out_dev) {
        *out_dev = NULL;
        return kIOReturnUnsupported;
    }
    return kIOReturnSuccess;
}

static IOReturn create_usb_interface_interface(
    io_service_t service,
    IOUSBInterfaceInterface300 ***out_intf
) {
    *out_intf = NULL;
    IOCFPlugInInterface **plug_in = NULL;
    SInt32 score = 0;

    kern_return_t kr = IOCreatePlugInInterfaceForService(
        service, kIOUSBInterfaceUserClientTypeID, kIOCFPlugInInterfaceID, &plug_in, &score
    );
    if (kr != kIOReturnSuccess || !plug_in) {
        return (kr != kIOReturnSuccess) ? kr : kIOReturnError;
    }

    HRESULT hr = (*plug_in)->QueryInterface(
        plug_in, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID300), (LPVOID *)out_intf
    );
    (*plug_in)->Release(plug_in);

    if (hr != S_OK || !*out_intf) {
        *out_intf = NULL;
        return kIOReturnUnsupported;
    }
    return kIOReturnSuccess;
}

static void find_interrupt_pipes(
    IOUSBInterfaceInterface300 **intf,
    uint8_t *out_in_pipe,
    uint16_t *out_in_max_pkt,
    uint8_t *out_out_pipe
) {
    *out_in_pipe = 0;
    *out_in_max_pkt = 64;
    *out_out_pipe = 0;

    UInt8 num_endpoints = 0;
    if ((*intf)->GetNumEndpoints(intf, &num_endpoints) != kIOReturnSuccess) {
        return;
    }

    for (UInt8 pipe_ref = 1; pipe_ref <= num_endpoints; pipe_ref++) {
        UInt8 direction = 0, number = 0, transfer_type = 0, interval = 0;
        UInt16 max_pkt = 0;
        if ((*intf)->GetPipeProperties(
                intf, pipe_ref, &direction, &number, &transfer_type, &max_pkt, &interval
            ) != kIOReturnSuccess) {
            continue;
        }
        if (transfer_type == kUSBInterrupt && direction == kUSBIn && *out_in_pipe == 0) {
            *out_in_pipe = pipe_ref;
            *out_in_max_pkt = (max_pkt > 0) ? max_pkt : 64;
        } else if (transfer_type == kUSBInterrupt && direction == kUSBOut && *out_out_pipe == 0) {
            *out_out_pipe = pipe_ref;
        }
    }
}

static IOReturn open_interface_auto(IOUSBInterfaceInterface300 **intf, bool force_seize) {
    if (force_seize) {
        return (*intf)->USBInterfaceOpenSeize(intf);
    }
    IOReturn kr = (*intf)->USBInterfaceOpen(intf);
    if (kr == kIOReturnExclusiveAccess) {
        kr = (*intf)->USBInterfaceOpenSeize(intf);
    }
    return kr;
}

static void async_read_callback(void *refcon, IOReturn result, void *arg0) {
    async_read_state_t *st = (async_read_state_t *)refcon;
    st->result = result;
    st->bytes_read = (uint32_t)(uintptr_t)arg0;
    st->completed = true;
}

static void send_rumble_packet(
    IOUSBInterfaceInterface300 **intf,
    uint8_t out_pipe,
    uint8_t *seq,
    uint8_t left,
    uint8_t right,
    uint8_t dur_10ms
) {
    if (!intf || out_pipe == 0) {
        return;
    }
    uint8_t pkt[13] = {
        0x09, 0x00, (*seq)++, 0x09,
        0x00, 0x0f, 0x00, 0x00,
        left, right, dur_10ms, 0x00, 0x00
    };
    IOReturn kr = (*intf)->WritePipe(intf, out_pipe, pkt, sizeof(pkt));
    if (kr == kIOUSBPipeStalled) {
        (*intf)->ClearPipeStallBothEnds(intf, out_pipe);
    }
}

static void handle_gip_packet(bridge_ctx_t *ctx, const uint8_t *buf, uint32_t len) {
    if (!buf || len == 0) {
        return;
    }

    uint8_t cmd = buf[0];
    if (cmd != 0x20 && cmd != 0x07) {
        return;
    }

    bool changed = false;
    gamepad_state_t next_snap;

    pthread_mutex_lock(&ctx->lock);
    gamepad_state_t prev = ctx->state;
    gamepad_state_t *cur = &ctx->state;

    if (cmd == 0x20 && len >= 18) {
        uint8_t b1 = buf[4];
        uint8_t b2 = buf[5];
        uint16_t lt = read_u16_le(buf + 6);
        uint16_t rt = read_u16_le(buf + 8);
        int16_t lx = read_i16_le(buf + 10);
        int16_t ly = read_i16_le(buf + 12);
        int16_t rx = read_i16_le(buf + 14);
        int16_t ry = read_i16_le(buf + 16);

        double dz = ctx->opts.deadzone;
        double nlx = normalize_stick_axis(lx, dz);
        double nly = normalize_stick_axis(ly, dz);
        double nrx = normalize_stick_axis(rx, dz);
        double nry = normalize_stick_axis(ry, dz);
        if (ctx->opts.invert_y) {
            nly = clean_zero(-nly);
            nry = clean_zero(-nry);
        }

        cur->axes[0] = nlx;
        cur->axes[1] = nly;
        cur->axes[2] = nrx;
        cur->axes[3] = nry;

        cur->buttons[0]  = (b1 & 0x10u) ? 1.0 : 0.0; /* A */
        cur->buttons[1]  = (b1 & 0x20u) ? 1.0 : 0.0; /* B */
        cur->buttons[2]  = (b1 & 0x40u) ? 1.0 : 0.0; /* X */
        cur->buttons[3]  = (b1 & 0x80u) ? 1.0 : 0.0; /* Y */
        cur->buttons[4]  = (b2 & 0x10u) ? 1.0 : 0.0; /* LB */
        cur->buttons[5]  = (b2 & 0x20u) ? 1.0 : 0.0; /* RB */
        cur->buttons[6]  = normalize_trigger(lt);    /* LT */
        cur->buttons[7]  = normalize_trigger(rt);    /* RT */
        cur->buttons[8]  = (b1 & 0x08u) ? 1.0 : 0.0; /* View */
        cur->buttons[9]  = (b1 & 0x04u) ? 1.0 : 0.0; /* Menu */
        cur->buttons[10] = (b2 & 0x40u) ? 1.0 : 0.0; /* LS */
        cur->buttons[11] = (b2 & 0x80u) ? 1.0 : 0.0; /* RS */
        cur->buttons[12] = (b2 & 0x01u) ? 1.0 : 0.0; /* Up */
        cur->buttons[13] = (b2 & 0x02u) ? 1.0 : 0.0; /* Down */
        cur->buttons[14] = (b2 & 0x04u) ? 1.0 : 0.0; /* Left */
        cur->buttons[15] = (b2 & 0x08u) ? 1.0 : 0.0; /* Right */

        cur->share_raw = (len > 18) && ((buf[18] & 0x01u) != 0);
        cur->buttons[17] = cur->share_raw ? 1.0 : 0.0;
        cur->buttons[16] = (cur->guide_raw || (ctx->opts.share_as_guide && cur->share_raw))
                               ? 1.0
                               : 0.0;
    } else if (cmd == 0x07 && len >= 5) {
        cur->guide_raw = (buf[4] & 0x01u) != 0;
        cur->buttons[16] = (cur->guide_raw || (ctx->opts.share_as_guide && cur->share_raw))
                               ? 1.0
                               : 0.0;
    }

    if (!gamepad_states_equal(&prev, cur)) {
        ctx->state_dirty = true;
        changed = true;
        next_snap = *cur;
    }
    pthread_mutex_unlock(&ctx->lock);

    if (changed) {
        ws_server_wake(ctx->ws);
        if (ctx->opts.verbose) {
            printf("[usb] axes=[%.2f,%.2f,%.2f,%.2f] LT=%.2f RT=%.2f A=%d B=%d X=%d Y=%d Guide=%d Share=%d\n",
                   next_snap.axes[0], next_snap.axes[1], next_snap.axes[2], next_snap.axes[3],
                   next_snap.buttons[6], next_snap.buttons[7],
                   (int)next_snap.buttons[0], (int)next_snap.buttons[1],
                   (int)next_snap.buttons[2], (int)next_snap.buttons[3],
                   (int)next_snap.buttons[16], (int)next_snap.buttons[17]);
            fflush(stdout);
        }
    }
}

static void set_disconnected_state(bridge_ctx_t *ctx) {
    bool was_connected = false;
    pthread_mutex_lock(&ctx->lock);
    was_connected = ctx->state.connected;
    memset(&ctx->state, 0, sizeof(ctx->state));
    ctx->state.connected = false;
    ctx->rumble.pending = false;
    if (was_connected) {
        ctx->state_dirty = true;
    }
    pthread_mutex_unlock(&ctx->lock);

    if (was_connected) {
        ws_server_wake(ctx->ws);
    }
}

static void sleep_interruptible_ms(int total_ms) {
    int elapsed = 0;
    while (!g_stop_requested && elapsed < total_ms) {
        int step = (total_ms - elapsed > 100) ? 100 : (total_ms - elapsed);
        usleep((useconds_t)step * 1000u);
        elapsed += step;
    }
}

static bool run_usb_session(bridge_ctx_t *ctx) {
    usb_device_info_t info;
    io_service_t dev_service = find_target_device(&ctx->opts, &info);
    if (dev_service == IO_OBJECT_NULL) {
        return false;
    }

    IOUSBDeviceInterface320 **dev = NULL;
    IOUSBInterfaceInterface300 **selected_intf = NULL;
    CFRunLoopSourceRef async_source = NULL;
    bool dev_open = false;
    bool intf_open = false;
    uint8_t in_pipe = 0;
    uint16_t in_max_pkt = 64;
    uint8_t out_pipe = 0;
    uint8_t rumble_seq = 0;

    IOReturn kr = create_usb_device_interface(dev_service, &dev);
    IOObjectRelease(dev_service);
    if (kr != kIOReturnSuccess || !dev) {
        return false;
    }

    if (ctx->opts.force_seize) {
        kr = (*dev)->USBDeviceOpenSeize(dev);
    } else {
        kr = (*dev)->USBDeviceOpen(dev);
        if (kr == kIOReturnExclusiveAccess) {
            kr = (*dev)->USBDeviceOpenSeize(dev);
        }
    }
    if (kr != kIOReturnSuccess) {
        if (ctx->opts.verbose) {
            fprintf(stderr, "[usb] No se pudo abrir dispositivo 0x%04x:0x%04x (0x%08x)\n",
                    info.id_vendor, info.id_product, (unsigned int)kr);
        }
        goto cleanup;
    }
    dev_open = true;

    UInt8 config_val = 0;
    if ((*dev)->GetConfiguration(dev, &config_val) == kIOReturnSuccess && config_val == 0) {
        UInt8 target_cfg = 1;
        IOUSBConfigurationDescriptorPtr cfg_desc = NULL;
        if ((*dev)->GetConfigurationDescriptorPtr(dev, 0, &cfg_desc) == kIOReturnSuccess && cfg_desc) {
            target_cfg = cfg_desc->bConfigurationValue;
        }
        kr = (*dev)->SetConfiguration(dev, target_cfg);
        if (kr != kIOReturnSuccess) {
            if (ctx->opts.verbose) {
                fprintf(stderr, "[usb] SetConfiguration(%u) fallo (0x%08x)\n",
                        target_cfg, (unsigned int)kr);
            }
            goto cleanup;
        }
        usleep(100000);
    }

    IOUSBFindInterfaceRequest req;
    req.bInterfaceClass = kIOUSBFindInterfaceDontCare;
    req.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
    req.bInterfaceProtocol = kIOUSBFindInterfaceDontCare;
    req.bAlternateSetting = kIOUSBFindInterfaceDontCare;

    io_iterator_t intf_iter = IO_OBJECT_NULL;
    kr = (*dev)->CreateInterfaceIterator(dev, &req, &intf_iter);
    if (kr != kIOReturnSuccess) {
        goto cleanup;
    }

    int best_score = -1;
    io_service_t intf_service = IO_OBJECT_NULL;
    while ((intf_service = IOIteratorNext(intf_iter)) != IO_OBJECT_NULL) {
        IOUSBInterfaceInterface300 **cand = NULL;
        IOReturn ikr = create_usb_interface_interface(intf_service, &cand);
        IOObjectRelease(intf_service);
        if (ikr != kIOReturnSuccess || !cand) {
            continue;
        }

        UInt8 icls = 0, isub = 0, ipro = 0;
        (*cand)->GetInterfaceClass(cand, &icls);
        (*cand)->GetInterfaceSubClass(cand, &isub);
        (*cand)->GetInterfaceProtocol(cand, &ipro);

        int score = 0;
        if (icls == GIP_CLASS && isub == GIP_SUBCLASS && ipro == GIP_PROTOCOL) {
            score = 100;
        } else if (icls == GIP_CLASS) {
            score = 50;
        } else {
            (*cand)->Release(cand);
            continue;
        }

        if (open_interface_auto(cand, ctx->opts.force_seize) != kIOReturnSuccess) {
            (*cand)->Release(cand);
            continue;
        }

        uint8_t cand_in = 0, cand_out = 0;
        uint16_t cand_in_max = 64;
        find_interrupt_pipes(cand, &cand_in, &cand_in_max, &cand_out);
        if (cand_in != 0 && cand_out != 0) {
            score += 20;
        } else if (cand_in != 0) {
            score += 10;
        }

        if (cand_in != 0 && score > best_score) {
            if (selected_intf) {
                (*selected_intf)->USBInterfaceClose(selected_intf);
                (*selected_intf)->Release(selected_intf);
            }
            selected_intf = cand;
            intf_open = true;
            best_score = score;
            in_pipe = cand_in;
            in_max_pkt = cand_in_max;
            out_pipe = cand_out;
        } else {
            (*cand)->USBInterfaceClose(cand);
            (*cand)->Release(cand);
        }
    }
    IOObjectRelease(intf_iter);

    if (!selected_intf || !intf_open || in_pipe == 0) {
        goto cleanup;
    }

    /* Enviar paquete GIP Power On */
    if (out_pipe != 0) {
        uint8_t gip_power_on[5] = {0x05, 0x20, 0x00, 0x01, 0x00};
        IOReturn wkr = (*selected_intf)->WritePipe(selected_intf, out_pipe, gip_power_on, sizeof(gip_power_on));
        if (wkr == kIOUSBPipeStalled) {
            (*selected_intf)->ClearPipeStallBothEnds(selected_intf, out_pipe);
        }
    }

    kr = (*selected_intf)->CreateInterfaceAsyncEventSource(selected_intf, &async_source);
    if (kr != kIOReturnSuccess || !async_source) {
        goto cleanup;
    }

    CFRunLoopRef rl = CFRunLoopGetCurrent();
    CFRunLoopAddSource(rl, async_source, kCFRunLoopDefaultMode);

    pthread_mutex_lock(&ctx->lock);
    memset(&ctx->state, 0, sizeof(ctx->state));
    ctx->state.connected = true;
    snprintf(ctx->state.device_name, sizeof(ctx->state.device_name), "%s", info.product);
    ctx->state.vid = info.id_vendor;
    ctx->state.pid = info.id_product;
    ctx->state_dirty = true;
    ctx->usb_runloop = rl;
    pthread_mutex_unlock(&ctx->lock);

    ws_server_wake(ctx->ws);

    printf("[usb] Control conectado: %s (0x%04x:0x%04x, IN=pipe %u, OUT=pipe %u)\n",
           info.product, info.id_vendor, info.id_product, in_pipe, out_pipe);
    fflush(stdout);

    uint32_t read_size = (in_max_pkt > 0 && in_max_pkt <= MAX_USB_PACKET_SIZE) ? in_max_pkt : 64;
    if (read_size < 64) {
        read_size = 64;
    }
    uint8_t buf[MAX_USB_PACKET_SIZE];
    async_read_state_t async_st;
    memset(&async_st, 0, sizeof(async_st));
    bool async_pending = false;

    while (!g_stop_requested) {
        /* Procesar vibracion pendiente si llego por WebSocket */
        rumble_cmd_t rcmd;
        memset(&rcmd, 0, sizeof(rcmd));
        pthread_mutex_lock(&ctx->lock);
        if (ctx->rumble.pending) {
            rcmd = ctx->rumble;
            ctx->rumble.pending = false;
        }
        pthread_mutex_unlock(&ctx->lock);

        if (rcmd.pending && out_pipe != 0) {
            send_rumble_packet(selected_intf, out_pipe, &rumble_seq, rcmd.left, rcmd.right, rcmd.duration_10ms);
        }

        if (!async_pending) {
            memset(&async_st, 0, sizeof(async_st));
            memset(buf, 0, read_size);
            kr = (*selected_intf)->ReadPipeAsync(
                selected_intf, in_pipe, buf, read_size, async_read_callback, &async_st
            );
            if (kr != kIOReturnSuccess) {
                if (kr == kIOUSBPipeStalled) {
                    (*selected_intf)->ClearPipeStallBothEnds(selected_intf, in_pipe);
                    continue;
                }
                break;
            }
            async_pending = true;
        }

        CFRunLoopRunInMode(kCFRunLoopDefaultMode, USB_RUNLOOP_SLICE_SEC, true);

        if (async_st.completed) {
            async_pending = false;
            if (async_st.result == kIOReturnSuccess) {
                handle_gip_packet(ctx, buf, async_st.bytes_read);
            } else if (async_st.result == kIOReturnAborted) {
                if (g_stop_requested) {
                    break;
                }
            } else if (async_st.result == kIOUSBPipeStalled) {
                (*selected_intf)->ClearPipeStallBothEnds(selected_intf, in_pipe);
            } else {
                break;
            }
        }
    }

    /* Apagar vibracion antes de cerrar */
    if (out_pipe != 0) {
        send_rumble_packet(selected_intf, out_pipe, &rumble_seq, 0, 0, 0);
    }

    pthread_mutex_lock(&ctx->lock);
    ctx->usb_runloop = NULL;
    pthread_mutex_unlock(&ctx->lock);

    if (!g_stop_requested) {
        printf("[usb] Control desconectado (%s). Esperando reconexion...\n", info.product);
        fflush(stdout);
    }

cleanup:
    if (selected_intf) {
        if (intf_open) {
            if (in_pipe != 0) {
                (*selected_intf)->AbortPipe(selected_intf, in_pipe);
            }
            if (out_pipe != 0) {
                (*selected_intf)->AbortPipe(selected_intf, out_pipe);
            }
            if (async_source) {
                CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
                CFRunLoopRemoveSource(CFRunLoopGetCurrent(), async_source, kCFRunLoopDefaultMode);
                CFRelease(async_source);
            }
            (*selected_intf)->USBInterfaceClose(selected_intf);
        }
        (*selected_intf)->Release(selected_intf);
    }
    if (dev) {
        if (dev_open) {
            (*dev)->USBDeviceClose(dev);
        }
        (*dev)->Release(dev);
    }

    set_disconnected_state(ctx);
    return true;
}

static void *usb_thread_main(void *arg) {
    bridge_ctx_t *ctx = (bridge_ctx_t *)arg;
    bool announced_waiting = false;

    while (!g_stop_requested) {
        bool had_device = run_usb_session(ctx);
        if (g_stop_requested) {
            break;
        }
        if (!had_device && !announced_waiting) {
            printf("[usb] Esperando control Xbox/PowerA (reintentando cada 1s)...\n");
            fflush(stdout);
            announced_waiting = true;
        } else if (had_device) {
            announced_waiting = false;
        }
        sleep_interruptible_ms(RECONNECT_INTERVAL_MS);
    }

    return NULL;
}

/* ==================== CLI ==================== */

static void print_usage(const char *prog) {
    printf("Uso: %s [opciones]\n\n", prog);
    printf("Puente nativo USB (IOKit GIP) -> WebSocket (W3C Gamepad) para controles PowerA/Xbox.\n\n");
    printf("Opciones:\n");
    printf("  --port <num>          Puerto TCP en 127.0.0.1 (por defecto %u; 0 = efimero).\n",
           WS_DEFAULT_PORT);
    printf("  --deadzone <0.0..0.4> Zona muerta suavizada para sticks (por defecto 0.10).\n");
    printf("  --vid <hex>           Filtra por idVendor (ej. 0x20d6).\n");
    printf("  --pid <hex>           Filtra por idProduct (ej. 0x200a).\n");
    printf("  --seize               Usa USBDeviceOpenSeize / USBInterfaceOpenSeize.\n");
    printf("  --no-invert-y         No invierte los ejes Y (por defecto Y se invierte a W3C).\n");
    printf("  --share-as-guide      Mapea el boton Share tambien al indice 16 (Guide).\n");
    printf("  --verbose             Muestra logs de conexiones, rumble y cambios de estado.\n");
    printf("  -h, --help            Muestra esta ayuda.\n");
}

static bool parse_u16_arg(const char *str, uint16_t *out) {
    if (!str || !*str) return false;
    char *end = NULL;
    unsigned long val = strtoul(str, &end, 0);
    if (!end || *end != '\0' || val > 0xFFFFul) return false;
    *out = (uint16_t)val;
    return true;
}

int main(int argc, char **argv) {
    bridge_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.port = WS_DEFAULT_PORT;
    opts.deadzone = 0.10;
    opts.invert_y = true;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.port)) {
                fprintf(stderr, "Error: --port requiere un numero valido (0..65535).\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--deadzone") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --deadzone requiere un valor entre 0.0 y 0.4.\n");
                return 2;
            }
            char *end = NULL;
            double dz = strtod(argv[++i], &end);
            if (!end || *end != '\0' || !isfinite(dz) || dz < 0.0 || dz > 0.4) {
                fprintf(stderr, "Error: --deadzone debe estar entre 0.0 y 0.4.\n");
                return 2;
            }
            opts.deadzone = dz;
        } else if (strcmp(argv[i], "--vid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.vid)) {
                fprintf(stderr, "Error: --vid requiere un valor hex/entero de 16 bits (ej. 0x20d6).\n");
                return 2;
            }
            opts.has_vid = true;
        } else if (strcmp(argv[i], "--pid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.pid)) {
                fprintf(stderr, "Error: --pid requiere un valor hex/entero de 16 bits (ej. 0x200a).\n");
                return 2;
            }
            opts.has_pid = true;
        } else if (strcmp(argv[i], "--seize") == 0) {
            opts.force_seize = true;
        } else if (strcmp(argv[i], "--no-invert-y") == 0) {
            opts.invert_y = false;
        } else if (strcmp(argv[i], "--share-as-guide") == 0) {
            opts.share_as_guide = true;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            opts.verbose = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Error: opcion desconocida '%s'\n\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    install_signal_handlers();

    bridge_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.opts = opts;
    if (pthread_mutex_init(&ctx.lock, NULL) != 0) {
        fprintf(stderr, "Error: no se pudo inicializar mutex.\n");
        return 1;
    }

    ws_server_config_t ws_cfg;
    memset(&ws_cfg, 0, sizeof(ws_cfg));
    ws_cfg.port = opts.port;
    ws_cfg.on_connect = on_ws_connect;
    ws_cfg.on_disconnect = on_ws_disconnect;
    ws_cfg.on_message = on_ws_message;
    ws_cfg.user_data = &ctx;

    ctx.ws = ws_server_create(&ws_cfg);
    if (!ctx.ws) {
        fprintf(stderr, "Error: no se pudo abrir servidor WebSocket en 127.0.0.1:%u (%s).\n",
                opts.port, strerror(errno));
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }

    uint16_t bound_port = ws_server_port(ctx.ws);
    printf("============================================================\n");
    printf(" PowerA Mac Adapter - Puente USB -> WebSocket\n");
    printf("------------------------------------------------------------\n");
    printf(" WebSocket   : ws://127.0.0.1:%u\n", bound_port);
    printf(" Deadzone    : %.2f | Invertir Y: %s | Share->Guide: %s\n",
           opts.deadzone,
           opts.invert_y ? "si" : "no",
           opts.share_as_guide ? "si" : "no");
    if (opts.has_vid || opts.has_pid) {
        char vid_str[16] = "cualquiera";
        char pid_str[16] = "cualquiera";
        if (opts.has_vid) snprintf(vid_str, sizeof(vid_str), "0x%04x", opts.vid);
        if (opts.has_pid) snprintf(pid_str, sizeof(pid_str), "0x%04x", opts.pid);
        printf(" Filtro USB  : VID=%s PID=%s\n", vid_str, pid_str);
    } else {
        printf(" Filtro USB  : Autodeteccion Xbox/PowerA\n");
    }
    printf(" Estado      : Buscando control... (Ctrl+C para detener)\n");
    printf("============================================================\n");
    fflush(stdout);

    pthread_t usb_thread;
    if (pthread_create(&usb_thread, NULL, usb_thread_main, &ctx) != 0) {
        fprintf(stderr, "Error: no se pudo crear hilo USB.\n");
        ws_server_destroy(ctx.ws);
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }

    int64_t last_broadcast_ms = monotonic_ms();
    char json_buf[1024];

    while (!g_stop_requested) {
        int rc = ws_server_poll(ctx.ws, 100);
        if (rc < 0) {
            break;
        }

        int64_t now = monotonic_ms();
        bool should_broadcast = false;
        gamepad_state_t snap;

        pthread_mutex_lock(&ctx.lock);
        if (ctx.state_dirty) {
            ctx.state_dirty = false;
            should_broadcast = true;
            snap = ctx.state;
        } else if (now - last_broadcast_ms >= HEARTBEAT_INTERVAL_MS &&
                   ws_server_client_count(ctx.ws) > 0) {
            should_broadcast = true;
            snap = ctx.state;
        }
        pthread_mutex_unlock(&ctx.lock);

        if (should_broadcast) {
            size_t len = format_state_json(&snap, json_buf, sizeof(json_buf));
            if (len > 0 && ws_server_client_count(ctx.ws) > 0) {
                (void)ws_server_broadcast_text(ctx.ws, json_buf, len);
            }
            last_broadcast_ms = now;
        }
    }

    printf("\nDeteniendo powera_bridge...\n");
    fflush(stdout);

    /* Despertar hilo USB para cierre inmediato */
    pthread_mutex_lock(&ctx.lock);
    CFRunLoopRef rl = ctx.usb_runloop;
    if (rl) {
        CFRetain(rl);
    }
    pthread_mutex_unlock(&ctx.lock);
    if (rl) {
        CFRunLoopStop(rl);
        CFRelease(rl);
    }

    pthread_join(usb_thread, NULL);
    ws_server_destroy(ctx.ws);
    pthread_mutex_destroy(&ctx.lock);

    printf("powera_bridge detenido limpiamente.\n");
    return 0;
}
