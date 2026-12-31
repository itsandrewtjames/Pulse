// Shortcuts that work in every app. X11 lets us have them. On Wayland they belong to the desktop, so there we ask
// GNOME, KDE, sway or Hyprland for them, each in its own way.
#include "desktop.h"
#include "hotkeys.h"
#include "window.h"
#include <X11/keysym.h>
#include <errno.h>
#include <spawn.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define HOST(name) __wrap_blood_ui_##name

// --- Keys. Bloodcast's settings name them; the numbers are a Mac's.

static const struct { uint8_t code; uint32_t sym; } keys[] = {
    { 0, 'a' }, { 1, 's' }, { 2, 'd' }, { 3, 'f' }, { 4, 'h' }, { 5, 'g' }, { 6, 'z' }, { 7, 'x' }, { 8, 'c' }, { 9, 'v' }, { 11, 'b' }, { 12, 'q' }, { 13, 'w' }, { 14, 'e' }, { 15, 'r' },
    { 16, 'y' }, { 17, 't' }, { 18, '1' }, { 19, '2' }, { 20, '3' }, { 21, '4' }, { 22, '6' }, { 23, '5' }, { 24, '=' }, { 25, '9' }, { 26, '7' }, { 27, '-' }, { 28, '8' }, { 29, '0' },
    { 30, ']' }, { 31, 'o' }, { 32, 'u' }, { 33, '[' }, { 34, 'i' }, { 35, 'p' }, { 36, XK_Return }, { 37, 'l' }, { 38, 'j' }, { 39, '\'' }, { 40, 'k' }, { 41, ';' }, { 42, '\\' }, { 43, ',' },
    { 44, '/' }, { 45, 'n' }, { 46, 'm' }, { 47, '.' }, { 48, XK_Tab }, { 49, XK_space }, { 50, '`' }, { 51, XK_BackSpace }, { 53, XK_Escape }, { 64, XK_F17 }, { 79, XK_F18 }, { 80, XK_F19 },
    { 96, XK_F5 }, { 97, XK_F6 }, { 98, XK_F7 }, { 99, XK_F3 }, { 100, XK_F8 }, { 101, XK_F9 }, { 103, XK_F11 }, { 105, XK_F13 }, { 106, XK_F16 }, { 107, XK_F14 }, { 109, XK_F10 }, { 111, XK_F12 },
    { 113, XK_F15 }, { 115, XK_Home }, { 116, XK_Page_Up }, { 117, XK_Delete }, { 118, XK_F4 }, { 119, XK_End }, { 120, XK_F2 }, { 121, XK_Page_Down }, { 122, XK_F1 }, { 123, XK_Left },
    { 124, XK_Right }, { 125, XK_Down }, { 126, XK_Up },
};

uint32_t bloodcast_sym_of(uint32_t code) {
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) if (keys[i].code == code) return keys[i].sym;
    return 0;
}

// The number of the key that types `ch`. Which key that is, is only looked up when the shortcut is set up.
uint64_t bloodcast_key_code(uint64_t ch, uint64_t cmd, uint64_t fallback) {
    (void)cmd;
    if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) if (keys[i].sym == ch) return keys[i].code;
    return fallback;
}

// The key's name as xkb and GTK write it.
static const char *key_name(uint32_t sym) {
    static _Thread_local char one[24];
    if (!xkb_keysym_get_name(sym, one, sizeof one)) one[0] = 0;
    return one;
}

// --- What is wanted

typedef struct { uint64_t id, window; uint32_t code, mods; } Hotkey;
static Hotkey wanted[64];
static size_t wanted_count;
static uint64_t pressed_id;

// Somebody pressed the shortcut `id`.
void bloodcast_hotkey_pressed(uint64_t id) {
    for (Window **w = bloodcast_windows(); *w; w++) {
        if (((*w)->kind & WINDOW_KIND_MASK) == WINDOW_PANEL) bloodcast_push(*w, (HostEvent){ .kind = EV_HOTKEY, .a = (int32_t)id });
    }
    if (!pressed_id) pressed_id = id;
    bloodcast_wake_loop();
}

// --- X11

static uint32_t x_mods(uint32_t mods) { return (mods & HOTKEY_SUPER ? XCB_MOD_MASK_4 : 0) | (mods & HOTKEY_SHIFT ? XCB_MOD_MASK_SHIFT : 0) | (mods & HOTKEY_ALT ? XCB_MOD_MASK_1 : 0) | (mods & HOTKEY_CTRL ? XCB_MOD_MASK_CONTROL : 0); }

// The keys that type `sym` without Shift, in any of the user's layouts.
static size_t key_codes(uint32_t sym, uint8_t *out, size_t most) {
    struct xkb_keymap *map = bloodcast_x_keyboard()->map;
    size_t n = 0;
    if (!map) return 0;
    for (int turn = 0; turn < 2 && !n; turn++) {
        for (xkb_keycode_t k = xkb_keymap_min_keycode(map); k <= xkb_keymap_max_keycode(map) && k < 256 && n < most; k++) {
            bool types = false;
            for (xkb_layout_index_t l = 0; l < xkb_keymap_num_layouts_for_key(map, k); l++) {
                const xkb_keysym_t *syms;
                // On a layout without the letter, or where it takes Shift.
                for (xkb_level_index_t level = 0; level <= (xkb_level_index_t)turn && level < xkb_keymap_num_levels_for_key(map, k, l); level++) {
                    if (xkb_keymap_key_get_syms_by_level(map, k, l, level, &syms) == 1) types |= syms[0] == sym;
                }
            }
            if (types) out[n++] = (uint8_t)k;
        }
    }
    // Only a layout without Latin letters is set up.
    if (!n && most && bloodcast_american_key(sym)) out[n++] = (uint8_t)bloodcast_american_key(sym);
    return n;
}

// Num Lock and Caps Lock must not matter.
static const uint16_t locks[] = { 0, XCB_MOD_MASK_LOCK, XCB_MOD_MASK_2, XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2 };

static void x_release(uint32_t code, uint32_t mods) {
    uint8_t all[8];
    size_t n = key_codes(bloodcast_sym_of(code), all, 8);
    for (size_t i = 0; i < n; i++) for (int l = 0; l < 4; l++) xcb_ungrab_key(bloodcast_x(), all[i], bloodcast_x_root(), (uint16_t)(x_mods(mods) | locks[l]));
    xcb_flush(bloodcast_x());
}

static bool x_take(uint32_t code, uint32_t mods) {
    uint8_t all[8];
    size_t n = key_codes(bloodcast_sym_of(code), all, 8);
    bool ok = n > 0;
    for (size_t i = 0; i < n; i++) {
        for (int l = 0; l < 4; l++) {
            xcb_void_cookie_t asked = xcb_grab_key_checked(bloodcast_x(), 0, bloodcast_x_root(), (uint16_t)(x_mods(mods) | locks[l]), all[i], XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
            xcb_generic_error_t *no = xcb_request_check(bloodcast_x(), asked);
            ok &= !no;
            free(no);
        }
    }
    if (!ok) x_release(code, mods);
    return ok;
}

static uint8_t down; // the key of the last shortcut, while it is held

static bool x_heard(xcb_generic_event_t *ev) {
    uint8_t type = ev->response_type & 0x7F;
    if (type != XCB_KEY_PRESS && type != XCB_KEY_RELEASE) return false;
    xcb_key_press_event_t *k = (void *)ev;
    if (type == XCB_KEY_RELEASE) {
        if (k->detail == down) down = 0;
        return true;
    }
    if (k->detail == down) return true; // It repeats.
    uint32_t with = k->state & (XCB_MOD_MASK_4 | XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_1 | XCB_MOD_MASK_CONTROL);
    for (size_t i = 0; i < wanted_count; i++) {
        uint8_t all[8];
        size_t n = x_mods(wanted[i].mods) == with ? key_codes(bloodcast_sym_of(wanted[i].code), all, 8) : 0;
        for (size_t j = 0; j < n; j++) {
            if (all[j] != k->detail) continue;
            down = k->detail;
            bloodcast_hotkey_pressed(wanted[i].id);
            return true;
        }
    }
    return true;
}

// Here the keys for the shortcuts are looked up again as soon as the layout changes.
uint64_t bloodcast_keys_moved(void) { return 0; }

static bool on_x(void) {
    static int is = -1;
    if (is < 0) {
        is = !bloodcast_wl() && bloodcast_x();
        if (is) bloodcast_x_listen(x_heard);
    }
    return is;
}

void bloodcast_x_keys_moved(void) {
    if (!wanted_count || !on_x()) return;
    xcb_ungrab_key(bloodcast_x(), XCB_GRAB_ANY, bloodcast_x_root(), XCB_MOD_MASK_ANY);
    for (size_t i = 0; i < wanted_count; i++) x_take(wanted[i].code, wanted[i].mods);
}

// --- Programs of the desktops. These run in the background, one after another.

// Runs a program and returns what it wrote, to free, or NULL when it failed.
char *bloodcast_output_of(char *const *argv) {
    int pipes[2];
    pid_t pid;
    if (pipe2(pipes, O_CLOEXEC)) return NULL;
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, pipes[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    int bad = posix_spawnp(&pid, argv[0], &files, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&files);
    close(pipes[1]);
    Text all = {};
    bloodcast_add(&all, "");
    char part[4096];
    for (ssize_t n; !bad && ((n = read(pipes[0], part, sizeof part)) > 0 || (n < 0 && errno == EINTR));) if (n > 0) bloodcast_add_bytes(&all, part, (size_t)n);
    close(pipes[0]);
    int status = 1;
    if (!bad) while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!bad && status == 0) return all.data;
    free(all.data);
    return NULL;
}
#define OUTPUT_OF(...) bloodcast_output_of((char *[]){ __VA_ARGS__, NULL })

// The command that a desktop runs for the shortcut `id`.
static char *press_command(uint64_t id) {
    const char *self = bloodcast_self_path();
    return id == 1 ? bloodcast_format("'%s' toggle", self) : bloodcast_format("'%s' press %llu", self, (unsigned long long)id);
}

// GNOME runs a command for a shortcut of the user's. We keep ours in a list of its own.
#define MEDIA_KEYS "org.gnome.settings-daemon.plugins.media-keys"
#define OWN_KEYS "/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/omakey"

static char *gnome_name(const Hotkey *h) {
    return bloodcast_format("%s%s%s%s%s", h->mods & HOTKEY_SUPER ? "<Super>" : "", h->mods & HOTKEY_CTRL ? "<Control>" : "", h->mods & HOTKEY_ALT ? "<Alt>" : "", h->mods & HOTKEY_SHIFT ? "<Shift>" : "", key_name(bloodcast_sym_of(h->code)));
}

// Whether GNOME's list of shortcuts for `key`, such as "['<Alt>space']", has `name` in it.
static bool in_list(const char *list, const char *name) {
    size_t len = strlen(name);
    for (const char *at = list; at && (at = strchr(at, '\'')); at++) if (!strncasecmp(at + 1, name, len) && at[1 + len] == '\'') return true;
    return false;
}

// `list` without `name`, to free.
static char *without(const char *list, const char *name) {
    Text t = {};
    bloodcast_add(&t, "[");
    for (const char *at = strchr(list, '\''); at;) {
        const char *end = strchr(at + 1, '\'');
        if (!end) break;
        if (strncasecmp(at + 1, name, (size_t)(end - at - 1)) || strlen(name) != (size_t)(end - at - 1)) {
            if (t.len > 1) bloodcast_add(&t, ", ");
            bloodcast_add_bytes(&t, at, (size_t)(end - at + 1));
        }
        at = strchr(end + 1, '\'');
    }
    bloodcast_add(&t, "]");
    return t.len > 2 ? t.data : (free(t.data), strdup("@as []"));
}

typedef struct { Hotkey keys[64]; size_t count; } Set;

// Alt+Space opens a window's menu on most desktops, and would never reach us. Whether this one had it for that, and gave
// it up.
static char *menu_schema(void) {
    return bloodcast_desktop_is("MATE") ? "org.mate.Marco.window-keybindings" : bloodcast_desktop_is("X-Cinnamon") ? "org.cinnamon.desktop.keybindings.wm" : "org.gnome.desktop.wm.keybindings";
}

static bool make_room(const char *name) {
    char *now, *rest = NULL;
    if (bloodcast_desktop_is("XFCE")) {
        char *at = bloodcast_format("/xfwm4/custom/%s", name);
        now = OUTPUT_OF("xfconf-query", "-c", "xfce4-keyboard-shortcuts", "-p", at);
        bool is = now && strstr(now, "popup_menu_key");
        if (is) bloodcast_keep("window-menu", name), free(OUTPUT_OF("xfconf-query", "-c", "xfce4-keyboard-shortcuts", "-p", at, "-r"));
        free(at), free(now);
        return is;
    }
    bool mate = bloodcast_desktop_is("MATE");
    char *schema = menu_schema();
    now = OUTPUT_OF("gsettings", "get", schema, "activate-window-menu");
    bool is = now && in_list(now, name);
    if (is) rest = mate ? strdup("disabled") : without(now, name);
    if (rest) bloodcast_keep("window-menu", name), free(OUTPUT_OF("gsettings", "set", schema, "activate-window-menu", rest));
    free(rest), free(now);
    return is;
}

static void gnome_sync(const Set *set) {
    char *list = OUTPUT_OF("gsettings", "get", MEDIA_KEYS, "custom-keybindings");
    if (!list) return;
    Text next = {};
    bloodcast_add(&next, "[");
    for (const char *at = strchr(list, '\''); at;) {
        const char *end = strchr(at + 1, '\'');
        if (!end) break;
        if (strncmp(at + 1, OWN_KEYS, sizeof OWN_KEYS - 1)) {
            if (next.len > 1) bloodcast_add(&next, ", ");
            bloodcast_add_bytes(&next, at, (size_t)(end - at + 1));
        }
        at = strchr(end + 1, '\'');
    }
    for (size_t i = 0; i < set->count; i++) {
        const Hotkey *h = &set->keys[i];
        char *path = bloodcast_format(OWN_KEYS "%llu/", (unsigned long long)h->id), *schema = bloodcast_format(MEDIA_KEYS ".custom-keybinding:%s", path);
        char *name = gnome_name(h), *command = press_command(h->id);
        make_room(name);
        // Written only when it differs: GNOME tells everybody of each change.
        const char *const pairs[][2] = { { "name", h->id == 1 ? "Omakey" : "Omakey shortcut" }, { "command", command }, { "binding", name } };
        for (int k = 0; k < 3; k++) {
            char *now = OUTPUT_OF("gsettings", "get", schema, (char *)pairs[k][0]), *want = bloodcast_format(strchr(pairs[k][1], '\'') ? "\"%s\"" : "'%s'", pairs[k][1]);
            if (now) now[strcspn(now, "\n")] = 0;
            if (!now || strcmp(now, want)) free(OUTPUT_OF("gsettings", "set", schema, (char *)pairs[k][0], want));
            free(now);
            free(want);
        }
        if (next.len > 1) bloodcast_add(&next, ", ");
        bloodcast_add(&next, "'");
        bloodcast_add(&next, path);
        bloodcast_add(&next, "'");
        free(path), free(schema), free(name), free(command);
    }
    bloodcast_add(&next, "]");
    const char *want = next.len > 2 ? next.data : "@as []";
    list[strcspn(list, "\n")] = 0;
    if (strcmp(list, want)) free(OUTPUT_OF("gsettings", "set", MEDIA_KEYS, "custom-keybindings", (char *)want));
    free(next.data);
    free(list);
}

// When Omakey is removed, the desktop gets back what it gave up.
void bloodcast_give_back(void) {
    gnome_sync(&(Set){});
    char *name = bloodcast_kept("window-menu");
    if (!name) return;
    if (bloodcast_desktop_is("XFCE")) {
        char *at = bloodcast_format("/xfwm4/custom/%s", name);
        free(OUTPUT_OF("xfconf-query", "-c", "xfce4-keyboard-shortcuts", "-p", at, "-n", "-t", "string", "-s", "popup_menu_key"));
        free(at);
    } else free(OUTPUT_OF("gsettings", "reset", menu_schema(), "activate-window-menu"));
    bloodcast_keep("window-menu", NULL);
    free(name);
}

// sway and Hyprland take a line of their configuration at any time, and forget it when they read that anew.
static void lines_sync(const Set *set, const Set *old) {
    bool sway = bloodcast_desktop() == DESKTOP_SWAY;
    for (int turn = 0; turn < 2; turn++) {
        const Set *s = turn ? set : old;
        for (size_t i = 0; i < s->count; i++) {
            const Hotkey *h = &s->keys[i];
            const char *key = key_name(bloodcast_sym_of(h->code));
            char *command = press_command(h->id);
            if (sway) {
                char *chord = bloodcast_format("%s%s%s%s%s", h->mods & HOTKEY_SUPER ? "Mod4+" : "", h->mods & HOTKEY_CTRL ? "Ctrl+" : "", h->mods & HOTKEY_ALT ? "Mod1+" : "", h->mods & HOTKEY_SHIFT ? "Shift+" : "", key);
                char *line = turn ? bloodcast_format("bindsym --no-warn %s exec %s", chord, command) : bloodcast_format("unbindsym %s", chord);
                free(OUTPUT_OF("swaymsg", line));
                free(line);
                free(chord);
            } else {
                char *mods = bloodcast_format("%s%s%s%s", h->mods & HOTKEY_SUPER ? "SUPER + " : "", h->mods & HOTKEY_CTRL ? "CTRL + " : "", h->mods & HOTKEY_ALT ? "ALT + " : "", h->mods & HOTKEY_SHIFT ? "SHIFT + " : "");
                char *line = turn ? bloodcast_format("%s, %s, exec, %s", mods, key, command) : bloodcast_format("%s, %s", mods, key);
                char *said = OUTPUT_OF("hyprctl", "keyword", turn ? "bind" : "unbind", line);
                // From 0.55 on its settings can be Lua, and then it only takes that.
                if (!said || strncmp(said, "ok", 2)) {
                    char *lua = turn ? bloodcast_format("hl.bind(\"%s%s\", hl.dsp.exec_cmd([==[%s]==]))", mods, key, command) : bloodcast_format("hl.unbind(\"%s%s\")", mods, key);
                    free(OUTPUT_OF("hyprctl", "eval", lua));
                    free(lua);
                }
                free(said), free(line), free(mods);
            }
            free(command);
        }
    }
}

typedef struct { Set now, before; } Change;
static Set applied;
static void sync_later(void);

// Both tell those who listen when that has happened.
static int events = -1;

static void hear_events(void *unused) {
    (void)unused;
    char said[8192];
    bool again = false;
    ssize_t got;
    while ((got = recv(events, said, sizeof said, MSG_DONTWAIT)) > 0) {
        again |= memmem(said, (size_t)got, "\"change\": \"reload\"", 18) || memmem(said, (size_t)got, "configreloaded>>", 16);
    }
    if (!got || errno != EAGAIN) {
        bloodcast_unwatch(events);
        close(events);
        events = -1;
    }
    if (!again) return;
    applied.count = 0;
    sync_later();
}

static void listen_for_reload(void) {
    if (events >= 0) return;
    bool sway = bloodcast_desktop() == DESKTOP_SWAY;
    const char *run = getenv("XDG_RUNTIME_DIR"), *which = getenv(sway ? "SWAYSOCK" : "HYPRLAND_INSTANCE_SIGNATURE");
    if (!run || !which) return;
    struct sockaddr_un at = { .sun_family = AF_UNIX };
    int len = sway ? snprintf(at.sun_path, sizeof at.sun_path, "%s", which) : snprintf(at.sun_path, sizeof at.sun_path, "%s/hypr/%s/.socket2.sock", run, which);
    if (len >= (int)sizeof at.sun_path || (events = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0) return;
    // sway wants to be asked: a word, the length, the number for "subscribe", and to what.
    static const char ask[] = "i3-ipc\x0d\0\0\0\x02\0\0\0[\"workspace\"]";
    if (connect(events, (struct sockaddr *)&at, sizeof at) || (sway && send(events, ask, sizeof ask - 1, MSG_NOSIGNAL) < 0)) {
        close(events);
        events = -1;
        return;
    }
    bloodcast_watch(events, hear_events, NULL);
}

static void sync_in_background(void *change) {
    Change *c = change;
    if (bloodcast_desktop() == DESKTOP_GNOME) gnome_sync(&c->now);
    else lines_sync(&c->now, &c->before);
    free(c);
}

// --- KDE hands out shortcuts over D-Bus

#define KDE_KEYS "org.kde.kglobalaccel", "/kglobalaccel", "org.kde.KGlobalAccel"

static int32_t qt_key(uint32_t sym) {
    static const struct { uint32_t sym; int32_t qt; } named[] = {
        { XK_Escape, 0x01000000 }, { XK_Tab, 0x01000001 }, { XK_BackSpace, 0x01000003 }, { XK_Return, 0x01000004 }, { XK_Delete, 0x01000007 }, { XK_Home, 0x01000010 }, { XK_End, 0x01000011 },
        { XK_Left, 0x01000012 }, { XK_Up, 0x01000013 }, { XK_Right, 0x01000014 }, { XK_Down, 0x01000015 }, { XK_Page_Up, 0x01000016 }, { XK_Page_Down, 0x01000017 },
    };
    for (size_t i = 0; i < sizeof named / sizeof *named; i++) if (named[i].sym == sym) return named[i].qt;
    if (sym >= XK_F1 && sym <= XK_F19) return (int32_t)(0x01000030 + sym - XK_F1);
    return (int32_t)(sym >= 'a' && sym <= 'z' ? sym - 32 : sym);
}

static int32_t qt_chord(const Hotkey *h) {
    return qt_key(bloodcast_sym_of(h->code)) | (h->mods & HOTKEY_SHIFT ? 0x02000000 : 0) | (h->mods & HOTKEY_CTRL ? 0x04000000 : 0) | (h->mods & HOTKEY_ALT ? 0x08000000 : 0) | (h->mods & HOTKEY_SUPER ? 0x10000000 : 0);
}

static void add_strings(DBusMessageIter *to, const char *const *words, int count) {
    DBusMessageIter list;
    dbus_message_iter_open_container(to, DBUS_TYPE_ARRAY, "s", &list);
    for (int i = 0; i < count; i++) dbus_message_iter_append_basic(&list, DBUS_TYPE_STRING, &words[i]);
    dbus_message_iter_close_container(to, &list);
}

static DBusMessage *kde_answer(DBusMessage *call) {
    // KDE answers at once, and whether we got the shortcut is to be known now.
    DBusMessage *answer = call ? dbus_connection_send_with_reply_and_block(bloodcast_bus(), call, 1500, NULL) : NULL;
    if (call) dbus_message_unref(call);
    return answer;
}

static void kde_action(const Hotkey *h, const char *words[4], char *name, size_t cap) {
    snprintf(name, cap, "%s", h->id == 1 ? "toggle" : "");
    if (h->id != 1) snprintf(name, cap, "press %llu", (unsigned long long)h->id);
    words[0] = "omakey";
    words[1] = name;
    words[2] = "Omakey";
    words[3] = h->id == 1 ? "Open Omakey" : "Omakey shortcut";
}

static bool kde_set(const char *const *action, int32_t key, bool foreign) {
    DBusMessage *call = dbus_message_new_method_call(KDE_KEYS, foreign ? "setForeignShortcut" : "setShortcut");
    DBusMessageIter all, list;
    dbus_message_iter_init_append(call, &all);
    add_strings(&all, action, 4);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "i", &list);
    if (key) dbus_message_iter_append_basic(&list, DBUS_TYPE_INT32, &key);
    dbus_message_iter_close_container(&all, &list);
    uint32_t flags = 2 | 4; // It is present, and ours is meant, not what was kept from last time.
    if (!foreign) dbus_message_iter_append_basic(&all, DBUS_TYPE_UINT32, &flags);
    DBusMessage *answer = kde_answer(call);
    int32_t *got = NULL;
    int count = 0;
    bool ok = answer && dbus_message_get_type(answer) == DBUS_MESSAGE_TYPE_METHOD_RETURN;
    if (ok && !foreign) ok = dbus_message_get_args(answer, NULL, DBUS_TYPE_ARRAY, DBUS_TYPE_INT32, &got, &count, DBUS_TYPE_INVALID) && (!key || (count > 0 && got[0] == key));
    if (answer) dbus_message_unref(answer);
    return ok;
}

static DBusHandlerResult kde_heard(DBusConnection *bus, DBusMessage *m, void *unused) {
    (void)bus, (void)unused;
    const char *component, *action;
    if (!dbus_message_is_signal(m, "org.kde.kglobalaccel.Component", "globalShortcutPressed") || !dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &component, DBUS_TYPE_STRING, &action, DBUS_TYPE_INVALID)) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (!strcmp(component, "omakey")) bloodcast_hotkey_pressed(!strcmp(action, "toggle") ? 1 : strtoull(action + strcspn(action, " "), NULL, 10));
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

// Which action has the key now: its component and its name, or false when it is free.
static bool kde_owner(int32_t key, char *words[4]) {
    DBusMessage *call = dbus_message_new_method_call(KDE_KEYS, "action");
    dbus_message_append_args(call, DBUS_TYPE_INT32, &key, DBUS_TYPE_INVALID);
    DBusMessage *answer = kde_answer(call);
    char **got = NULL;
    int count = 0;
    bool has = answer && dbus_message_get_args(answer, NULL, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &got, &count, DBUS_TYPE_INVALID) && count >= 4;
    for (int i = 0; has && i < 4; i++) words[i] = strdup(got[i]);
    if (got) dbus_free_string_array(got);
    if (answer) dbus_message_unref(answer);
    return has;
}

static bool kde_take(const Hotkey *h) {
    static bool listening;
    if (!bloodcast_bus()) return false;
    if (!listening) {
        listening = true;
        dbus_bus_add_match(bloodcast_bus(), "type='signal',interface='org.kde.kglobalaccel.Component',member='globalShortcutPressed'", NULL);
        dbus_connection_add_filter(bloodcast_bus(), kde_heard, NULL, NULL);
    }
    int32_t key = qt_chord(h);
    char *owner[4] = {};
    if (kde_owner(key, owner)) {
        // KRunner gives Alt+Space up. It keeps Alt+F2.
        if (strstr(owner[0], "krunner")) kde_set((const char *const *)owner, 0x08000000 | 0x01000031, true);
        for (int i = 0; i < 4; i++) free(owner[i]);
    }
    char name[40];
    const char *words[4];
    kde_action(h, words, name, sizeof name);
    DBusMessage *call = dbus_message_new_method_call(KDE_KEYS, "doRegister");
    DBusMessageIter all;
    dbus_message_iter_init_append(call, &all);
    add_strings(&all, words, 4);
    DBusMessage *answer = kde_answer(call);
    if (!answer) return false;
    dbus_message_unref(answer);
    return kde_set(words, key, false);
}

static void kde_release(const Hotkey *h) {
    char name[40];
    const char *words[4];
    kde_action(h, words, name, sizeof name);
    kde_set(words, 0, false);
}

// --- All together

typedef enum { WAY_NONE, WAY_X, WAY_KDE, WAY_LATER } Way;

static Way way(void) {
    if (on_x()) return WAY_X;
    switch (bloodcast_desktop()) {
        case DESKTOP_KDE: return WAY_KDE;
        case DESKTOP_GNOME: case DESKTOP_SWAY: case DESKTOP_HYPRLAND: return WAY_LATER;
        default: return WAY_NONE;
    }
}

// What a desktop is asked for in the background, once no more changes come.
static unsigned sync_timer;
static void sync_soon(void *unused) {
    (void)unused;
    sync_timer = 0;
    Change *c = calloc(1, sizeof *c);
    if (!c) return;
    c->before = applied;
    for (size_t i = 0; i < wanted_count; i++) c->now.keys[c->now.count++] = wanted[i];
    // Which window is told makes no difference to the desktop.
    for (size_t i = 0; i < c->now.count; i++) c->now.keys[i].window = 0;
    if (applied.count == c->now.count && !memcmp(applied.keys, c->now.keys, applied.count * sizeof *applied.keys)) {
        free(c);
        return;
    }
    applied = c->now;
    bloodcast_in_background(sync_in_background, c);
    if (bloodcast_desktop() != DESKTOP_GNOME) listen_for_reload();
}
static void sync_later(void) {
    if (!sync_timer) sync_timer = bloodcast_after(150, sync_soon, NULL);
}

static uint64_t taken_by_desktop; // ids for which X11 was refused and the desktop was asked instead

// Asks the window manager to give up the key when it is only for a window's menu.
static bool x_get(const Hotkey *h) {
    if (x_take(h->code, h->mods)) return true;
    char *name = gnome_name(h);
    bool room = make_room(name), ok = false;
    free(name);
    for (int i = 0; room && !ok && i < 12; i++) {
        usleep(40000);
        ok = x_take(h->code, h->mods);
    }
    return ok;
}

static bool take(Hotkey h) {
    if (wanted_count == 64 || !bloodcast_sym_of(h.code)) return false;
    bool ok = false;
    switch (way()) {
        case WAY_X:
            ok = x_get(&h);
            if (!ok && bloodcast_desktop() == DESKTOP_KDE) ok = kde_take(&h), taken_by_desktop |= ok ? 1ull << (h.id & 63) : 0;
            break;
        case WAY_KDE: ok = kde_take(&h); break;
        case WAY_LATER: ok = true; break;
        case WAY_NONE: break;
    }
    if (!ok) return false;
    wanted[wanted_count++] = h;
    if (way() == WAY_LATER) sync_later();
    return true;
}

static void release(size_t i) {
    Hotkey h = wanted[i];
    memmove(wanted + i, wanted + i + 1, (--wanted_count - i) * sizeof *wanted);
    bool asked = taken_by_desktop & 1ull << (h.id & 63);
    if (way() == WAY_KDE || asked) kde_release(&h);
    else if (way() == WAY_X) x_release(h.code, h.mods);
    else if (way() == WAY_LATER) sync_later();
    taken_by_desktop &= ~(1ull << (h.id & 63));
}

uint64_t HOST(register_hotkey)(uint64_t window, uint64_t id, uint64_t code, uint64_t mods) {
    return take((Hotkey){ id, window, (uint32_t)code, (uint32_t)mods & 15 });
}

uint64_t HOST(unregister_hotkey)(uint64_t window, uint64_t id) {
    for (size_t i = 0; i < wanted_count; i++) {
        if (wanted[i].id != id || wanted[i].window != window) continue;
        release(i);
        return 1;
    }
    return 0;
}

// The same without a window, while Omakey rests.
uint64_t bloodcast_watch_key(uint64_t which, uint64_t code, uint64_t mods) { return take((Hotkey){ which, 0, (uint32_t)code, (uint32_t)mods & 15 }); }

// The number of the shortcut pressed first, or 0.
uint64_t bloodcast_pressed_key(void) {
    uint64_t which = pressed_id;
    pressed_id = 0;
    return which;
}

void bloodcast_drop_keys(void) {
    pressed_id = 0;
    for (size_t i = wanted_count; i-- > 0;) if (!wanted[i].window) release(i);
}

// Whether the desktop itself uses a shortcut. GNOME and KDE give up the one that opens a menu nobody needs.
uint64_t bloodcast_shortcut_taken(uint64_t code, uint64_t mods) {
    Hotkey h = { 0, 0, (uint32_t)code, (uint32_t)mods & 15 };
    if (bloodcast_desktop() == DESKTOP_KDE && bloodcast_bus()) {
        char *owner[4] = {};
        bool has = kde_owner(qt_chord(&h), owner), is = has && strcmp(owner[0], "omakey") && !strstr(owner[0], "krunner");
        for (int i = 0; i < 4; i++) free(owner[i]);
        return is;
    }
    if (bloodcast_desktop() != DESKTOP_GNOME) return 0;
    static const char *const schemas[] = { "org.gnome.desktop.wm.keybindings", "org.gnome.shell.keybindings", "org.gnome.mutter.keybindings", "org.gnome.mutter.wayland.keybindings", MEDIA_KEYS };
    char *name = gnome_name(&h), *quoted = bloodcast_format("'%s'", name);
    bool is = false;
    for (size_t i = 0; !is && i < sizeof schemas / sizeof *schemas; i++) {
        char *all = OUTPUT_OF("gsettings", "list-recursively", (char *)schemas[i]);
        for (char *line = all, *next; line && *line && !is; line = next) {
            next = strchrnul(line, '\n');
            if (*next) *next++ = 0;
            is = strcasestr(line, quoted) && !strstr(line, "activate-window-menu") && !strstr(line, "custom-keybindings");
        }
        free(all);
    }
    free(name);
    free(quoted);
    return is;
}

// Whether another app keeps a shortcut for itself, so that asking for it does not help.
uint64_t bloodcast_shortcut_kept(uint64_t code, uint64_t mods) {
    if (way() != WAY_X || bloodcast_desktop() == DESKTOP_KDE) return 0;
    for (size_t i = 0; i < wanted_count; i++) if (wanted[i].code == code && wanted[i].mods == mods) return 0;
    if (!x_get(&(Hotkey){ 0, 0, (uint32_t)code, (uint32_t)mods & 15 })) return 1;
    x_release((uint32_t)code, (uint32_t)mods);
    return 0;
}

uint64_t bloodcast_shortcut_by_hand(void) { return way() == WAY_NONE; }
