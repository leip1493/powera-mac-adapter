#import "bridge_proto.h"
#import "cg_mapper.h"
#import "gip_usb.h"
#import "keymap_profile.h"
#import "macos_focus.h"
#import "tester_window.h"
#import "ws_server.h"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <xpc/xpc.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define LOCK_FILE_PATH          "/tmp/powera-mac-adapter.lock"
#define HEARTBEAT_INTERVAL_MS   2000
#define DISCONNECT_DEBOUNCE_MS  300
#define LAUNCHD_WAIT_TIMEOUT_MS 10000
#define WORKER_POLL_TIMEOUT_MS  8

#define PREF_PROFILE_KEY        @"selected_profile"
#define PREF_AUTO_SWITCH_KEY    @"auto_switch"
#define PREF_SHARE_GUIDE_KEY    @"share_as_guide"
#define PREF_EXIT_DISCONN_KEY   @"exit_on_disconnect"
#define PREF_LANGUAGE_KEY       @"ui_language"

static BOOL powera_resolve_is_spanish(NSString *pref) {
    if ([pref isEqualToString:@"es"]) return YES;
    if ([pref isEqualToString:@"en"]) return NO;
    NSString *first = [[NSLocale preferredLanguages] firstObject];
    return first && [[first lowercaseString] hasPrefix:@"es"];
}

static NSString *powera_loc(BOOL isEs, NSString *en, NSString *es) {
    return isEs ? es : en;
}

static int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void print_usage(const char *prog) {
    printf("Uso: %s [opciones]\n\n", prog);
    printf("App nativa de barra de menu para PowerA MacAdapter (un solo dueno USB).\n\n");
    printf("Opciones:\n");
    printf("  --launchd              Consume eventos XPC de launchd (IOUSBHostDevice matching).\n");
    printf("  --exit-on-disconnect   Cierra la app automaticamente al desconectar el USB.\n");
    printf("  --port <num>           Puerto WebSocket en 127.0.0.1 (por defecto %u).\n", WS_DEFAULT_PORT);
    printf("  --profile <nombre>     Perfil inicial (desktop-media.json, fps-wasd.json, platformer-arrows.json, none).\n");
    printf("  --verbose              Logs detallados en stdout.\n");
    printf("  -h, --help             Muestra esta ayuda.\n");
}

static bool parse_u16_arg(const char *str, uint16_t *out) {
    if (!str || !*str) return false;
    char *end = NULL;
    unsigned long val = strtoul(str, &end, 0);
    if (!end || *end != '\0' || val > 0xFFFFul) return false;
    *out = (uint16_t)val;
    return true;
}

typedef struct {
    bool launchd_mode;
    bool exit_on_disconnect;
    bool has_exit_flag;
    uint16_t port;
    const char *profile_override;
    bool verbose;
} menubar_cli_opts_t;

typedef struct {
    pthread_mutex_t lock;
    bool stop_requested;
    bool verbose;
    uint16_t port;
    bool launchd_mode;
    bool exit_on_disconnect;
    bool share_as_guide;
    bridge_keys_mode_t keys_mode;
    bool profile_enabled;
    bool profile_dirty;
    keymap_profile_t pending_profile;
    char profile_display_name[64];

    bool front_is_browser;
    char front_app_name[128];

    /* Snapshot for UI menu */
    bool connected;
    char device_name[256];
    uint16_t vid;
    uint16_t pid;
    int ws_clients;
    bool keys_active;
    bool tester_open;

    ws_server_t *ws;
    gip_usb_t *usb;
    gip_gamepad_state_t usb_state;
    bool state_dirty;
    bool was_connected;
} app_shared_t;

static void on_usb_state(const gip_gamepad_state_t *snap, void *user_data) {
    app_shared_t *sh = (app_shared_t *)user_data;
    if (!sh || !snap) return;

    bool log_conn = false;
    bool log_disc = false;

    pthread_mutex_lock(&sh->lock);
    sh->usb_state = *snap;
    sh->state_dirty = true;
    sh->connected = snap->connected;
    if (snap->connected) {
        snprintf(sh->device_name, sizeof(sh->device_name), "%s", snap->device_name);
        sh->vid = snap->vid;
        sh->pid = snap->pid;
        if (!sh->was_connected) {
            sh->was_connected = true;
            log_conn = true;
        }
    } else if (sh->was_connected) {
        sh->was_connected = false;
        log_disc = true;
    }
    ws_server_t *ws = sh->ws;
    pthread_mutex_unlock(&sh->lock);

    if (log_conn) {
        printf("[usb] Control conectado: %s (0x%04x:0x%04x)\n",
               snap->device_name, snap->vid, snap->pid);
        fflush(stdout);
    } else if (log_disc) {
        printf("[usb] Control desconectado.\n");
        fflush(stdout);
    }

    if (ws) {
        ws_server_wake(ws);
    }
}

static void on_ws_connect(ws_server_t *srv, int client_id, void *user_data) {
    app_shared_t *sh = (app_shared_t *)user_data;
    gip_gamepad_state_t snap;

    pthread_mutex_lock(&sh->lock);
    snap = sh->usb_state;
    sh->ws_clients = ws_server_client_count(srv);
    pthread_mutex_unlock(&sh->lock);

    char json[1024];
    size_t len = bridge_format_state_json(&snap, json, sizeof(json));
    if (len > 0) {
        (void)ws_server_send_text(srv, client_id, json, len);
    }

    if (sh->verbose) {
        printf("[ws] Cliente #%d conectado\n", client_id);
        fflush(stdout);
    }
}

static void on_ws_disconnect(ws_server_t *srv, int client_id, void *user_data) {
    app_shared_t *sh = (app_shared_t *)user_data;
    pthread_mutex_lock(&sh->lock);
    sh->ws_clients = ws_server_client_count(srv);
    pthread_mutex_unlock(&sh->lock);

    if (sh->verbose) {
        printf("[ws] Cliente #%d desconectado\n", client_id);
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
    (void)client_id;
    (void)len;
    app_shared_t *sh = (app_shared_t *)user_data;

    uint8_t left = 0, right = 0, dur_10ms = 0;
    if (!bridge_parse_rumble_message(msg, &left, &right, &dur_10ms)) {
        return;
    }

    pthread_mutex_lock(&sh->lock);
    gip_usb_t *usb = sh->usb;
    pthread_mutex_unlock(&sh->lock);

    if (usb) {
        gip_usb_request_rumble(usb, left, right, dur_10ms);
    }
}

static void *worker_thread_main(void *arg) {
    app_shared_t *sh = (app_shared_t *)arg;

    ws_server_config_t ws_cfg;
    memset(&ws_cfg, 0, sizeof(ws_cfg));
    ws_cfg.port = sh->port;
    ws_cfg.on_connect = on_ws_connect;
    ws_cfg.on_disconnect = on_ws_disconnect;
    ws_cfg.on_message = on_ws_message;
    ws_cfg.user_data = sh;

    ws_server_t *ws = ws_server_create(&ws_cfg);
    if (!ws) {
        fprintf(stderr, "[menubar] Error abriendo WebSocket en 127.0.0.1:%u (%s)\n",
                sh->port, strerror(errno));
        dispatch_async(dispatch_get_main_queue(), ^{
            [NSApp terminate:nil];
        });
        return NULL;
    }

    pthread_mutex_lock(&sh->lock);
    sh->ws = ws;
    bool share_as_guide = sh->share_as_guide;
    pthread_mutex_unlock(&sh->lock);

    cg_macos_emitter_t *mac_em = cg_macos_emitter_create();
    cg_emitter_t emitter = cg_macos_emitter_as_emitter(mac_em);
    cg_mapper_t mapper;
    memset(&mapper, 0, sizeof(mapper));

    gip_usb_opts_t usb_opts;
    memset(&usb_opts, 0, sizeof(usb_opts));
    usb_opts.deadzone = 0.10;
    usb_opts.invert_y = true;
    usb_opts.share_as_guide = share_as_guide;
    usb_opts.verbose = sh->verbose;

    gip_usb_t *usb = gip_usb_start(&usb_opts, on_usb_state, sh);
    if (!usb) {
        fprintf(stderr, "[menubar] Error iniciando lector USB GIP.\n");
        ws_server_destroy(ws);
        cg_macos_emitter_destroy(mac_em);
        dispatch_async(dispatch_get_main_queue(), ^{
            [NSApp terminate:nil];
        });
        return NULL;
    }

    pthread_mutex_lock(&sh->lock);
    sh->usb = usb;
    pthread_mutex_unlock(&sh->lock);

    int64_t start_ms = monotonic_ms();
    int64_t last_broadcast_ms = start_ms;
    int64_t disconnected_since_ms = 0;
    bool had_connected = false;
    bool keys_active = false;
    bool mapper_ready = false;
    char json_buf[1024];

    printf("[menubar] Iniciado en ws://127.0.0.1:%u\n", ws_server_port(ws));
    fflush(stdout);

    while (true) {
        pthread_mutex_lock(&sh->lock);
        bool stop = sh->stop_requested;
        if (sh->profile_dirty) {
            sh->profile_dirty = false;
            if (mapper_ready) {
                cg_mapper_release_all(&mapper);
            }
            if (sh->profile_enabled) {
                cg_mapper_init(&mapper, &sh->pending_profile, &emitter);
                mapper_ready = true;
            } else {
                mapper_ready = false;
            }
            keys_active = false;
        }
        bool profile_enabled = sh->profile_enabled;
        bridge_keys_mode_t keys_mode = sh->keys_mode;
        bool front_is_browser = sh->front_is_browser;
        bool tester_open = sh->tester_open;
        bool exit_on_disc = sh->exit_on_disconnect;
        bool launchd_mode = sh->launchd_mode;
        gip_gamepad_state_t snap = sh->usb_state;
        bool dirty = sh->state_dirty;
        if (dirty) {
            sh->state_dirty = false;
        }
        pthread_mutex_unlock(&sh->lock);

        if (stop) {
            break;
        }

        int rc = ws_server_poll(ws, WORKER_POLL_TIMEOUT_MS);
        if (rc < 0) {
            break;
        }

        int64_t now = monotonic_ms();
        int ws_clients = ws_server_client_count(ws);

        pthread_mutex_lock(&sh->lock);
        sh->ws_clients = ws_clients;
        pthread_mutex_unlock(&sh->lock);

        if (dirty || (now - last_broadcast_ms >= HEARTBEAT_INTERVAL_MS && ws_clients > 0)) {
            size_t len = bridge_format_state_json(&snap, json_buf, sizeof(json_buf));
            if (len > 0 && ws_clients > 0) {
                (void)ws_server_broadcast_text(ws, json_buf, len);
            }
            last_broadcast_ms = now;
        }

        bool want_keys = !tester_open && profile_enabled && mapper_ready &&
                         bridge_should_run_keys(keys_mode, ws_clients, front_is_browser);
        if (want_keys != keys_active) {
            if (!want_keys && keys_active && mapper_ready) {
                cg_mapper_release_all(&mapper);
            }
            keys_active = want_keys;
            pthread_mutex_lock(&sh->lock);
            sh->keys_active = keys_active;
            pthread_mutex_unlock(&sh->lock);
        }

        if (keys_active && mapper_ready) {
            cg_mapper_tick(&mapper, &snap);
        }

        /* Auto-exit when controller disconnects or never appears under launchd */
        if (snap.connected) {
            had_connected = true;
            disconnected_since_ms = 0;
        } else if (exit_on_disc) {
            if (had_connected) {
                if (disconnected_since_ms == 0) {
                    disconnected_since_ms = now;
                } else if (now - disconnected_since_ms >= DISCONNECT_DEBOUNCE_MS) {
                    printf("[menubar] Control desconectado -> cerrando automaticamente.\n");
                    fflush(stdout);
                    dispatch_async(dispatch_get_main_queue(), ^{
                        [NSApp terminate:nil];
                    });
                    break;
                }
            } else if (launchd_mode && (now - start_ms >= LAUNCHD_WAIT_TIMEOUT_MS)) {
                printf("[menubar] Sin control detectado tras %d ms -> cerrando.\n",
                       LAUNCHD_WAIT_TIMEOUT_MS);
                fflush(stdout);
                dispatch_async(dispatch_get_main_queue(), ^{
                    [NSApp terminate:nil];
                });
                break;
            }
        }
    }

    if (mapper_ready) {
        cg_mapper_release_all(&mapper);
    }

    pthread_mutex_lock(&sh->lock);
    sh->usb = NULL;
    sh->ws = NULL;
    sh->keys_active = false;
    pthread_mutex_unlock(&sh->lock);

    gip_usb_stop(usb);
    ws_server_destroy(ws);
    cg_macos_emitter_destroy(mac_em);
    return NULL;
}

@interface PowerAMenuDelegate : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSMenu *menu;
@property (nonatomic, strong) NSTimer *tooltipTimer;
@property (nonatomic, strong) PowerATesterWindowController *testerController;
@property (nonatomic, strong) dispatch_source_t sigIntSource;
@property (nonatomic, strong) dispatch_source_t sigTermSource;
@property (nonatomic, copy) NSString *selectedProfile;
@property (nonatomic, copy) NSString *languagePref;
@property (nonatomic, assign) BOOL autoSwitch;
@property (nonatomic, assign) BOOL shareAsGuide;
@property (nonatomic, assign) BOOL exitOnDisconnect;
@property (nonatomic, assign) app_shared_t *shared;
@property (nonatomic, assign) pthread_t workerThread;
@property (nonatomic, assign) BOOL workerStarted;
@property (nonatomic, assign) int lockFd;
- (instancetype)initWithOptions:(const menubar_cli_opts_t *)opts lockFd:(int)lockFd;
@end

@implementation PowerAMenuDelegate {
    menubar_cli_opts_t _opts;
    app_shared_t _sharedStorage;
}

- (instancetype)initWithOptions:(const menubar_cli_opts_t *)opts lockFd:(int)lockFd {
    self = [super init];
    if (self) {
        _opts = *opts;
        memset(&_sharedStorage, 0, sizeof(_sharedStorage));
        pthread_mutex_init(&_sharedStorage.lock, NULL);
        _shared = &_sharedStorage;
        _lockFd = lockFd;
    }
    return self;
}

- (NSString *)resolveProfilePath:(NSString *)fileName {
    if (!fileName || fileName.length == 0 || [fileName isEqualToString:@"none"]) {
        return nil;
    }
    NSString *resPath = [[NSBundle mainBundle] resourcePath];
    if (resPath) {
        NSString *bundled = [[resPath stringByAppendingPathComponent:@"profiles"]
                             stringByAppendingPathComponent:fileName];
        if ([[NSFileManager defaultManager] isReadableFileAtPath:bundled]) {
            return bundled;
        }
    }
    NSString *local = [@"profiles" stringByAppendingPathComponent:fileName];
    if ([[NSFileManager defaultManager] isReadableFileAtPath:local]) {
        return local;
    }
    if ([[NSFileManager defaultManager] isReadableFileAtPath:fileName]) {
        return fileName;
    }
    return nil;
}

- (void)applyProfileSelection:(NSString *)profileKey persist:(BOOL)persist {
    self.selectedProfile = profileKey;
    if (persist) {
        NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
        [defaults setObject:profileKey forKey:PREF_PROFILE_KEY];
        [defaults synchronize];
    }

    pthread_mutex_lock(&self.shared->lock);
    if ([profileKey isEqualToString:@"none"]) {
        self.shared->profile_enabled = false;
        self.shared->profile_dirty = true;
        snprintf(self.shared->profile_display_name, sizeof(self.shared->profile_display_name),
                 "Solo WebSocket");
    } else {
        NSString *path = [self resolveProfilePath:profileKey];
        keymap_profile_t p;
        char err[256];
        if (path && keymap_profile_load_file(path.UTF8String, &p, err, sizeof(err))) {
            self.shared->pending_profile = p;
            self.shared->profile_enabled = true;
            self.shared->profile_dirty = true;
            snprintf(self.shared->profile_display_name, sizeof(self.shared->profile_display_name),
                     "%s", p.name);
        } else {
            fprintf(stderr, "[menubar] No se pudo cargar perfil '%s'\n", profileKey.UTF8String);
            self.shared->profile_enabled = false;
            self.shared->profile_dirty = true;
            snprintf(self.shared->profile_display_name, sizeof(self.shared->profile_display_name),
                     "Solo WebSocket");
        }
    }
    pthread_mutex_unlock(&self.shared->lock);
}

- (void)updateFrontmostApp:(NSRunningApplication *)app {
    if (!app) {
        app = [[NSWorkspace sharedWorkspace] frontmostApplication];
    }
    const char *bid = app.bundleIdentifier ? app.bundleIdentifier.UTF8String : "";
    const char *name = app.localizedName ? app.localizedName.UTF8String : "";
    bool isBrowser = macos_is_supported_browser(bid, name);

    pthread_mutex_lock(&self.shared->lock);
    self.shared->front_is_browser = isBrowser;
    snprintf(self.shared->front_app_name, sizeof(self.shared->front_app_name), "%s", name ? name : "");
    pthread_mutex_unlock(&self.shared->lock);
}

- (void)handleActiveAppDidChange:(NSNotification *)note {
    NSRunningApplication *app = note.userInfo[NSWorkspaceApplicationKey];
    [self updateFrontmostApp:app];
}

- (void)updateStatusTooltip {
    bool connected = false;
    bool keysActive = false;
    bool profileEnabled = false;
    bool testerOpen = false;
    char devName[256] = "";
    char profName[64] = "";

    pthread_mutex_lock(&self.shared->lock);
    connected = self.shared->connected;
    keysActive = self.shared->keys_active;
    profileEnabled = self.shared->profile_enabled;
    testerOpen = self.shared->tester_open;
    snprintf(devName, sizeof(devName), "%s", self.shared->device_name);
    snprintf(profName, sizeof(profName), "%s", self.shared->profile_display_name);
    pthread_mutex_unlock(&self.shared->lock);

    BOOL isEs = powera_resolve_is_spanish(self.languagePref);
    NSString *modeLabel = testerOpen
        ? powera_loc(isEs, @"Visual Tester (keys paused)", @"Probador visual (teclas pausadas)")
        : (!profileEnabled
            ? powera_loc(isEs, @"WebSocket only", @"Solo WebSocket")
            : (keysActive
                ? [NSString stringWithFormat:powera_loc(isEs, @"Keyboard/Mouse (%s)", @"Teclado/Raton (%s)"), profName]
                : powera_loc(isEs, @"Browser (WebSocket)", @"Navegador (WebSocket)")));
    NSString *tip = connected
        ? [NSString stringWithFormat:@"PowerA MacAdapter — %s\n%@", devName, modeLabel]
        : [NSString stringWithFormat:powera_loc(isEs,
                                                @"PowerA MacAdapter — Waiting for controller...\n%@",
                                                @"PowerA MacAdapter — Esperando control...\n%@"),
                                     modeLabel];
    if (profileEnabled && !cg_is_accessibility_trusted(false)) {
        tip = [tip stringByAppendingString:
               powera_loc(isEs,
                          @"\n⚠️ Accessibility permission required",
                          @"\n⚠️ Falta permiso de Accesibilidad")];
    }
    self.statusItem.button.toolTip = tip;
}

- (void)setupSignalHandlers {
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, SIG_IGN);

    self.sigIntSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGINT, 0,
                                               dispatch_get_main_queue());
    dispatch_source_set_event_handler(self.sigIntSource, ^{
        [NSApp terminate:nil];
    });
    dispatch_resume(self.sigIntSource);

    self.sigTermSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0,
                                                dispatch_get_main_queue());
    dispatch_source_set_event_handler(self.sigTermSource, ^{
        [NSApp terminate:nil];
    });
    dispatch_resume(self.sigTermSource);
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;

    if (_opts.launchd_mode) {
        xpc_set_event_stream_handler("com.apple.iokit.matching",
                                     dispatch_get_main_queue(),
                                     ^(xpc_object_t event) {
                                         (void)event;
                                     });
    }

    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    NSDictionary *regDefaults = @{
        PREF_PROFILE_KEY: @"desktop-media.json",
        PREF_AUTO_SWITCH_KEY: @YES,
        PREF_SHARE_GUIDE_KEY: @YES,
        PREF_EXIT_DISCONN_KEY: @NO,
        PREF_LANGUAGE_KEY: @"auto"
    };
    [defaults registerDefaults:regDefaults];

    NSString *langPref = [defaults stringForKey:PREF_LANGUAGE_KEY];
    if (![langPref isEqualToString:@"en"] && ![langPref isEqualToString:@"es"]) {
        langPref = @"auto";
    }
    self.languagePref = langPref;

    NSString *initialProfile = _opts.profile_override
        ? [NSString stringWithUTF8String:_opts.profile_override]
        : [defaults stringForKey:PREF_PROFILE_KEY];
    if (!initialProfile || initialProfile.length == 0) {
        initialProfile = @"desktop-media.json";
    }

    self.autoSwitch = [defaults boolForKey:PREF_AUTO_SWITCH_KEY];
    self.shareAsGuide = [defaults boolForKey:PREF_SHARE_GUIDE_KEY];
    self.exitOnDisconnect = _opts.has_exit_flag
        ? (_opts.exit_on_disconnect ? YES : NO)
        : [defaults boolForKey:PREF_EXIT_DISCONN_KEY];

    self.shared->verbose = _opts.verbose;
    self.shared->port = _opts.port;
    self.shared->launchd_mode = _opts.launchd_mode;
    self.shared->exit_on_disconnect = self.exitOnDisconnect ? true : false;
    self.shared->share_as_guide = self.shareAsGuide ? true : false;
    self.shared->keys_mode = self.autoSwitch ? KEYS_MODE_AUTO : KEYS_MODE_ALWAYS;

    [self applyProfileSelection:initialProfile persist:NO];
    [self updateFrontmostApp:nil];

    [[[NSWorkspace sharedWorkspace] notificationCenter]
        addObserver:self
           selector:@selector(handleActiveAppDidChange:)
               name:NSWorkspaceDidActivateApplicationNotification
             object:nil];

    self.statusItem = [[NSStatusBar systemStatusBar]
                       statusItemWithLength:NSVariableStatusItemLength];
    NSImage *icon = [NSImage imageWithSystemSymbolName:@"gamecontroller.fill"
                              accessibilityDescription:@"PowerA MacAdapter"];
    if (icon) {
        icon.template = YES;
        self.statusItem.button.image = icon;
    } else {
        self.statusItem.button.title = @"PA";
    }

    self.menu = [[NSMenu alloc] initWithTitle:@"PowerA MacAdapter"];
    self.menu.delegate = self;
    self.statusItem.menu = self.menu;

    [self updateStatusTooltip];
    self.tooltipTimer = [NSTimer scheduledTimerWithTimeInterval:1.5
                                                         target:self
                                                       selector:@selector(updateStatusTooltip)
                                                       userInfo:nil
                                                        repeats:YES];

    [self setupSignalHandlers];

    __weak typeof(self) weakSelf = self;
    self.testerController = [[PowerATesterWindowController alloc]
        initWithStateReader:^(gip_gamepad_state_t *outState) {
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf || !outState) return;
            pthread_mutex_lock(&strongSelf.shared->lock);
            *outState = strongSelf.shared->usb_state;
            pthread_mutex_unlock(&strongSelf.shared->lock);
        }
        rumbleSender:^(uint8_t left, uint8_t right, uint8_t duration10ms) {
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            pthread_mutex_lock(&strongSelf.shared->lock);
            gip_usb_t *usb = strongSelf.shared->usb;
            pthread_mutex_unlock(&strongSelf.shared->lock);
            if (usb) {
                gip_usb_request_rumble(usb, left, right, duration10ms);
            }
        }
        onVisibilityChange:^(BOOL isOpen) {
            __strong typeof(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            pthread_mutex_lock(&strongSelf.shared->lock);
            strongSelf.shared->tester_open = isOpen ? true : false;
            ws_server_t *ws = strongSelf.shared->ws;
            pthread_mutex_unlock(&strongSelf.shared->lock);
            if (ws) {
                ws_server_wake(ws);
            }
            [strongSelf updateStatusTooltip];
        }];

    if (pthread_create(&_workerThread, NULL, worker_thread_main, self.shared) == 0) {
        self.workerStarted = YES;
    } else {
        fprintf(stderr, "[menubar] No se pudo crear hilo worker.\n");
        [NSApp terminate:nil];
    }
}

- (void)menuNeedsUpdate:(NSMenu *)menu {
    [menu removeAllItems];

    bool connected = false;
    bool profileEnabled = false;
    bool keysActive = false;
    bool testerOpen = false;
    int wsClients = 0;
    uint16_t vid = 0, pid = 0;
    char devName[256] = "";
    char profName[64] = "";

    pthread_mutex_lock(&self.shared->lock);
    connected = self.shared->connected;
    profileEnabled = self.shared->profile_enabled;
    keysActive = self.shared->keys_active;
    testerOpen = self.shared->tester_open;
    wsClients = self.shared->ws_clients;
    vid = self.shared->vid;
    pid = self.shared->pid;
    snprintf(devName, sizeof(devName), "%s", self.shared->device_name);
    snprintf(profName, sizeof(profName), "%s", self.shared->profile_display_name);
    pthread_mutex_unlock(&self.shared->lock);

    BOOL isEs = powera_resolve_is_spanish(self.languagePref);

    NSString *title = connected
        ? powera_loc(isEs, @"PowerA MacAdapter — Connected", @"PowerA MacAdapter — Conectado")
        : powera_loc(isEs, @"PowerA MacAdapter — Waiting for controller...",
                     @"PowerA MacAdapter — Esperando control...");
    NSMenuItem *header = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
    header.enabled = NO;
    [menu addItem:header];

    if (connected) {
        NSString *devTitle = [NSString stringWithFormat:@"%s (0x%04x:0x%04x)", devName, vid, pid];
        NSMenuItem *devItem = [[NSMenuItem alloc] initWithTitle:devTitle action:nil keyEquivalent:@""];
        devItem.enabled = NO;
        [menu addItem:devItem];
    }

    NSString *modeTitle = testerOpen
        ? powera_loc(isEs,
                     @"Active mode: Visual Tester (keys paused)",
                     @"Modo activo: Probador visual (teclas pausadas)")
        : (!profileEnabled
            ? powera_loc(isEs, @"Active mode: WebSocket only", @"Modo activo: Solo WebSocket")
            : (keysActive
                ? [NSString stringWithFormat:powera_loc(isEs,
                                                        @"Active mode: Native app (%s)",
                                                        @"Modo activo: App nativa (%s)"),
                                             profName]
                : powera_loc(isEs, @"Active mode: Browser (WebSocket)",
                             @"Modo activo: Navegador (WebSocket)")));
    NSMenuItem *modeItem = [[NSMenuItem alloc] initWithTitle:modeTitle action:nil keyEquivalent:@""];
    modeItem.enabled = NO;
    [menu addItem:modeItem];

    NSString *clientWord = isEs
        ? (wsClients == 1 ? @"cliente" : @"clientes")
        : (wsClients == 1 ? @"client" : @"clients");
    NSString *wsTitle = [NSString stringWithFormat:@"WebSocket: ws://127.0.0.1:%u (%d %@)",
                         _opts.port, wsClients, clientWord];
    NSMenuItem *wsItem = [[NSMenuItem alloc] initWithTitle:wsTitle action:nil keyEquivalent:@""];
    wsItem.enabled = NO;
    [menu addItem:wsItem];

    [menu addItem:[NSMenuItem separatorItem]];

    if (cg_is_accessibility_trusted(false)) {
        NSMenuItem *axOk = [[NSMenuItem alloc]
                            initWithTitle:powera_loc(isEs,
                                                     @"✓ Accessibility: Granted",
                                                     @"✓ Accesibilidad: Autorizada")
                                   action:nil
                            keyEquivalent:@""];
        axOk.enabled = NO;
        [menu addItem:axOk];
    } else {
        NSMenuItem *axWarn = [[NSMenuItem alloc]
                              initWithTitle:powera_loc(isEs,
                                                       @"⚠️ Accessibility required — Open Settings...",
                                                       @"⚠️ Accesibilidad requerida — Abrir Ajustes...")
                                     action:@selector(openAccessibilitySettings:)
                              keyEquivalent:@""];
        axWarn.target = self;
        [menu addItem:axWarn];
    }

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *testerItem = [[NSMenuItem alloc]
                              initWithTitle:powera_loc(isEs,
                                                       @"Controller Tester...",
                                                       @"Probador visual del control...")
                                     action:@selector(openControllerTester:)
                              keyEquivalent:@"t"];
    testerItem.target = self;
    [menu addItem:testerItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *profHeader = [[NSMenuItem alloc]
                              initWithTitle:powera_loc(isEs,
                                                       @"Keyboard/Mouse Profile",
                                                       @"Perfil teclado/ratón")
                                     action:nil
                              keyEquivalent:@""];
    profHeader.enabled = NO;
    [menu addItem:profHeader];

    NSArray<NSDictionary<NSString *, NSString *> *> *profiles = @[
        @{@"label": @"Desktop & Media", @"key": @"desktop-media.json"},
        @{@"label": @"FPS WASD", @"key": @"fps-wasd.json"},
        @{@"label": @"Platformer Arrows", @"key": @"platformer-arrows.json"},
        @{@"label": powera_loc(isEs,
                               @"WebSocket only (no keyboard/mouse)",
                               @"Solo WebSocket (sin teclado/ratón)"),
          @"key": @"none"}
    ];

    for (NSDictionary<NSString *, NSString *> *entry in profiles) {
        NSString *key = entry[@"key"];
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:entry[@"label"]
                                                      action:@selector(selectProfileItem:)
                                               keyEquivalent:@""];
        item.target = self;
        item.representedObject = key;
        item.state = [self.selectedProfile isEqualToString:key]
            ? NSControlStateValueOn
            : NSControlStateValueOff;
        [menu addItem:item];
    }

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *autoItem = [[NSMenuItem alloc]
                            initWithTitle:powera_loc(isEs,
                                                     @"Auto-switch (Browser ↔ macOS)",
                                                     @"Cambio automático (Navegador ↔ macOS)")
                                   action:@selector(toggleAutoSwitch:)
                            keyEquivalent:@""];
    autoItem.target = self;
    autoItem.state = self.autoSwitch ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:autoItem];

    NSMenuItem *shareItem = [[NSMenuItem alloc]
                             initWithTitle:powera_loc(isEs,
                                                      @"Share as Guide button",
                                                      @"Share como botón Guide")
                                    action:@selector(toggleShareAsGuide:)
                             keyEquivalent:@""];
    shareItem.target = self;
    shareItem.state = self.shareAsGuide ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:shareItem];

    NSMenuItem *exitItem = [[NSMenuItem alloc]
                            initWithTitle:powera_loc(isEs,
                                                     @"Quit when USB disconnects",
                                                     @"Salir al desconectar USB")
                                   action:@selector(toggleExitOnDisconnect:)
                            keyEquivalent:@""];
    exitItem.target = self;
    exitItem.state = self.exitOnDisconnect ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:exitItem];

    NSMenu *langMenu = [[NSMenu alloc] initWithTitle:powera_loc(isEs, @"Language", @"Idioma")];
    NSArray<NSDictionary<NSString *, NSString *> *> *langChoices = @[
        @{@"label": powera_loc(isEs, @"Automatic (System)", @"Automático (sistema)"), @"key": @"auto"},
        @{@"label": @"English", @"key": @"en"},
        @{@"label": @"Español", @"key": @"es"}
    ];
    for (NSDictionary<NSString *, NSString *> *entry in langChoices) {
        NSString *key = entry[@"key"];
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:entry[@"label"]
                                                      action:@selector(selectLanguageItem:)
                                               keyEquivalent:@""];
        item.target = self;
        item.representedObject = key;
        item.state = [self.languagePref isEqualToString:key]
            ? NSControlStateValueOn
            : NSControlStateValueOff;
        [langMenu addItem:item];
    }
    NSMenuItem *langParent = [[NSMenuItem alloc]
                              initWithTitle:powera_loc(isEs, @"Language / Idioma", @"Idioma / Language")
                                     action:nil
                              keyEquivalent:@""];
    langParent.submenu = langMenu;
    [menu addItem:langParent];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *quitItem = [[NSMenuItem alloc]
                            initWithTitle:powera_loc(isEs, @"Quit", @"Detener y salir")
                                   action:@selector(terminate:)
                            keyEquivalent:@"q"];
    quitItem.target = NSApp;
    [menu addItem:quitItem];
}

- (void)openAccessibilitySettings:(id)sender {
    (void)sender;
    (void)cg_is_accessibility_trusted(true);
    NSURL *url = [NSURL URLWithString:
                  @"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"];
    if (url) {
        [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

- (void)selectProfileItem:(NSMenuItem *)sender {
    NSString *key = sender.representedObject;
    if (!key) return;
    [self applyProfileSelection:key persist:YES];
    [self updateStatusTooltip];
}

- (void)openControllerTester:(id)sender {
    (void)sender;
    [self.testerController showWithSpanish:powera_resolve_is_spanish(self.languagePref)];
}

- (void)selectLanguageItem:(NSMenuItem *)sender {
    NSString *key = sender.representedObject;
    if (![key isEqualToString:@"en"] && ![key isEqualToString:@"es"]) {
        key = @"auto";
    }
    self.languagePref = key;
    [[NSUserDefaults standardUserDefaults] setObject:key forKey:PREF_LANGUAGE_KEY];
    [self.testerController updateLanguage:powera_resolve_is_spanish(key)];
    [self updateStatusTooltip];
}

- (void)toggleAutoSwitch:(id)sender {
    (void)sender;
    self.autoSwitch = !self.autoSwitch;
    [[NSUserDefaults standardUserDefaults] setBool:self.autoSwitch forKey:PREF_AUTO_SWITCH_KEY];
    pthread_mutex_lock(&self.shared->lock);
    self.shared->keys_mode = self.autoSwitch ? KEYS_MODE_AUTO : KEYS_MODE_ALWAYS;
    pthread_mutex_unlock(&self.shared->lock);
}

- (void)toggleShareAsGuide:(id)sender {
    (void)sender;
    self.shareAsGuide = !self.shareAsGuide;
    [[NSUserDefaults standardUserDefaults] setBool:self.shareAsGuide forKey:PREF_SHARE_GUIDE_KEY];
    pthread_mutex_lock(&self.shared->lock);
    self.shared->share_as_guide = self.shareAsGuide ? true : false;
    pthread_mutex_unlock(&self.shared->lock);
}

- (void)toggleExitOnDisconnect:(id)sender {
    (void)sender;
    self.exitOnDisconnect = !self.exitOnDisconnect;
    [[NSUserDefaults standardUserDefaults] setBool:self.exitOnDisconnect forKey:PREF_EXIT_DISCONN_KEY];
    pthread_mutex_lock(&self.shared->lock);
    self.shared->exit_on_disconnect = self.exitOnDisconnect ? true : false;
    pthread_mutex_unlock(&self.shared->lock);
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    [self.testerController closeIfOpen];
    self.testerController = nil;
    [self.tooltipTimer invalidate];
    self.tooltipTimer = nil;

    [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:self];

    pthread_mutex_lock(&self.shared->lock);
    self.shared->stop_requested = true;
    ws_server_t *ws = self.shared->ws;
    pthread_mutex_unlock(&self.shared->lock);

    if (ws) {
        ws_server_wake(ws);
    }

    if (self.workerStarted) {
        pthread_join(_workerThread, NULL);
        self.workerStarted = NO;
    }

    if (self.lockFd >= 0) {
        close(self.lockFd);
        self.lockFd = -1;
    }

    pthread_mutex_destroy(&self.shared->lock);
}

@end

int main(int argc, const char *argv[]) {
    menubar_cli_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.port = WS_DEFAULT_PORT;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--launchd") == 0) {
            opts.launchd_mode = true;
        } else if (strcmp(argv[i], "--exit-on-disconnect") == 0) {
            opts.exit_on_disconnect = true;
            opts.has_exit_flag = true;
        } else if (strcmp(argv[i], "--port") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.port)) {
                fprintf(stderr, "Error: --port requiere un numero valido (0..65535).\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--profile") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --profile requiere un nombre o ruta.\n");
                return 2;
            }
            opts.profile_override = argv[++i];
        } else if (strcmp(argv[i], "--verbose") == 0) {
            opts.verbose = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Error: opcion desconocida '%s'\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    int lockFd = open(LOCK_FILE_PATH, O_CREAT | O_RDWR, 0600);
    if (lockFd >= 0 && flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
        fprintf(stderr, "[menubar] PowerA MacAdapter ya esta en ejecucion.\n");
        close(lockFd);
        return 0;
    }

    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        PowerAMenuDelegate *delegate = [[PowerAMenuDelegate alloc] initWithOptions:&opts lockFd:lockFd];
        app.delegate = delegate;
        [app run];
    }

    return 0;
}
