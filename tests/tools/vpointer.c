// A scripted virtual mouse and keyboard for nested-compositor tests.
//
//   vpointer WIDTH HEIGHT CMD...
//     abs X Y      move to X,Y in a WIDTHxHEIGHT output layout
//     rel DX DY    move by DX,DY
//     down / up    press / release the left button   (rdown / rup: right, mdown / mup: middle)
//     wheel N      N notches down (negative: up)
//     mods MASK    hold these modifiers (4 Ctrl, 8 Alt, 64 Super); 0 lets go
//     key NAME     press and release a key, by its X keysym name (Return, Escape)
//     type TEXT    type text on a US keyboard
//     sleep MS
//
// Everything runs in one connection, so a pressed button stays pressed
// between commands.
//
// With - as the only command it reads them from stdin, and prints "done" after
// every line. The mouse stays connected meanwhile: apps lose the pointer, and what
// they captured, when a mouse goes away.
#define _GNU_SOURCE
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

static struct zwlr_virtual_pointer_manager_v1* manager;
static struct zwp_virtual_keyboard_manager_v1* keyboard_manager;
static struct wl_seat*                         seat;
static struct wl_display*                      display;
static struct zwp_virtual_keyboard_v1*         keyboard;
static struct xkb_keymap*                      keymap;
static uint32_t                                held; // modifiers

static void global(void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    if (!strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name))
        manager = wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
    else if (!strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name))
        keyboard_manager = wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
    else if (!strcmp(interface, wl_seat_interface.name) && !seat)
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
}
static void global_remove(void* data, struct wl_registry* registry, uint32_t name) {}
static const struct wl_registry_listener listener = {global, global_remove};

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int make_keyboard(void) {
    if (!keyboard_manager)
        return 0;
    keyboard            = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(keyboard_manager, seat);
    keymap              = xkb_keymap_new_from_names(xkb_context_new(0), &(struct xkb_rule_names){.layout = "us"}, 0);
    char*        text   = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    const size_t LENGTH = strlen(text) + 1;
    const int    FD     = memfd_create("keymap", 0);
    if (write(FD, text, LENGTH) != (ssize_t)LENGTH)
        return 0;
    zwp_virtual_keyboard_v1_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, FD, LENGTH);
    wl_display_roundtrip(display);
    return 1;
}

static int press(xkb_keysym_t wanted) {
    for (xkb_keycode_t code = xkb_keymap_min_keycode(keymap); code <= xkb_keymap_max_keycode(keymap); ++code) {
        for (int shift = 0; shift < 2; ++shift) {
            const xkb_keysym_t* found;
            if (xkb_keymap_key_get_syms_by_level(keymap, code, 0, shift, &found) != 1 || found[0] != wanted)
                continue;
            zwp_virtual_keyboard_v1_modifiers(keyboard, held | shift, 0, 0, 0);
            zwp_virtual_keyboard_v1_key(keyboard, now_ms(), code - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
            wl_display_roundtrip(display);
            usleep(15000);
            zwp_virtual_keyboard_v1_key(keyboard, now_ms(), code - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
            zwp_virtual_keyboard_v1_modifiers(keyboard, held, 0, 0, 0);
            wl_display_roundtrip(display);
            usleep(15000);
            return 1;
        }
    }
    return 0;
}

static int run(struct zwlr_virtual_pointer_v1* pointer, uint32_t W, uint32_t H, int argc, char** argv);

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: vpointer WIDTH HEIGHT [abs X Y|rel DX DY|down|up|rdown|rup|mdown|mup|wheel N|mods MASK|key NAME|type TEXT|sleep MS]...\n");
        return 2;
    }
    display = wl_display_connect(NULL);
    if (!display) {
        fprintf(stderr, "vpointer: no wayland display\n");
        return 1;
    }
    struct wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &listener, NULL);
    wl_display_roundtrip(display);
    if (!manager) {
        fprintf(stderr, "vpointer: compositor lacks zwlr_virtual_pointer_manager_v1\n");
        return 1;
    }
    struct zwlr_virtual_pointer_v1* pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager, seat);
    if (!make_keyboard()) {
        fprintf(stderr, "vpointer: compositor lacks zwp_virtual_keyboard_manager_v1\n");
        return 1;
    }
    const uint32_t                  W = atoi(argv[1]), H = atoi(argv[2]);
    int                             result = 0;
    if (argc == 4 && !strcmp(argv[3], "-")) {
        static char line[65536];
        while (!result && fgets(line, sizeof(line), stdin)) {
            static char* words[16384];
            int          n = 0;
            for (char* word = strtok(line, " \n"); word && n < 16384; word = strtok(NULL, " \n"))
                words[n++] = word;
            result = run(pointer, W, H, n, words);
            wl_display_roundtrip(display);
            puts("done");
            fflush(stdout);
        }
    } else
        result = run(pointer, W, H, argc - 3, argv + 3);
    if (result)
        return result;
    wl_display_roundtrip(display);
    zwlr_virtual_pointer_v1_destroy(pointer);
    wl_display_roundtrip(display);
    wl_display_disconnect(display);
    return 0;
}

static int run(struct zwlr_virtual_pointer_v1* pointer, uint32_t W, uint32_t H, int argc, char** argv) {
    for (int i = 0; i < argc; ++i) {
        const char* cmd = argv[i];
        if (!strcmp(cmd, "abs") && i + 2 < argc) {
            zwlr_virtual_pointer_v1_motion_absolute(pointer, now_ms(), atoi(argv[i + 1]), atoi(argv[i + 2]), W, H);
            i += 2;
        } else if (!strcmp(cmd, "rel") && i + 2 < argc) {
            zwlr_virtual_pointer_v1_motion(pointer, now_ms(), wl_fixed_from_double(atof(argv[i + 1])), wl_fixed_from_double(atof(argv[i + 2])));
            i += 2;
        } else if (!strcmp(cmd, "down") || !strcmp(cmd, "up") || !strcmp(cmd, "rdown") || !strcmp(cmd, "rup") || !strcmp(cmd, "mdown") || !strcmp(cmd, "mup")) {
            const uint32_t BUTTON = cmd[0] == 'r' ? BTN_RIGHT : cmd[0] == 'm' ? BTN_MIDDLE : BTN_LEFT;
            const uint32_t STATE  = strstr(cmd, "down") ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
            zwlr_virtual_pointer_v1_button(pointer, now_ms(), BUTTON, STATE);
        } else if (!strcmp(cmd, "wheel") && i + 1 < argc) {
            const int NOTCHES = atoi(argv[++i]);
            zwlr_virtual_pointer_v1_axis_source(pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
            zwlr_virtual_pointer_v1_axis_discrete(pointer, now_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_int(15 * NOTCHES), NOTCHES);
        } else if (!strcmp(cmd, "mods") && i + 1 < argc) {
            const uint32_t MODS = atoi(argv[++i]);
            const uint32_t KEY  = (MODS ? MODS : held) & 64 ? KEY_LEFTMETA : (MODS ? MODS : held) & 8 ? KEY_LEFTALT : KEY_LEFTCTRL;
            zwp_virtual_keyboard_v1_key(keyboard, now_ms(), KEY, MODS ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
            zwp_virtual_keyboard_v1_modifiers(keyboard, MODS, 0, 0, 0);
            wl_display_roundtrip(display);
            held = MODS;
            continue;
        } else if (!strcmp(cmd, "key") && i + 1 < argc) {
            if (!press(xkb_keysym_from_name(argv[++i], XKB_KEYSYM_NO_FLAGS))) {
                fprintf(stderr, "vpointer: no key %s\n", argv[i]);
                return 2;
            }
            continue;
        } else if (!strcmp(cmd, "type") && i + 1 < argc) {
            for (const char* c = argv[++i]; *c; ++c)
                press(xkb_utf32_to_keysym(*c));
            continue;
        } else if (!strcmp(cmd, "sleep") && i + 1 < argc) {
            wl_display_flush(display);
            usleep(atoi(argv[i + 1]) * 1000);
            i += 1;
            continue;
        } else {
            fprintf(stderr, "vpointer: bad command %s\n", cmd);
            return 2;
        }
        zwlr_virtual_pointer_v1_frame(pointer);
        wl_display_flush(display);
        usleep(8000);
    }
    return 0;
}
