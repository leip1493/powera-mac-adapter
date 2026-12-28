#include "gip_usb.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOReturn.h>
#include <IOKit/usb/IOUSBLib.h>

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define GIP_CLASS              0xFF
#define GIP_SUBCLASS           0x47
#define GIP_PROTOCOL           0xD0
#define MAX_USB_PACKET_SIZE    512
#define RECONNECT_INTERVAL_MS  1000
#define USB_RUNLOOP_SLICE_SEC  0.05

typedef struct {
    char product[256];
    char vendor[256];
    uint16_t id_vendor;
    uint16_t id_product;
} gip_usb_device_info_t;

typedef struct {
    bool pending;
    uint8_t left;
    uint8_t right;
    uint8_t duration_10ms;
} gip_rumble_cmd_t;

typedef struct {
    bool completed;
    IOReturn result;
    uint32_t bytes_read;
} gip_async_read_state_t;

struct gip_usb {
    gip_usb_opts_t opts;
    gip_state_cb_t on_state;
    void *user_data;

    pthread_mutex_t lock;
    pthread_t thread;
    bool stop_requested;
    bool thread_started;
    bool busy_warned;

    gip_gamepad_state_t state;
    gip_rumble_cmd_t rumble;
    CFRunLoopRef usb_runloop;
};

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

static bool gamepad_states_equal(const gip_gamepad_state_t *a, const gip_gamepad_state_t *b) {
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

static void read_device_registry_info(io_service_t service, gip_usb_device_info_t *info) {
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

static bool is_known_xbox_or_powera(const gip_usb_device_info_t *info) {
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

static bool matches_target(const gip_usb_device_info_t *info, const gip_usb_opts_t *opts) {
    if (opts->has_vid || opts->has_pid) {
        if (opts->has_vid && info->id_vendor != opts->vid) return false;
        if (opts->has_pid && info->id_product != opts->pid) return false;
        return true;
    }
    return is_known_xbox_or_powera(info);
}

static io_service_t find_target_device(const gip_usb_opts_t *opts, gip_usb_device_info_t *out_info) {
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
        gip_usb_device_info_t info;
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
    gip_async_read_state_t *st = (gip_async_read_state_t *)refcon;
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

static bool is_stop_requested(gip_usb_t *usb) {
    pthread_mutex_lock(&usb->lock);
    bool stop = usb->stop_requested;
    pthread_mutex_unlock(&usb->lock);
    return stop;
}

static void handle_gip_packet(gip_usb_t *usb, const uint8_t *buf, uint32_t len) {
    if (!buf || len == 0) {
        return;
    }

    uint8_t cmd = buf[0];
    if (cmd != 0x20 && cmd != 0x07) {
        return;
    }

    bool changed = false;
    gip_gamepad_state_t next_snap;

    pthread_mutex_lock(&usb->lock);
    gip_gamepad_state_t prev = usb->state;
    gip_gamepad_state_t *cur = &usb->state;

    if (cmd == 0x20 && len >= 18) {
        uint8_t b1 = buf[4];
        uint8_t b2 = buf[5];
        uint16_t lt = read_u16_le(buf + 6);
        uint16_t rt = read_u16_le(buf + 8);
        int16_t lx = read_i16_le(buf + 10);
        int16_t ly = read_i16_le(buf + 12);
        int16_t rx = read_i16_le(buf + 14);
        int16_t ry = read_i16_le(buf + 16);

        double dz = usb->opts.deadzone;
        double nlx = normalize_stick_axis(lx, dz);
        double nly = normalize_stick_axis(ly, dz);
        double nrx = normalize_stick_axis(rx, dz);
        double nry = normalize_stick_axis(ry, dz);
        if (usb->opts.invert_y) {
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
        cur->buttons[16] = (cur->guide_raw || (usb->opts.share_as_guide && cur->share_raw))
                               ? 1.0
                               : 0.0;
    } else if (cmd == 0x07 && len >= 5) {
        cur->guide_raw = (buf[4] & 0x01u) != 0;
        cur->buttons[16] = (cur->guide_raw || (usb->opts.share_as_guide && cur->share_raw))
                               ? 1.0
                               : 0.0;
    }

    if (!gamepad_states_equal(&prev, cur)) {
        changed = true;
        next_snap = *cur;
    }
    pthread_mutex_unlock(&usb->lock);

    if (changed && usb->on_state) {
        usb->on_state(&next_snap, usb->user_data);
    }
}

static void set_disconnected_state(gip_usb_t *usb) {
    bool was_connected = false;
    gip_gamepad_state_t snap;
    memset(&snap, 0, sizeof(snap));

    pthread_mutex_lock(&usb->lock);
    was_connected = usb->state.connected;
    memset(&usb->state, 0, sizeof(usb->state));
    usb->state.connected = false;
    usb->rumble.pending = false;
    snap = usb->state;
    pthread_mutex_unlock(&usb->lock);

    if (was_connected && usb->on_state) {
        usb->on_state(&snap, usb->user_data);
    }
}

static void sleep_interruptible_ms(gip_usb_t *usb, int total_ms) {
    int elapsed = 0;
    while (!is_stop_requested(usb) && elapsed < total_ms) {
        int step = (total_ms - elapsed > 100) ? 100 : (total_ms - elapsed);
        usleep((useconds_t)step * 1000u);
        elapsed += step;
    }
}

static bool run_usb_session(gip_usb_t *usb) {
    gip_usb_device_info_t info;
    io_service_t dev_service = find_target_device(&usb->opts, &info);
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

    if (usb->opts.force_seize) {
        kr = (*dev)->USBDeviceOpenSeize(dev);
    } else {
        kr = (*dev)->USBDeviceOpen(dev);
        if (kr == kIOReturnExclusiveAccess) {
            kr = (*dev)->USBDeviceOpenSeize(dev);
        }
    }
    if (kr != kIOReturnSuccess) {
        if (kr == kIOReturnExclusiveAccess && !usb->busy_warned) {
            fprintf(stderr,
                    "[usb] Dispositivo ocupado (0xe00002c5): otra app o el navegador (WebUSB) tiene el control abierto.\n"
                    "      Cierra la otra app o cambia la extension a \"Bridge WebSocket\". Reintentando...\n");
            fflush(stderr);
            usb->busy_warned = true;
        } else if (usb->opts.verbose) {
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
            if (usb->opts.verbose) {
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

        if (open_interface_auto(cand, usb->opts.force_seize) != kIOReturnSuccess) {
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

    gip_gamepad_state_t connected_snap;
    pthread_mutex_lock(&usb->lock);
    memset(&usb->state, 0, sizeof(usb->state));
    usb->state.connected = true;
    snprintf(usb->state.device_name, sizeof(usb->state.device_name), "%s", info.product);
    usb->state.vid = info.id_vendor;
    usb->state.pid = info.id_product;
    usb->usb_runloop = rl;
    usb->busy_warned = false;
    connected_snap = usb->state;
    pthread_mutex_unlock(&usb->lock);

    if (usb->on_state) {
        usb->on_state(&connected_snap, usb->user_data);
    }

    if (usb->opts.verbose) {
        printf("[usb] Control conectado: %s (0x%04x:0x%04x, IN=pipe %u, OUT=pipe %u)\n",
               info.product, info.id_vendor, info.id_product, in_pipe, out_pipe);
        fflush(stdout);
    }

    uint32_t read_size = (in_max_pkt > 0 && in_max_pkt <= MAX_USB_PACKET_SIZE) ? in_max_pkt : 64;
    if (read_size < 64) {
        read_size = 64;
    }
    uint8_t buf[MAX_USB_PACKET_SIZE];
    gip_async_read_state_t async_st;
    memset(&async_st, 0, sizeof(async_st));
    bool async_pending = false;

    while (!is_stop_requested(usb)) {
        gip_rumble_cmd_t rcmd;
        memset(&rcmd, 0, sizeof(rcmd));
        pthread_mutex_lock(&usb->lock);
        if (usb->rumble.pending) {
            rcmd = usb->rumble;
            usb->rumble.pending = false;
        }
        pthread_mutex_unlock(&usb->lock);

        if (rcmd.pending && out_pipe != 0) {
            send_rumble_packet(selected_intf, out_pipe, &rumble_seq,
                               rcmd.left, rcmd.right, rcmd.duration_10ms);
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
                handle_gip_packet(usb, buf, async_st.bytes_read);
            } else if (async_st.result == kIOReturnAborted) {
                if (is_stop_requested(usb)) {
                    break;
                }
            } else if (async_st.result == kIOUSBPipeStalled) {
                (*selected_intf)->ClearPipeStallBothEnds(selected_intf, in_pipe);
            } else {
                break;
            }
        }
    }

    if (out_pipe != 0) {
        send_rumble_packet(selected_intf, out_pipe, &rumble_seq, 0, 0, 0);
    }

    pthread_mutex_lock(&usb->lock);
    usb->usb_runloop = NULL;
    pthread_mutex_unlock(&usb->lock);

    if (usb->opts.verbose && !is_stop_requested(usb)) {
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

    set_disconnected_state(usb);
    return true;
}

static void *usb_thread_main(void *arg) {
    gip_usb_t *usb = (gip_usb_t *)arg;
    bool announced_waiting = false;

    while (!is_stop_requested(usb)) {
        bool had_device = run_usb_session(usb);
        if (is_stop_requested(usb)) {
            break;
        }
        if (!had_device && !announced_waiting && usb->opts.verbose) {
            printf("[usb] Esperando control Xbox/PowerA (reintentando cada 1s)...\n");
            fflush(stdout);
            announced_waiting = true;
        } else if (had_device) {
            announced_waiting = false;
        }
        sleep_interruptible_ms(usb, RECONNECT_INTERVAL_MS);
    }

    return NULL;
}

gip_usb_t *gip_usb_start(const gip_usb_opts_t *opts, gip_state_cb_t on_state, void *user_data) {
    gip_usb_t *usb = (gip_usb_t *)calloc(1, sizeof(*usb));
    if (!usb) {
        return NULL;
    }

    if (opts) {
        usb->opts = *opts;
    } else {
        usb->opts.deadzone = 0.10;
        usb->opts.invert_y = true;
    }
    usb->on_state = on_state;
    usb->user_data = user_data;

    if (pthread_mutex_init(&usb->lock, NULL) != 0) {
        free(usb);
        return NULL;
    }

    if (pthread_create(&usb->thread, NULL, usb_thread_main, usb) != 0) {
        pthread_mutex_destroy(&usb->lock);
        free(usb);
        return NULL;
    }

    usb->thread_started = true;
    return usb;
}

void gip_usb_get_state(gip_usb_t *usb, gip_gamepad_state_t *out) {
    if (!usb || !out) {
        return;
    }
    pthread_mutex_lock(&usb->lock);
    *out = usb->state;
    pthread_mutex_unlock(&usb->lock);
}

void gip_usb_request_rumble(gip_usb_t *usb, uint8_t left, uint8_t right, uint8_t dur_10ms) {
    if (!usb) {
        return;
    }
    CFRunLoopRef rl = NULL;
    pthread_mutex_lock(&usb->lock);
    usb->rumble.pending = true;
    usb->rumble.left = left;
    usb->rumble.right = right;
    usb->rumble.duration_10ms = dur_10ms;
    rl = usb->usb_runloop;
    if (rl) {
        CFRetain(rl);
    }
    pthread_mutex_unlock(&usb->lock);

    if (rl) {
        CFRunLoopStop(rl);
        CFRelease(rl);
    }
}

void gip_usb_stop(gip_usb_t *usb) {
    if (!usb) {
        return;
    }

    CFRunLoopRef rl = NULL;
    pthread_mutex_lock(&usb->lock);
    usb->stop_requested = true;
    rl = usb->usb_runloop;
    if (rl) {
        CFRetain(rl);
    }
    pthread_mutex_unlock(&usb->lock);

    if (rl) {
        CFRunLoopStop(rl);
        CFRelease(rl);
    }

    if (usb->thread_started) {
        pthread_join(usb->thread, NULL);
        usb->thread_started = false;
    }

    pthread_mutex_destroy(&usb->lock);
    free(usb);
}
