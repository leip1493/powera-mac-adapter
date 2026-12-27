/*
 * usb_probe.c - Fase 1: Herramienta de diagnóstico USB nativa (IOKit) para macOS.
 *
 * Modos:
 *   --list
 *   --monitor [--vid 0xXXXX] [--pid 0xXXXX] [--init-gip] [--duration <seg>] [--seize] [--show-all] [--report <ruta> | --no-report]
 */

#include "gip_report.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOReturn.h>
#include <IOKit/usb/IOUSBLib.h>
#include <libkern/OSByteOrder.h>

#include <ctype.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define GIP_CLASS    0xFF
#define GIP_SUBCLASS 0x47
#define GIP_PROTOCOL 0xD0

#define DEFAULT_MONITOR_DURATION_SEC 10
#define READ_TIMEOUT_MS              250
#define MAX_PACKET_SIZE              512

static volatile sig_atomic_t g_stop_requested = 0;

static void handle_signal(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static void install_signal_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
}

static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static const char *ioreturn_name(IOReturn kr) {
    if (kr == kIOUSBTransactionTimeout) {
        return "kIOUSBTransactionTimeout";
    }
    switch (kr) {
        case kIOReturnSuccess:          return "kIOReturnSuccess";
        case kIOReturnError:            return "kIOReturnError";
        case kIOReturnNoMemory:         return "kIOReturnNoMemory";
        case kIOReturnNoResources:      return "kIOReturnNoResources";
        case kIOReturnIPCError:         return "kIOReturnIPCError";
        case kIOReturnNoDevice:         return "kIOReturnNoDevice";
        case kIOReturnNotPrivileged:    return "kIOReturnNotPrivileged";
        case kIOReturnBadArgument:      return "kIOReturnBadArgument";
        case kIOReturnLockedRead:       return "kIOReturnLockedRead";
        case kIOReturnLockedWrite:      return "kIOReturnLockedWrite";
        case kIOReturnExclusiveAccess:  return "kIOReturnExclusiveAccess";
        case kIOReturnUnsupported:      return "kIOReturnUnsupported";
        case kIOReturnNotOpen:          return "kIOReturnNotOpen";
        case kIOReturnNotAttached:      return "kIOReturnNotAttached";
        case kIOReturnBusy:             return "kIOReturnBusy";
        case kIOReturnTimeout:          return "kIOReturnTimeout";
        case kIOReturnAborted:          return "kIOReturnAborted";
        case kIOReturnNotResponding:    return "kIOReturnNotResponding";
        case kIOReturnOverrun:          return "kIOReturnOverrun";
        case kIOReturnUnderrun:         return "kIOReturnUnderrun";
        case kIOUSBPipeStalled:         return "kIOUSBPipeStalled";
        case kIOUSBTransactionReturned: return "kIOUSBTransactionReturned";
        default:                        return "IOReturn(other)";
    }
}

static const char *transfer_type_name(uint8_t transfer_type) {
    switch (transfer_type & 0x03) {
        case kUSBControl:   return "Control";
        case kUSBIsoc:      return "Isoch";
        case kUSBBulk:      return "Bulk";
        case kUSBInterrupt: return "Interrupt";
        default:            return "Unknown";
    }
}

static const char *direction_name(uint8_t direction) {
    switch (direction) {
        case kUSBIn:     return "IN";
        case kUSBOut:    return "OUT";
        case kUSBNone:   return "NONE";
        case kUSBAnyDirn:return "ANY";
        default:         return "?";
    }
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

typedef struct {
    char product[256];
    char vendor[256];
    char serial[256];
    uint16_t id_vendor;
    uint16_t id_product;
    uint16_t bcd_device;
    uint32_t location_id;
    uint8_t dev_class;
    uint8_t dev_subclass;
    uint8_t dev_protocol;
    uint8_t num_configs;
    bool has_num_configs;
} usb_device_info_t;

static bool get_registry_string_any(
    io_service_t service,
    CFStringRef primary_key,
    CFStringRef secondary_key,
    char *out,
    size_t out_size
) {
    if (get_registry_string(service, primary_key, out, out_size)) {
        return true;
    }
    if (secondary_key && get_registry_string(service, secondary_key, out, out_size)) {
        return true;
    }
    return false;
}

static void read_device_registry_info(io_service_t service, usb_device_info_t *info) {
    memset(info, 0, sizeof(*info));

    if (!get_registry_string_any(service, CFSTR("USB Product Name"), CFSTR("kUSBProductString"),
                                 info->product, sizeof(info->product))) {
        io_name_t entry_name;
        if (IORegistryEntryGetName(service, entry_name) == KERN_SUCCESS) {
            snprintf(info->product, sizeof(info->product), "%s", entry_name);
        } else {
            snprintf(info->product, sizeof(info->product), "<unknown>");
        }
    }
    if (!get_registry_string_any(service, CFSTR("USB Vendor Name"), CFSTR("kUSBVendorString"),
                                 info->vendor, sizeof(info->vendor))) {
        snprintf(info->vendor, sizeof(info->vendor), "<unknown>");
    }
    if (!get_registry_string_any(service, CFSTR("USB Serial Number"), CFSTR("kUSBSerialNumberString"),
                                 info->serial, sizeof(info->serial))) {
        snprintf(info->serial, sizeof(info->serial), "<none>");
    }

    uint32_t tmp = 0;
    if (get_registry_u32(service, CFSTR(kUSBVendorID), &tmp))            info->id_vendor = (uint16_t)tmp;
    if (get_registry_u32(service, CFSTR(kUSBProductID), &tmp))           info->id_product = (uint16_t)tmp;
    if (get_registry_u32(service, CFSTR(kUSBDeviceReleaseNumber), &tmp)) info->bcd_device = (uint16_t)tmp;
    if (get_registry_u32(service, CFSTR("locationID"), &tmp))            info->location_id = tmp;
    if (get_registry_u32(service, CFSTR(kUSBDeviceClass), &tmp))         info->dev_class = (uint8_t)tmp;
    if (get_registry_u32(service, CFSTR(kUSBDeviceSubClass), &tmp))      info->dev_subclass = (uint8_t)tmp;
    if (get_registry_u32(service, CFSTR(kUSBDeviceProtocol), &tmp))      info->dev_protocol = (uint8_t)tmp;
    if (get_registry_u32(service, CFSTR(kUSBDeviceNumConfigs), &tmp)) {
        info->num_configs = (uint8_t)tmp;
        info->has_num_configs = true;
    }
}

static IOReturn create_usb_device_interface(io_service_t service, IOUSBDeviceInterface320 ***out_dev) {
    *out_dev = NULL;
    IOCFPlugInInterface **plug_in = NULL;
    SInt32 score = 0;

    kern_return_t kr = IOCreatePlugInInterfaceForService(
        service,
        kIOUSBDeviceUserClientTypeID,
        kIOCFPlugInInterfaceID,
        &plug_in,
        &score
    );
    if (kr != kIOReturnSuccess || !plug_in) {
        return (kr != kIOReturnSuccess) ? kr : kIOReturnError;
    }

    HRESULT hr = (*plug_in)->QueryInterface(
        plug_in,
        CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID320),
        (LPVOID *)out_dev
    );
    (*plug_in)->Release(plug_in);

    if (hr != S_OK || !*out_dev) {
        *out_dev = NULL;
        return kIOReturnUnsupported;
    }
    return kIOReturnSuccess;
}

static IOReturn create_usb_interface_interface(io_service_t service, IOUSBInterfaceInterface300 ***out_intf) {
    *out_intf = NULL;
    IOCFPlugInInterface **plug_in = NULL;
    SInt32 score = 0;

    kern_return_t kr = IOCreatePlugInInterfaceForService(
        service,
        kIOUSBInterfaceUserClientTypeID,
        kIOCFPlugInInterfaceID,
        &plug_in,
        &score
    );
    if (kr != kIOReturnSuccess || !plug_in) {
        return (kr != kIOReturnSuccess) ? kr : kIOReturnError;
    }

    HRESULT hr = (*plug_in)->QueryInterface(
        plug_in,
        CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID300),
        (LPVOID *)out_intf
    );
    (*plug_in)->Release(plug_in);

    if (hr != S_OK || !*out_intf) {
        *out_intf = NULL;
        return kIOReturnUnsupported;
    }
    return kIOReturnSuccess;
}

static void print_config_descriptor(const IOUSBConfigurationDescriptor *cfg_desc, uint8_t cfg_index) {
    uint16_t total_len = OSSwapLittleToHostInt16(cfg_desc->wTotalLength);
    printf("    Configuration[%u]: bConfigurationValue=%u, bNumInterfaces=%u, wTotalLength=%u\n",
           cfg_index, cfg_desc->bConfigurationValue, cfg_desc->bNumInterfaces, total_len);

    const uint8_t *base = (const uint8_t *)cfg_desc;
    uint16_t offset = 0;

    while (offset + 2 <= total_len) {
        uint8_t desc_len = base[offset];
        uint8_t desc_type = base[offset + 1];

        if (desc_len < 2 || (uint32_t)offset + desc_len > total_len) {
            printf("      [warn] Malformed descriptor at offset %u (bLength=%u, total=%u)\n",
                   offset, desc_len, total_len);
            break;
        }

        if (desc_type == kUSBInterfaceDesc && desc_len >= sizeof(IOUSBInterfaceDescriptor)) {
            IOUSBInterfaceDescriptor idesc;
            memcpy(&idesc, base + offset, sizeof(idesc));
            printf("      Interface #%u (alt %u): class=0x%02x subclass=0x%02x protocol=0x%02x endpoints=%u\n",
                   idesc.bInterfaceNumber,
                   idesc.bAlternateSetting,
                   idesc.bInterfaceClass,
                   idesc.bInterfaceSubClass,
                   idesc.bInterfaceProtocol,
                   idesc.bNumEndpoints);
        } else if (desc_type == kUSBEndpointDesc && desc_len >= sizeof(IOUSBEndpointDescriptor)) {
            IOUSBEndpointDescriptor edesc;
            memcpy(&edesc, base + offset, sizeof(edesc));
            uint8_t ep_addr = edesc.bEndpointAddress;
            const char *dir = (ep_addr & 0x80) ? "IN" : "OUT";
            uint8_t ep_num = ep_addr & 0x0F;
            const char *type = transfer_type_name(edesc.bmAttributes & 0x03);
            uint16_t max_pkt = OSSwapLittleToHostInt16(edesc.wMaxPacketSize) & 0x07FF;
            printf("        Endpoint 0x%02x (ep=%u %s): type=%s maxPacketSize=%u interval=%u\n",
                   ep_addr, ep_num, dir, type, max_pkt, edesc.bInterval);
        }

        offset = (uint16_t)(offset + desc_len);
    }
}

static int run_list_mode(void) {
    CFMutableDictionaryRef matching = IOServiceMatching(kIOUSBDeviceClassName);
    if (!matching) {
        fprintf(stderr, "Error: IOServiceMatching(%s) returned NULL\n", kIOUSBDeviceClassName);
        return 1;
    }

    io_iterator_t iter = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter);
    if (kr != kIOReturnSuccess) {
        fprintf(stderr, "Error: IOServiceGetMatchingServices failed: 0x%08x (%s)\n",
                (unsigned int)kr, ioreturn_name(kr));
        return 1;
    }

    int count = 0;
    io_service_t service = IO_OBJECT_NULL;
    while ((service = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        count++;
        usb_device_info_t info;
        read_device_registry_info(service, &info);

        IOUSBDeviceInterface320 **dev = NULL;
        IOReturn dev_kr = create_usb_device_interface(service, &dev);
        if (dev_kr == kIOReturnSuccess && dev) {
            UInt8 num_cfgs = 0;
            if ((*dev)->GetNumberOfConfigurations(dev, &num_cfgs) == kIOReturnSuccess) {
                info.num_configs = num_cfgs;
                info.has_num_configs = true;
            }
            if (info.id_vendor == 0) {
                UInt16 v = 0;
                if ((*dev)->GetDeviceVendor(dev, &v) == kIOReturnSuccess) info.id_vendor = v;
            }
            if (info.id_product == 0) {
                UInt16 p = 0;
                if ((*dev)->GetDeviceProduct(dev, &p) == kIOReturnSuccess) info.id_product = p;
            }
            if (info.bcd_device == 0) {
                UInt16 r = 0;
                if ((*dev)->GetDeviceReleaseNumber(dev, &r) == kIOReturnSuccess) info.bcd_device = r;
            }
            if (info.location_id == 0) {
                UInt32 loc = 0;
                if ((*dev)->GetLocationID(dev, &loc) == kIOReturnSuccess) info.location_id = loc;
            }
            if (info.dev_class == 0 && info.dev_subclass == 0 && info.dev_protocol == 0) {
                UInt8 c = 0, sc = 0, pr = 0;
                if ((*dev)->GetDeviceClass(dev, &c) == kIOReturnSuccess) info.dev_class = c;
                if ((*dev)->GetDeviceSubClass(dev, &sc) == kIOReturnSuccess) info.dev_subclass = sc;
                if ((*dev)->GetDeviceProtocol(dev, &pr) == kIOReturnSuccess) info.dev_protocol = pr;
            }
        }

        printf("[%d] %s\n", count, info.product);
        printf("    Vendor Name  : %s\n", info.vendor);
        printf("    Serial Number: %s\n", info.serial);
        printf("    VID / PID    : 0x%04x / 0x%04x  (bcdDevice=0x%04x, locationID=0x%08x)\n",
               info.id_vendor, info.id_product, info.bcd_device, info.location_id);
        printf("    Device Class : class=0x%02x subclass=0x%02x protocol=0x%02x, configs=%s%u\n",
               info.dev_class, info.dev_subclass, info.dev_protocol,
               info.has_num_configs ? "" : "(unknown) ",
               info.num_configs);

        if (dev_kr != kIOReturnSuccess || !dev) {
            printf("    [warn] No se pudo obtener IOUSBDeviceInterface: 0x%08x (%s)\n",
                   (unsigned int)dev_kr, ioreturn_name(dev_kr));
        } else {
            UInt8 num_cfgs = info.num_configs;
            if (num_cfgs == 0) {
                printf("    [info] El dispositivo reporta 0 configuraciones.\n");
            }
            for (UInt8 cfg_idx = 0; cfg_idx < num_cfgs; cfg_idx++) {
                IOUSBConfigurationDescriptorPtr cfg_desc = NULL;
                IOReturn cfg_kr = (*dev)->GetConfigurationDescriptorPtr(dev, cfg_idx, &cfg_desc);
                if (cfg_kr != kIOReturnSuccess || !cfg_desc) {
                    printf("    [warn] GetConfigurationDescriptorPtr(%u) fallo: 0x%08x (%s)\n",
                           cfg_idx, (unsigned int)cfg_kr, ioreturn_name(cfg_kr));
                    continue;
                }
                print_config_descriptor(cfg_desc, cfg_idx);
            }
            (*dev)->Release(dev);
        }

        printf("\n");
        IOObjectRelease(service);
    }

    IOObjectRelease(iter);

    if (count == 0) {
        printf("No se encontraron dispositivos USB (%s).\n", kIOUSBDeviceClassName);
    } else {
        printf("Total de dispositivos USB listados: %d\n", count);
    }
    return 0;
}

typedef gip_cli_opts_t monitor_opts_t;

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

static bool matches_monitor_target(const usb_device_info_t *info, const monitor_opts_t *opts) {
    if (opts->has_vid || opts->has_pid) {
        if (opts->has_vid && info->id_vendor != opts->vid) return false;
        if (opts->has_pid && info->id_product != opts->pid) return false;
        return true;
    }
    return is_known_xbox_or_powera(info);
}

static io_service_t find_target_device(const monitor_opts_t *opts, usb_device_info_t *out_info) {
    CFMutableDictionaryRef matching = IOServiceMatching(kIOUSBDeviceClassName);
    if (!matching) {
        fprintf(stderr, "Error: IOServiceMatching(%s) returned NULL\n", kIOUSBDeviceClassName);
        return IO_OBJECT_NULL;
    }

    io_iterator_t iter = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter);
    if (kr != kIOReturnSuccess) {
        fprintf(stderr, "Error: IOServiceGetMatchingServices failed: 0x%08x (%s)\n",
                (unsigned int)kr, ioreturn_name(kr));
        return IO_OBJECT_NULL;
    }

    io_service_t matched = IO_OBJECT_NULL;
    io_service_t service = IO_OBJECT_NULL;
    while ((service = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        usb_device_info_t info;
        read_device_registry_info(service, &info);
        if (matches_monitor_target(&info, opts)) {
            matched = service;
            *out_info = info;
            break;
        }
        IOObjectRelease(service);
    }

    IOObjectRelease(iter);
    return matched;
}

static void print_hex_bytes(const uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        printf("%02x%s", buf[i], (i + 1 < len) ? " " : "");
    }
}

typedef struct {
    bool completed;
    IOReturn result;
    uint32_t bytes_read;
} async_read_state_t;

static void async_read_callback(void *refcon, IOReturn result, void *arg0) {
    async_read_state_t *st = (async_read_state_t *)refcon;
    st->result = result;
    st->bytes_read = (uint32_t)(uintptr_t)arg0;
    st->completed = true;
}

static int inspect_and_find_pipes(
    IOUSBInterfaceInterface300 **intf,
    bool verbose,
    uint8_t *out_in_pipe,
    uint16_t *out_in_max_pkt,
    uint8_t *out_out_pipe
) {
    *out_in_pipe = 0;
    *out_in_max_pkt = 64;
    *out_out_pipe = 0;

    UInt8 num_endpoints = 0;
    IOReturn kr = (*intf)->GetNumEndpoints(intf, &num_endpoints);
    if (kr != kIOReturnSuccess) {
        if (verbose) {
            fprintf(stderr, "Error: GetNumEndpoints fallo: 0x%08x (%s)\n",
                    (unsigned int)kr, ioreturn_name(kr));
        }
        return -1;
    }

    if (verbose) {
        printf("Pipes de la interfaz (numEndpoints=%u):\n", num_endpoints);
    }

    for (UInt8 pipe_ref = 1; pipe_ref <= num_endpoints; pipe_ref++) {
        UInt8 direction = 0;
        UInt8 number = 0;
        UInt8 transfer_type = 0;
        UInt16 max_pkt = 0;
        UInt8 interval = 0;

        kr = (*intf)->GetPipeProperties(
            intf, pipe_ref, &direction, &number, &transfer_type, &max_pkt, &interval
        );
        if (kr != kIOReturnSuccess) {
            if (verbose) {
                printf("  pipeRef=%u: [error GetPipeProperties 0x%08x (%s)]\n",
                       pipe_ref, (unsigned int)kr, ioreturn_name(kr));
            }
            continue;
        }

        uint8_t ep_addr = (uint8_t)(((direction == kUSBIn) ? 0x80 : 0x00) | (number & 0x0F));
        if (verbose) {
            printf("  pipeRef=%u: addr=0x%02x dir=%-3s type=%-9s maxPacketSize=%-4u interval=%u\n",
                   pipe_ref, ep_addr, direction_name(direction),
                   transfer_type_name(transfer_type), max_pkt, interval);
        }

        if (transfer_type == kUSBInterrupt && direction == kUSBIn && *out_in_pipe == 0) {
            *out_in_pipe = pipe_ref;
            *out_in_max_pkt = (max_pkt > 0) ? max_pkt : 64;
        } else if (transfer_type == kUSBInterrupt && direction == kUSBOut && *out_out_pipe == 0) {
            *out_out_pipe = pipe_ref;
        }
    }

    return 0;
}

static IOReturn open_interface_with_seize(
    IOUSBInterfaceInterface300 **intf,
    bool force_seize,
    const char *label,
    char *out_summary,
    size_t out_size
) {
    IOReturn kr;
    if (force_seize) {
        kr = (*intf)->USBInterfaceOpenSeize(intf);
        printf("  %s: USBInterfaceOpenSeize -> 0x%08x (%s)\n",
               label, (unsigned int)kr, ioreturn_name(kr));
        if (out_summary && out_size > 0) {
            snprintf(out_summary, out_size, "USBInterfaceOpenSeize -> 0x%08x (%s)",
                     (unsigned int)kr, ioreturn_name(kr));
        }
        return kr;
    }

    kr = (*intf)->USBInterfaceOpen(intf);
    printf("  %s: USBInterfaceOpen -> 0x%08x (%s)\n",
           label, (unsigned int)kr, ioreturn_name(kr));
    if (out_summary && out_size > 0) {
        snprintf(out_summary, out_size, "USBInterfaceOpen -> 0x%08x (%s)",
                 (unsigned int)kr, ioreturn_name(kr));
    }

    if (kr == kIOReturnExclusiveAccess) {
        printf("  %s: Acceso exclusivo ocupado, reintentando con USBInterfaceOpenSeize...\n", label);
        kr = (*intf)->USBInterfaceOpenSeize(intf);
        printf("  %s: USBInterfaceOpenSeize -> 0x%08x (%s)\n",
               label, (unsigned int)kr, ioreturn_name(kr));
        if (out_summary && out_size > 0) {
            snprintf(out_summary, out_size, "USBInterfaceOpenSeize (tras ExclusiveAccess) -> 0x%08x (%s)",
                     (unsigned int)kr, ioreturn_name(kr));
        }
    }
    return kr;
}

static int run_monitor_mode(const monitor_opts_t *opts) {
    install_signal_handlers();

    gip_report_t *report = gip_report_create(opts);
    gip_device_init_info_t *di = gip_report_init_info(report);
    int exit_code = 1;
    IOUSBDeviceInterface320 **dev = NULL;
    bool dev_open = false;
    IOUSBInterfaceInterface300 **selected_intf = NULL;
    bool intf_open = false;
    CFRunLoopSourceRef async_source = NULL;
    uint8_t in_pipe = 0;
    uint16_t in_max_pkt = 64;
    uint8_t out_pipe = 0;
    double start_time = monotonic_seconds();
    bool monitoring_started = false;
    char finish_reason[256];
    snprintf(finish_reason, sizeof(finish_reason), "Error de inicializacion");

    usb_device_info_t info;
    io_service_t dev_service = find_target_device(opts, &info);
    if (dev_service == IO_OBJECT_NULL) {
        if (opts->has_vid || opts->has_pid) {
            fprintf(stderr, "No se encontro dispositivo USB con filtro");
            if (opts->has_vid) fprintf(stderr, " VID=0x%04x", opts->vid);
            if (opts->has_pid) fprintf(stderr, " PID=0x%04x", opts->pid);
            fprintf(stderr, ".\n");
        } else {
            fprintf(stderr,
                    "No se encontro automaticamente ningun control Xbox/PowerA "
                    "(VIDs 0x20d6, 0x24c6, 0x0e6f, 0x045e o nombre con Xbox/PowerA).\n"
                    "Usa --list para ver los dispositivos y pasa --vid/--pid manualmente.\n");
        }
        snprintf(finish_reason, sizeof(finish_reason), "Error: dispositivo USB objetivo no encontrado");
        goto cleanup;
    }

    if (di) {
        di->found = true;
        snprintf(di->product, sizeof(di->product), "%s", info.product);
        snprintf(di->vendor, sizeof(di->vendor), "%s", info.vendor);
        snprintf(di->serial, sizeof(di->serial), "%s", info.serial);
        di->id_vendor = info.id_vendor;
        di->id_product = info.id_product;
        di->bcd_device = info.bcd_device;
        di->location_id = info.location_id;
    }

    printf("Dispositivo seleccionado:\n");
    printf("  Product   : %s\n", info.product);
    printf("  Vendor    : %s\n", info.vendor);
    printf("  VID / PID : 0x%04x / 0x%04x  (bcdDevice=0x%04x, locationID=0x%08x)\n",
           info.id_vendor, info.id_product, info.bcd_device, info.location_id);

    IOReturn kr = create_usb_device_interface(dev_service, &dev);
    IOObjectRelease(dev_service);
    if (kr != kIOReturnSuccess || !dev) {
        fprintf(stderr, "Error: No se pudo crear IOUSBDeviceInterface320: 0x%08x (%s)\n",
                (unsigned int)kr, ioreturn_name(kr));
        if (di) {
            snprintf(di->dev_open_result, sizeof(di->dev_open_result),
                     "create_usb_device_interface -> 0x%08x (%s)", (unsigned int)kr, ioreturn_name(kr));
        }
        snprintf(finish_reason, sizeof(finish_reason), "Error al crear IOUSBDeviceInterface320 (0x%08x)", (unsigned int)kr);
        goto cleanup;
    }

    /* 1. Abrir dispositivo */
    if (opts->force_seize) {
        kr = (*dev)->USBDeviceOpenSeize(dev);
        printf("USBDeviceOpenSeize -> 0x%08x (%s)\n", (unsigned int)kr, ioreturn_name(kr));
        if (di) {
            snprintf(di->dev_open_result, sizeof(di->dev_open_result),
                     "USBDeviceOpenSeize -> 0x%08x (%s)", (unsigned int)kr, ioreturn_name(kr));
        }
    } else {
        kr = (*dev)->USBDeviceOpen(dev);
        printf("USBDeviceOpen -> 0x%08x (%s)\n", (unsigned int)kr, ioreturn_name(kr));
        if (di) {
            snprintf(di->dev_open_result, sizeof(di->dev_open_result),
                     "USBDeviceOpen -> 0x%08x (%s)", (unsigned int)kr, ioreturn_name(kr));
        }
        if (kr == kIOReturnExclusiveAccess) {
            printf("Acceso exclusivo en uso, reintentando con USBDeviceOpenSeize...\n");
            kr = (*dev)->USBDeviceOpenSeize(dev);
            printf("USBDeviceOpenSeize -> 0x%08x (%s)\n", (unsigned int)kr, ioreturn_name(kr));
            if (di) {
                snprintf(di->dev_open_result, sizeof(di->dev_open_result),
                         "USBDeviceOpenSeize (tras ExclusiveAccess) -> 0x%08x (%s)",
                         (unsigned int)kr, ioreturn_name(kr));
            }
        }
    }
    if (kr != kIOReturnSuccess) {
        fprintf(stderr, "Error: No se pudo abrir el dispositivo USB (0x%08x: %s).\n",
                (unsigned int)kr, ioreturn_name(kr));
        snprintf(finish_reason, sizeof(finish_reason), "Error al abrir dispositivo USB (0x%08x: %s)",
                 (unsigned int)kr, ioreturn_name(kr));
        goto cleanup;
    }
    dev_open = true;

    /* 2. Revisar/activar configuracion */
    UInt8 config_val = 0;
    kr = (*dev)->GetConfiguration(dev, &config_val);
    printf("GetConfiguration -> 0x%08x (%s), configActual=%u\n",
           (unsigned int)kr, ioreturn_name(kr), config_val);
    if (di) {
        if (kr == kIOReturnSuccess) {
            di->has_initial_config = true;
            di->initial_config = config_val;
            di->has_final_config = true;
            di->final_config = config_val;
        }
        snprintf(di->config_result, sizeof(di->config_result),
                 "GetConfiguration -> 0x%08x (%s)", (unsigned int)kr, ioreturn_name(kr));
    }

    if (kr == kIOReturnSuccess && config_val == 0) {
        UInt8 target_cfg = 1;
        IOUSBConfigurationDescriptorPtr cfg_desc = NULL;
        if ((*dev)->GetConfigurationDescriptorPtr(dev, 0, &cfg_desc) == kIOReturnSuccess && cfg_desc) {
            target_cfg = cfg_desc->bConfigurationValue;
        }
        printf("Configuracion actual es 0; llamando SetConfiguration(%u)...\n", target_cfg);
        kr = (*dev)->SetConfiguration(dev, target_cfg);
        printf("SetConfiguration(%u) -> 0x%08x (%s)\n",
               target_cfg, (unsigned int)kr, ioreturn_name(kr));
        if (di) {
            snprintf(di->config_result, sizeof(di->config_result),
                     "SetConfiguration(%u) -> 0x%08x (%s)", target_cfg, (unsigned int)kr, ioreturn_name(kr));
            if (kr == kIOReturnSuccess) {
                di->has_final_config = true;
                di->final_config = target_cfg;
            }
        }
        if (kr != kIOReturnSuccess) {
            fprintf(stderr, "Error: SetConfiguration fallo.\n");
            snprintf(finish_reason, sizeof(finish_reason), "Error en SetConfiguration(%u) (0x%08x: %s)",
                     target_cfg, (unsigned int)kr, ioreturn_name(kr));
            goto cleanup;
        }
        /* Breve pausa para que IOKit publique las IOUSBHostInterface */
        usleep(100000);
    }

    /* 3. Iterar interfaces y elegir la mejor interfaz GIP / vendor-specific */
    IOUSBFindInterfaceRequest req;
    req.bInterfaceClass = kIOUSBFindInterfaceDontCare;
    req.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
    req.bInterfaceProtocol = kIOUSBFindInterfaceDontCare;
    req.bAlternateSetting = kIOUSBFindInterfaceDontCare;

    io_iterator_t intf_iter = IO_OBJECT_NULL;
    kr = (*dev)->CreateInterfaceIterator(dev, &req, &intf_iter);
    if (kr != kIOReturnSuccess) {
        fprintf(stderr, "Error: CreateInterfaceIterator fallo: 0x%08x (%s)\n",
                (unsigned int)kr, ioreturn_name(kr));
        snprintf(finish_reason, sizeof(finish_reason), "Error en CreateInterfaceIterator (0x%08x: %s)",
                 (unsigned int)kr, ioreturn_name(kr));
        goto cleanup;
    }

    printf("Buscando interfaces USB...\n");
    int best_score = -1;
    char best_open_result[128] = "No se encontro interfaz compatible";
    io_service_t intf_service = IO_OBJECT_NULL;

    while ((intf_service = IOIteratorNext(intf_iter)) != IO_OBJECT_NULL) {
        IOUSBInterfaceInterface300 **cand = NULL;
        IOReturn ikr = create_usb_interface_interface(intf_service, &cand);
        IOObjectRelease(intf_service);

        if (ikr != kIOReturnSuccess || !cand) {
            printf("  [warn] Interfaz omitida (create_usb_interface_interface=0x%08x %s)\n",
                   (unsigned int)ikr, ioreturn_name(ikr));
            continue;
        }

        UInt8 inum = 0, icls = 0, isub = 0, ipro = 0;
        (*cand)->GetInterfaceNumber(cand, &inum);
        (*cand)->GetInterfaceClass(cand, &icls);
        (*cand)->GetInterfaceSubClass(cand, &isub);
        (*cand)->GetInterfaceProtocol(cand, &ipro);

        printf("  Interfaz #%u: class=0x%02x subclass=0x%02x protocol=0x%02x\n",
               inum, icls, isub, ipro);

        int score = 0;
        if (icls == GIP_CLASS && isub == GIP_SUBCLASS && ipro == GIP_PROTOCOL) {
            score = 100;
        } else if (icls == GIP_CLASS) {
            score = 50;
        } else {
            (*cand)->Release(cand);
            continue;
        }

        char label[64];
        char open_summary[128];
        snprintf(label, sizeof(label), "Interfaz #%u", inum);
        IOReturn open_kr = open_interface_with_seize(cand, opts->force_seize, label,
                                                     open_summary, sizeof(open_summary));
        if (open_kr != kIOReturnSuccess) {
            snprintf(best_open_result, sizeof(best_open_result), "%s: %s", label, open_summary);
            (*cand)->Release(cand);
            continue;
        }

        uint8_t cand_in = 0, cand_out = 0;
        uint16_t cand_in_max = 64;
        inspect_and_find_pipes(cand, false, &cand_in, &cand_in_max, &cand_out);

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
            snprintf(best_open_result, sizeof(best_open_result), "%s", open_summary);
        } else {
            (*cand)->USBInterfaceClose(cand);
            (*cand)->Release(cand);
        }
    }
    IOObjectRelease(intf_iter);

    if (!selected_intf || !intf_open) {
        fprintf(stderr,
                "Error: No se pudo abrir ninguna interfaz GIP (0xFF/0x47/0xD0) ni vendor-specific (0xFF) con pipe Interrupt IN.\n");
        if (di) {
            snprintf(di->intf_open_result, sizeof(di->intf_open_result), "%s", best_open_result);
        }
        snprintf(finish_reason, sizeof(finish_reason), "Error: no se pudo abrir interfaz GIP/vendor-specific con Interrupt IN");
        goto cleanup;
    }

    UInt8 sel_num = 0, sel_cls = 0, sel_sub = 0, sel_pro = 0;
    (*selected_intf)->GetInterfaceNumber(selected_intf, &sel_num);
    (*selected_intf)->GetInterfaceClass(selected_intf, &sel_cls);
    (*selected_intf)->GetInterfaceSubClass(selected_intf, &sel_sub);
    (*selected_intf)->GetInterfaceProtocol(selected_intf, &sel_pro);

    printf("Interfaz seleccionada: #%u (class=0x%02x subclass=0x%02x protocol=0x%02x)\n",
           sel_num, sel_cls, sel_sub, sel_pro);

    /* 4. Listar pipes de la interfaz abierta */
    inspect_and_find_pipes(selected_intf, true, &in_pipe, &in_max_pkt, &out_pipe);
    printf("Pipes identificados: Interrupt IN pipeRef=%u (maxPacketSize=%u), Interrupt OUT pipeRef=%u\n",
           in_pipe, in_max_pkt, out_pipe);

    if (di) {
        di->intf_selected = true;
        di->intf_num = sel_num;
        di->intf_class = sel_cls;
        di->intf_subclass = sel_sub;
        di->intf_protocol = sel_pro;
        snprintf(di->intf_open_result, sizeof(di->intf_open_result), "%s", best_open_result);
        di->in_pipe = in_pipe;
        di->in_max_pkt = in_max_pkt;
        di->out_pipe = out_pipe;
    }

    if (in_pipe == 0) {
        fprintf(stderr, "Error: La interfaz seleccionada no tiene pipe Interrupt IN.\n");
        snprintf(finish_reason, sizeof(finish_reason), "Error: interfaz seleccionada sin pipe Interrupt IN");
        goto cleanup;
    }

    /* 5. Enviar paquete GIP de encendido si se solicito --init-gip */
    if (di) {
        di->init_gip_requested = opts->init_gip;
    }
    if (opts->init_gip) {
        if (di) {
            snprintf(di->init_gip_seq, sizeof(di->init_gip_seq), "05 20 00 01 00");
        }
        if (out_pipe == 0) {
            fprintf(stderr, "Advertencia: --init-gip solicitado, pero no hay pipe Interrupt OUT en esta interfaz.\n");
            if (di) {
                snprintf(di->init_gip_result, sizeof(di->init_gip_result), "Omitido (sin pipe Interrupt OUT)");
            }
        } else {
            uint8_t gip_power_on[5] = { 0x05, 0x20, 0x00, 0x01, 0x00 };
            printf("Enviando paquete GIP de encendido (");
            print_hex_bytes(gip_power_on, sizeof(gip_power_on));
            printf(") por pipeRef=%u...\n", out_pipe);

            kr = (*selected_intf)->WritePipe(selected_intf, out_pipe, gip_power_on, sizeof(gip_power_on));
            printf("WritePipe (init-gip) -> 0x%08x (%s)\n", (unsigned int)kr, ioreturn_name(kr));
            if (di) {
                snprintf(di->init_gip_result, sizeof(di->init_gip_result),
                         "WritePipe -> 0x%08x (%s)", (unsigned int)kr, ioreturn_name(kr));
            }
            if (kr == kIOUSBPipeStalled) {
                (*selected_intf)->ClearPipeStallBothEnds(selected_intf, out_pipe);
            }
        }
    }

    /* 6. Bucle de lectura del pipe Interrupt IN */
    uint32_t read_size = (in_max_pkt > 0 && in_max_pkt <= MAX_PACKET_SIZE) ? in_max_pkt : 64;
    if (read_size < 64) {
        read_size = 64;
    }

    uint8_t buf[MAX_PACKET_SIZE];

    printf("\nEscuchando paquetes en Interrupt IN (pipeRef=%u, timeout=%dms, duracion=%s",
           in_pipe, READ_TIMEOUT_MS, opts->duration_sec > 0 ? "" : "ilimitada");
    if (opts->duration_sec > 0) {
        printf("%ds", opts->duration_sec);
    }
    printf(", Ctrl+C para salir)...\n");
    fflush(stdout);

    start_time = monotonic_seconds();
    monitoring_started = true;
    if (di) {
        snprintf(di->read_mode, sizeof(di->read_mode), "ReadPipeTO");
    }
    bool loop_error = false;
    bool use_async_fallback = false;
    bool async_pending = false;
    async_read_state_t async_state;
    memset(&async_state, 0, sizeof(async_state));

    while (!g_stop_requested) {
        double now = monotonic_seconds();
        double elapsed = now - start_time;
        if (opts->duration_sec > 0 && elapsed >= (double)opts->duration_sec) {
            break;
        }

        if (!use_async_fallback) {
            UInt32 num_bytes = read_size;
            memset(buf, 0, read_size);
            kr = (*selected_intf)->ReadPipeTO(
                selected_intf, in_pipe, buf, &num_bytes, READ_TIMEOUT_MS, READ_TIMEOUT_MS
            );

            if (kr == kIOReturnSuccess) {
                gip_report_handle_packet(report, buf, num_bytes, monotonic_seconds() - start_time, opts->show_all);
            } else if (kr == kIOUSBTransactionTimeout || kr == kIOReturnTimeout || kr == kIOReturnAborted) {
                continue;
            } else if (kr == kIOReturnBadArgument) {
                /*
                 * En macOS IOKit, ReadPipeTO sobre un pipe Interrupt puede devolver
                 * kIOReturnBadArgument (0xe00002c2). Cambiamos automaticamente a
                 * ReadPipeAsync + CFRunLoopRunInMode(0.25s) para mantener timeout y Ctrl+C.
                 */
                printf("[info] ReadPipeTO devolvio kIOReturnBadArgument (0x%08x) en pipe Interrupt; "
                       "usando ReadPipeAsync con timeout de %dms.\n",
                       (unsigned int)kr, READ_TIMEOUT_MS);
                fflush(stdout);

                IOReturn src_kr = (*selected_intf)->CreateInterfaceAsyncEventSource(selected_intf, &async_source);
                if (src_kr != kIOReturnSuccess || !async_source) {
                    fprintf(stderr, "Error: CreateInterfaceAsyncEventSource fallo: 0x%08x (%s)\n",
                            (unsigned int)src_kr, ioreturn_name(src_kr));
                    snprintf(finish_reason, sizeof(finish_reason),
                             "Error en CreateInterfaceAsyncEventSource (0x%08x: %s)",
                             (unsigned int)src_kr, ioreturn_name(src_kr));
                    goto cleanup;
                }
                CFRunLoopAddSource(CFRunLoopGetCurrent(), async_source, kCFRunLoopDefaultMode);
                use_async_fallback = true;
                if (di) {
                    snprintf(di->read_mode, sizeof(di->read_mode), "ReadPipeAsync");
                }
            } else if (kr == kIOUSBPipeStalled) {
                fprintf(stderr, "[warn] Pipe Interrupt IN stalled (0x%08x); limpiando stall...\n",
                        (unsigned int)kr);
                (*selected_intf)->ClearPipeStallBothEnds(selected_intf, in_pipe);
            } else if (kr == kIOReturnNoDevice || kr == kIOReturnNotResponding) {
                fprintf(stderr, "[error] Dispositivo desconectado o sin respuesta: 0x%08x (%s)\n",
                        (unsigned int)kr, ioreturn_name(kr));
                snprintf(finish_reason, sizeof(finish_reason), "Dispositivo desconectado o sin respuesta (0x%08x: %s)",
                         (unsigned int)kr, ioreturn_name(kr));
                loop_error = true;
                break;
            } else {
                fprintf(stderr, "[error] ReadPipeTO fallo: 0x%08x (%s)\n",
                        (unsigned int)kr, ioreturn_name(kr));
                snprintf(finish_reason, sizeof(finish_reason), "Error en ReadPipeTO (0x%08x: %s)",
                         (unsigned int)kr, ioreturn_name(kr));
                loop_error = true;
                break;
            }
        } else {
            if (!async_pending) {
                memset(&async_state, 0, sizeof(async_state));
                memset(buf, 0, read_size);
                kr = (*selected_intf)->ReadPipeAsync(
                    selected_intf, in_pipe, buf, read_size, async_read_callback, &async_state
                );
                if (kr != kIOReturnSuccess) {
                    if (kr == kIOUSBPipeStalled) {
                        fprintf(stderr, "[warn] Pipe Interrupt IN stalled (0x%08x); limpiando stall...\n",
                                (unsigned int)kr);
                        (*selected_intf)->ClearPipeStallBothEnds(selected_intf, in_pipe);
                        continue;
                    }
                    fprintf(stderr, "[error] ReadPipeAsync fallo: 0x%08x (%s)\n",
                            (unsigned int)kr, ioreturn_name(kr));
                    snprintf(finish_reason, sizeof(finish_reason), "Error en ReadPipeAsync (0x%08x: %s)",
                             (unsigned int)kr, ioreturn_name(kr));
                    loop_error = true;
                    break;
                }
                async_pending = true;
            }

            CFRunLoopRunInMode(kCFRunLoopDefaultMode, (double)READ_TIMEOUT_MS / 1000.0, true);

            if (async_state.completed) {
                async_pending = false;
                if (async_state.result == kIOReturnSuccess) {
                    gip_report_handle_packet(
                        report, buf, async_state.bytes_read, monotonic_seconds() - start_time, opts->show_all
                    );
                } else if (async_state.result == kIOReturnAborted) {
                    if (g_stop_requested) break;
                } else if (async_state.result == kIOUSBPipeStalled) {
                    fprintf(stderr, "[warn] Pipe Interrupt IN stalled (0x%08x); limpiando stall...\n",
                            (unsigned int)async_state.result);
                    (*selected_intf)->ClearPipeStallBothEnds(selected_intf, in_pipe);
                } else if (async_state.result == kIOReturnNoDevice ||
                           async_state.result == kIOReturnNotResponding) {
                    fprintf(stderr, "[error] Dispositivo desconectado o sin respuesta: 0x%08x (%s)\n",
                            (unsigned int)async_state.result, ioreturn_name(async_state.result));
                    snprintf(finish_reason, sizeof(finish_reason), "Dispositivo desconectado o sin respuesta (0x%08x: %s)",
                             (unsigned int)async_state.result, ioreturn_name(async_state.result));
                    loop_error = true;
                    break;
                } else {
                    fprintf(stderr, "[error] ReadPipeAsync callback fallo: 0x%08x (%s)\n",
                            (unsigned int)async_state.result, ioreturn_name(async_state.result));
                    snprintf(finish_reason, sizeof(finish_reason), "Error en ReadPipeAsync callback (0x%08x: %s)",
                             (unsigned int)async_state.result, ioreturn_name(async_state.result));
                    loop_error = true;
                    break;
                }
            }
        }
    }

    gip_report_flush_omitted(report);
    if (!loop_error) {
        snprintf(finish_reason, sizeof(finish_reason), "%s",
                 g_stop_requested ? "Interrumpido por senal (SIGINT/SIGTERM)" : "Duracion completada");
    }
    printf("\nMonitoreo finalizado (%s). Paquetes recibidos: %llu (cambios: %llu) en %.2fs.\n",
           finish_reason,
           (unsigned long long)gip_report_total_packets(report),
           (unsigned long long)gip_report_total_changes(report),
           monotonic_seconds() - start_time);

    exit_code = loop_error ? 1 : 0;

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
                async_source = NULL;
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

    if (report) {
        double elapsed = monitoring_started ? (monotonic_seconds() - start_time) : 0.0;
        gip_report_set_result(report, elapsed, finish_reason);
        if (opts->enable_report) {
            char primary_path[512];
            char secondary_path[512];
            if (gip_report_write(report, primary_path, sizeof(primary_path),
                                 secondary_path, sizeof(secondary_path))) {
                if (secondary_path[0] != '\0') {
                    printf("Informe guardado en: %s (y %s)\n", primary_path, secondary_path);
                } else {
                    printf("Informe guardado en: %s\n", primary_path);
                }
            }
        }
        gip_report_destroy(report);
    }

    return exit_code;
}

static void print_usage(const char *prog) {
    printf("Uso:\n");
    printf("  %s --list\n", prog);
    printf("  %s --monitor [--vid 0xXXXX] [--pid 0xXXXX] [--init-gip] [--duration <seg>] [--seize] [--show-all] [--report <ruta> | --no-report]\n", prog);
    printf("\nOpciones:\n");
    printf("  --list             Enumera todos los dispositivos USB y sus interfaces/endpoints (por defecto).\n");
    printf("  --monitor          Abre el control objetivo y lee paquetes del pipe Interrupt IN.\n");
    printf("  --vid <valor>      Filtra por idVendor (ej. 0x20d6).\n");
    printf("  --pid <valor>      Filtra por idProduct (ej. 0x400b).\n");
    printf("  --init-gip         Envia paquete GIP de encendido (05 20 00 01 00) por Interrupt OUT.\n");
    printf("  --duration <seg>   Duracion maxima en segundos (por defecto %d; 0 = sin limite).\n",
           DEFAULT_MONITOR_DURATION_SEC);
    printf("  --seize            Usa USBDeviceOpenSeize / USBInterfaceOpenSeize directamente.\n");
    printf("  --show-all         Muestra tambien paquetes consecutivos sin cambio de estado.\n");
    printf("  --report <ruta>    Guarda el informe Markdown en la ruta indicada (por defecto reports/run-*.md y reports/latest.md).\n");
    printf("  --no-report        Desactiva la generacion automatica del informe Markdown.\n");
    printf("  -h, --help         Muestra esta ayuda.\n");
}

static bool parse_u16_arg(const char *str, uint16_t *out) {
    if (!str || !*str) return false;
    char *end = NULL;
    unsigned long val = strtoul(str, &end, 0);
    if (!end || *end != '\0' || val > 0xFFFF) return false;
    *out = (uint16_t)val;
    return true;
}

int main(int argc, char **argv) {
    bool mode_list = false;
    bool mode_monitor = false;

    monitor_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.duration_sec = DEFAULT_MONITOR_DURATION_SEC;
    opts.enable_report = true;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list") == 0) {
            mode_list = true;
        } else if (strcmp(argv[i], "--monitor") == 0) {
            mode_monitor = true;
        } else if (strcmp(argv[i], "--init-gip") == 0) {
            opts.init_gip = true;
        } else if (strcmp(argv[i], "--seize") == 0) {
            opts.force_seize = true;
        } else if (strcmp(argv[i], "--show-all") == 0) {
            opts.show_all = true;
        } else if (strcmp(argv[i], "--no-report") == 0) {
            opts.enable_report = false;
        } else if (strcmp(argv[i], "--report") == 0) {
            if (i + 1 >= argc || argv[i + 1][0] == '\0') {
                fprintf(stderr, "Error: --report requiere una ruta de archivo.\n");
                return 2;
            }
            opts.report_path = argv[++i];
            opts.enable_report = true;
        } else if (strcmp(argv[i], "--vid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.vid)) {
                fprintf(stderr, "Error: --vid requiere un valor valido de 16 bits (ej. 0x20d6).\n");
                return 2;
            }
            opts.has_vid = true;
        } else if (strcmp(argv[i], "--pid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.pid)) {
                fprintf(stderr, "Error: --pid requiere un valor valido de 16 bits (ej. 0x400b).\n");
                return 2;
            }
            opts.has_pid = true;
        } else if (strcmp(argv[i], "--duration") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --duration requiere un numero entero de segundos.\n");
                return 2;
            }
            char *end = NULL;
            long dur = strtol(argv[++i], &end, 10);
            if (!end || *end != '\0' || dur < 0 || dur > 86400) {
                fprintf(stderr, "Error: --duration invalido (use 0..86400).\n");
                return 2;
            }
            opts.duration_sec = (int)dur;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Error: argumento desconocido '%s'\n\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    if (mode_list && mode_monitor) {
        fprintf(stderr, "Error: --list y --monitor son mutuamente excluyentes.\n");
        return 2;
    }

    if (mode_monitor) {
        return run_monitor_mode(&opts);
    }

    /* Por defecto --list */
    return run_list_mode();
}
