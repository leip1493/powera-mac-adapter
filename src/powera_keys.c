/*
 * powera_keys.c - Mapeador nativo USB (IOKit GIP) -> teclado/raton (CGEvent) para macOS.
 *
 * Permite usar controles PowerA / Xbox en apps y juegos nativos de macOS sin desactivar SIP.
 */

#include "cg_mapper.h"
#include "gip_usb.h"
#include "keymap_profile.h"

#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop_requested = 0;

typedef struct {
    const char *profile_path;
    const char *validate_path;
    bool list_profiles;
    bool has_deadzone;
    double deadzone;
    bool has_sensitivity;
    double sensitivity;
    bool has_vid;
    bool has_pid;
    uint16_t vid;
    uint16_t pid;
    bool force_seize;
    bool dry_run;
    bool prompt_accessibility;
    bool verbose;
} keys_opts_t;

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

static bool parse_u16_arg(const char *str, uint16_t *out) {
    if (!str || !*str) return false;
    char *end = NULL;
    unsigned long val = strtoul(str, &end, 0);
    if (!end || *end != '\0' || val > 0xFFFFul) return false;
    *out = (uint16_t)val;
    return true;
}

static bool parse_double_range(const char *str, double min_v, double max_v, double *out) {
    if (!str || !*str) return false;
    char *end = NULL;
    double v = strtod(str, &end);
    if (!end || *end != '\0' || !isfinite(v) || v < min_v || v > max_v) {
        return false;
    }
    *out = v;
    return true;
}

static void print_usage(const char *prog) {
    printf("Uso: %s [opciones]\n\n", prog);
    printf("Mapeador nativo USB (IOKit GIP) -> teclado/raton (CGEvent) para macOS sin SIP.\n\n");
    printf("Opciones:\n");
    printf("  --profile <ruta>         Carga un perfil JSON (por defecto: profiles/fps-wasd.json).\n");
    printf("  --list-profiles          Lista los perfiles JSON disponibles en profiles/ y sale.\n");
    printf("  --validate-profile <ruta> Valida un perfil JSON, muestra su resumen y sale.\n");
    printf("  --deadzone <0.0..0.4>    Sobrescribe la zona muerta del perfil.\n");
    printf("  --sensitivity <0.1..200> Sobrescribe la sensibilidad de sticks mouse/scroll.\n");
    printf("  --vid <hex>              Filtra por idVendor (ej. 0x20d6).\n");
    printf("  --pid <hex>              Filtra por idProduct (ej. 0x200a).\n");
    printf("  --seize                  Usa USBDeviceOpenSeize / USBInterfaceOpenSeize.\n");
    printf("  --dry-run                No envia CGEvent ni exige Accesibilidad; imprime eventos.\n");
    printf("  --prompt-accessibility   Abre el aviso de permiso de Accesibilidad de macOS.\n");
    printf("  --verbose                Muestra logs de conexion USB y eventos.\n");
    printf("  -h, --help               Muestra esta ayuda.\n");
}

static int list_profiles_dir(const char *dir_path) {
    DIR *dir = opendir(dir_path);
    if (!dir) {
        fprintf(stderr, "No se pudo abrir el directorio '%s'.\n", dir_path);
        return 1;
    }

    int count = 0;
    struct dirent *ent = NULL;
    while ((ent = readdir(dir)) != NULL) {
        size_t len = strlen(ent->d_name);
        if (len < 6 || strcmp(ent->d_name + len - 5, ".json") != 0) {
            continue;
        }
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        keymap_profile_t p;
        char err[256];
        if (keymap_profile_load_file(full, &p, err, sizeof(err))) {
            printf("  %-34s  %s\n", full, p.name);
            if (p.description[0]) {
                printf("      %s\n", p.description);
            }
            count++;
        } else {
            fprintf(stderr, "  %-34s  [INVALIDO] %s\n", full, err);
        }
    }
    closedir(dir);

    if (count == 0) {
        printf("No se encontraron perfiles JSON validos en %s/.\n", dir_path);
    }
    return 0;
}

static void dry_run_send_key(uint16_t keycode, uint8_t modifiers, bool is_down, void *ctx) {
    (void)ctx;
    printf("[dry-run] KEY %-4s keycode=0x%02x mods=0x%02x\n",
           is_down ? "DOWN" : "UP", keycode, modifiers);
    fflush(stdout);
}

static const char *mouse_btn_label(keymap_mouse_btn_t btn) {
    switch (btn) {
        case KEYMAP_MOUSE_RIGHT:  return "right";
        case KEYMAP_MOUSE_MIDDLE: return "middle";
        default:                  return "left";
    }
}

static void dry_run_send_mouse_button(keymap_mouse_btn_t btn, bool is_down, void *ctx) {
    (void)ctx;
    printf("[dry-run] MOUSE %-4s button=%s\n",
           is_down ? "DOWN" : "UP", mouse_btn_label(btn));
    fflush(stdout);
}

static void dry_run_send_mouse_move(int32_t dx, int32_t dy, uint8_t held_mouse_mask, void *ctx) {
    (void)ctx;
    printf("[dry-run] MOUSE MOVE dx=%d dy=%d held=0x%02x\n", dx, dy, held_mouse_mask);
    fflush(stdout);
}

static void dry_run_send_scroll(int32_t dx, int32_t dy, void *ctx) {
    (void)ctx;
    printf("[dry-run] SCROLL dx=%d dy=%d\n", dx, dy);
    fflush(stdout);
}

static void on_usb_state_log(const gip_gamepad_state_t *state, void *user_data) {
    bool *was_connected = (bool *)user_data;
    if (!was_connected || !state) return;

    if (state->connected && !*was_connected) {
        *was_connected = true;
        printf("[usb] Control conectado: %s (0x%04x:0x%04x)\n",
               state->device_name, state->vid, state->pid);
        fflush(stdout);
    } else if (!state->connected && *was_connected) {
        *was_connected = false;
        printf("[usb] Control desconectado. Teclas liberadas.\n");
        fflush(stdout);
    }
}

int main(int argc, char **argv) {
    keys_opts_t opts;
    memset(&opts, 0, sizeof(opts));

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--profile") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --profile requiere una ruta.\n");
                return 2;
            }
            opts.profile_path = argv[++i];
        } else if (strcmp(argv[i], "--list-profiles") == 0) {
            opts.list_profiles = true;
        } else if (strcmp(argv[i], "--validate-profile") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --validate-profile requiere una ruta.\n");
                return 2;
            }
            opts.validate_path = argv[++i];
        } else if (strcmp(argv[i], "--deadzone") == 0) {
            if (i + 1 >= argc || !parse_double_range(argv[++i], 0.0, 0.4, &opts.deadzone)) {
                fprintf(stderr, "Error: --deadzone debe estar entre 0.0 y 0.4.\n");
                return 2;
            }
            opts.has_deadzone = true;
        } else if (strcmp(argv[i], "--sensitivity") == 0) {
            if (i + 1 >= argc || !parse_double_range(argv[++i], 0.1, 200.0, &opts.sensitivity)) {
                fprintf(stderr, "Error: --sensitivity debe estar entre 0.1 y 200.0.\n");
                return 2;
            }
            opts.has_sensitivity = true;
        } else if (strcmp(argv[i], "--vid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.vid)) {
                fprintf(stderr, "Error: --vid requiere un valor hex/entero de 16 bits.\n");
                return 2;
            }
            opts.has_vid = true;
        } else if (strcmp(argv[i], "--pid") == 0) {
            if (i + 1 >= argc || !parse_u16_arg(argv[++i], &opts.pid)) {
                fprintf(stderr, "Error: --pid requiere un valor hex/entero de 16 bits.\n");
                return 2;
            }
            opts.has_pid = true;
        } else if (strcmp(argv[i], "--seize") == 0) {
            opts.force_seize = true;
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            opts.dry_run = true;
        } else if (strcmp(argv[i], "--prompt-accessibility") == 0) {
            opts.prompt_accessibility = true;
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

    if (opts.list_profiles) {
        return list_profiles_dir("profiles");
    }

    if (opts.validate_path) {
        keymap_profile_t p;
        char err[256];
        if (!keymap_profile_load_file(opts.validate_path, &p, err, sizeof(err))) {
            fprintf(stderr, "Perfil invalido (%s): %s\n", opts.validate_path, err);
            return 1;
        }
        printf("Perfil valido: %s\n", opts.validate_path);
        keymap_profile_print_summary(&p, stdout);
        return 0;
    }

    keymap_profile_t profile;
    char err[256];
    const char *loaded_from = "built-in default";

    if (opts.profile_path) {
        if (!keymap_profile_load_file(opts.profile_path, &profile, err, sizeof(err))) {
            fprintf(stderr, "Error cargando perfil '%s': %s\n", opts.profile_path, err);
            return 1;
        }
        loaded_from = opts.profile_path;
    } else if (access("profiles/fps-wasd.json", R_OK) == 0) {
        if (!keymap_profile_load_file("profiles/fps-wasd.json", &profile, err, sizeof(err))) {
            fprintf(stderr, "Error cargando profiles/fps-wasd.json: %s\n", err);
            return 1;
        }
        loaded_from = "profiles/fps-wasd.json";
    } else {
        keymap_profile_init_default(&profile);
    }

    if (opts.has_deadzone) {
        profile.deadzone = opts.deadzone;
    }
    if (opts.has_sensitivity) {
        if (profile.left_stick.mode == KEYMAP_STICK_MOUSE ||
            profile.left_stick.mode == KEYMAP_STICK_SCROLL) {
            profile.left_stick.sensitivity = opts.sensitivity;
        }
        if (profile.right_stick.mode == KEYMAP_STICK_MOUSE ||
            profile.right_stick.mode == KEYMAP_STICK_SCROLL) {
            profile.right_stick.sensitivity = opts.sensitivity;
        }
    }

    if (!opts.dry_run && !cg_is_accessibility_trusted(opts.prompt_accessibility)) {
        fprintf(stderr,
                "[aviso] Este proceso no tiene permiso de Accesibilidad en macOS.\n"
                "        Abre: Ajustes del Sistema -> Privacidad y seguridad -> Accesibilidad\n"
                "        y activa la app de terminal que ejecuta powera_keys.\n"
                "        (Puedes probar sin permisos usando --dry-run.)\n\n");
    }

    printf("============================================================\n");
    printf(" PowerA Mac Adapter - Mapeador Teclado/Raton (CGEvent)\n");
    printf("------------------------------------------------------------\n");
    printf(" Origen perfil : %s\n", loaded_from);
    keymap_profile_print_summary(&profile, stdout);
    printf(" Modo          : %s\n", opts.dry_run ? "dry-run (solo stdout)" : "CGEvent activo");
    printf(" Estado        : Buscando control... (Ctrl+C para detener)\n");
    printf("============================================================\n");
    fflush(stdout);

    install_signal_handlers();

    cg_macos_emitter_t *mac_em = NULL;
    cg_emitter_t emitter;
    memset(&emitter, 0, sizeof(emitter));

    if (opts.dry_run) {
        emitter.send_key = dry_run_send_key;
        emitter.send_mouse_button = dry_run_send_mouse_button;
        emitter.send_mouse_move = dry_run_send_mouse_move;
        emitter.send_scroll = dry_run_send_scroll;
    } else {
        mac_em = cg_macos_emitter_create();
        if (!mac_em) {
            fprintf(stderr, "Error: no se pudo crear emisor CGEvent.\n");
            return 1;
        }
        emitter = cg_macos_emitter_as_emitter(mac_em);
    }

    cg_mapper_t mapper;
    cg_mapper_init(&mapper, &profile, &emitter);

    gip_usb_opts_t usb_opts;
    memset(&usb_opts, 0, sizeof(usb_opts));
    usb_opts.deadzone = profile.deadzone;
    usb_opts.has_vid = opts.has_vid;
    usb_opts.has_pid = opts.has_pid;
    usb_opts.vid = opts.vid;
    usb_opts.pid = opts.pid;
    usb_opts.force_seize = opts.force_seize;
    usb_opts.invert_y = true;
    usb_opts.share_as_guide = false;
    usb_opts.verbose = opts.verbose;

    bool was_connected = false;
    gip_usb_t *usb = gip_usb_start(&usb_opts, on_usb_state_log, &was_connected);
    if (!usb) {
        fprintf(stderr, "Error: no se pudo iniciar el lector USB GIP.\n");
        cg_macos_emitter_destroy(mac_em);
        return 1;
    }

    while (!g_stop_requested) {
        gip_gamepad_state_t state;
        gip_usb_get_state(usb, &state);
        cg_mapper_tick(&mapper, &state);
        usleep(8000); /* ~125 Hz */
    }

    printf("\nDeteniendo powera_keys...\n");
    fflush(stdout);

    cg_mapper_release_all(&mapper);
    gip_usb_stop(usb);
    cg_macos_emitter_destroy(mac_em);

    printf("powera_keys detenido limpiamente.\n");
    return 0;
}
