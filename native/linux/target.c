// Other apps: which one is in front, which ones run, and giving the keyboard back to where it came from.
#include "desktop.h"
#include "window.h"
#include "windows.h"
#include "wayland-protocols.h"
#include <ctype.h>
#include <dirent.h>
#include <signal.h>
#include <strings.h>
#include <unistd.h>

// --- Which desktop file a window belongs to

typedef struct { char *id, *class, *program, *path; bool hidden; } Known;
static Known *known;
static size_t known_count;
static uint64_t known_at;

// The name of the program that an entry starts, or NULL.
static char *program_in(const char *text) {
    char *exec = bloodcast_entry(text, "Desktop Entry", "Exec", false);
    size_t len = exec ? strcspn(exec, " ") : 0;
    if (exec) exec[len] = 0;
    char *slash = exec ? strrchr(exec, '/') : NULL, *name = exec && *exec ? strdup(slash ? slash + 1 : exec) : NULL;
    free(exec);
    return name;
}

static void add_known(const char *folder, const char *prefix, int depth) {
    DIR *dir = opendir(folder);
    if (!dir) return;
    for (struct dirent *e; (e = readdir(dir));) {
        if (e->d_name[0] == '.') continue;
        char *path = bloodcast_format("%s/%s", folder, e->d_name), *ending = strstr(e->d_name, ".desktop");
        if (ending && !ending[8]) {
            char *text = bloodcast_read_file(path, NULL);
            char *hidden = text ? bloodcast_entry(text, "Desktop Entry", "NoDisplay", false) : NULL;
            Known *more = text ? realloc(known, (known_count + 1) * sizeof *more) : NULL;
            if (more) {
                known = more;
                known[known_count++] = (Known){
                    bloodcast_format("%s%.*s", prefix, (int)(ending - e->d_name), e->d_name), bloodcast_entry(text, "Desktop Entry", "StartupWMClass", false), program_in(text), path, hidden && !strcmp(hidden, "true"),
                };
                path = NULL;
            }
            free(hidden);
            free(text);
        } else if (depth && !strchr(e->d_name, '.')) {
            char *deeper = bloodcast_format("%s%s-", prefix, e->d_name);
            add_known(path, deeper, depth - 1);
            free(deeper);
        }
        free(path);
    }
    closedir(dir);
}

static void read_known(void) {
    for (size_t i = 0; i < known_count; i++) free(known[i].id), free(known[i].class), free(known[i].program), free(known[i].path);
    known_count = 0;
    known_at = bloodcast_now_ns();
    for (const char *const *dir = bloodcast_data_dirs(); *dir; dir++) {
        char *folder = bloodcast_format("%s/applications", *dir);
        add_known(folder, "", 2);
        free(folder);
    }
}

// Of org.gnome.Console, but not of "LibreOffice 24.2".
static const char *last_part(const char *id) {
    const char *dot = strrchr(id, '.');
    return dot && isalpha((unsigned char)dot[1]) ? dot + 1 : id;
}

const char *bloodcast_app_of(const char *name) {
    if (!name || !*name) return NULL;
    for (int again = 0; again < 2; again++) {
        if (!known || again) {
            // Installed since, perhaps.
            if (known && bloodcast_now_ns() - known_at < 30000000000ull) return NULL;
            read_known();
        }
        // Some call themselves by their class, some by the name of the file, some only by its last part, and old ones by
        // their program.
        for (int how = 0; how < 4; how++) {
            const Known *hidden = NULL;
            for (size_t i = 0; i < known_count; i++) {
                const Known *k = &known[i];
                bool same = how == 0 ? k->class && !strcasecmp(k->class, name) : how == 1 ? !strcasecmp(k->id, name) : how == 2 ? !strcasecmp(last_part(k->id), name) || !strcasecmp(k->id, last_part(name)) : k->program && !strcasecmp(k->program, name);
                if (same && !k->hidden) return k->path;
                if (same && !hidden) hidden = k;
            }
            if (hidden) return hidden->path;
        }
    }
    return NULL;
}

// The desktop file with exactly this id, or NULL when there is none for people to see.
const char *bloodcast_app_with_id(const char *id) {
    if (!known) read_known();
    for (size_t i = 0; i < known_count; i++) if (!known[i].hidden && !strcmp(known[i].id, id)) return known[i].path;
    return NULL;
}

// The app's name as people know it, to free.
static char *name_in(const char *called, const char *title, bool translated) {
    const char *path = bloodcast_app_of(called);
    char *text = path ? bloodcast_read_file(path, NULL) : NULL, *name = text ? bloodcast_entry(text, "Desktop Entry", "Name", translated) : NULL;
    free(text);
    if (name && *name) return name;
    free(name);
    if (!called || !*called) return title ? strdup(title) : NULL;
    name = strdup(last_part(called));
    name[0] = (char)toupper(name[0]);
    return name;
}

static char *name_of(const char *called, const char *title) { return name_in(called, title, true); }

static bool is_terminal(const char *called) {
    const char *path = bloodcast_app_of(called);
    char *text = path ? bloodcast_read_file(path, NULL) : NULL, *kinds = text ? bloodcast_entry(text, "Desktop Entry", "Categories", false) : NULL;
    bool is = kinds && strstr(kinds, "TerminalEmulator");
    free(kinds);
    free(text);
    return is;
}

// --- X11

static char *x_class(xcb_window_t window) {
    size_t len;
    char *both = bloodcast_x_property(window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, &len);
    if (!both) return NULL;
    size_t first = strlen(both);
    char *class = first + 1 < len ? strdup(both + first + 1) : strdup(both);
    free(both);
    return class;
}

static char *x_title(xcb_window_t window) {
    char *title = bloodcast_x_property(window, bloodcast_x_atom("_NET_WM_NAME"), bloodcast_x_atom("UTF8_STRING"), NULL);
    return title ? title : bloodcast_x_property(window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, NULL);
}

static uint32_t x_number(xcb_window_t window, const char *name, xcb_atom_t type) {
    size_t len;
    uint32_t *got = bloodcast_x_property(window, bloodcast_x_atom(name), type, &len);
    uint32_t v = got && len >= 4 ? got[0] : 0;
    free(got);
    return v;
}

static bool x_is_ours(xcb_window_t window) {
    for (Window **w = bloodcast_windows(); *w; w++) if ((*w)->with == &bloodcast_x11 && (*w)->on.window == window) return true;
    return false;
}

// The desktop with its icons and the bars are windows too, that nothing can be pasted into.
static bool x_is_app(xcb_window_t window) {
    size_t len = 0;
    xcb_atom_t *types = bloodcast_x_property(window, bloodcast_x_atom("_NET_WM_WINDOW_TYPE"), XCB_ATOM_ATOM, &len);
    bool is = true;
    for (size_t i = 0; i < len / 4; i++) is &= types[i] != bloodcast_x_atom("_NET_WM_WINDOW_TYPE_DESKTOP") && types[i] != bloodcast_x_atom("_NET_WM_WINDOW_TYPE_DOCK");
    free(types);
    return is;
}

static xcb_window_t x_active(void) {
    if (!bloodcast_x()) return 0;
    xcb_window_t window = x_number(bloodcast_x_root(), "_NET_ACTIVE_WINDOW", XCB_ATOM_WINDOW);
    if (window || bloodcast_x_supports("_NET_ACTIVE_WINDOW")) return window;
    xcb_get_input_focus_reply_t *at = xcb_get_input_focus_reply(bloodcast_x(), xcb_get_input_focus(bloodcast_x()), NULL);
    if (at && at->focus > 1) window = at->focus;
    free(at);
    return window;
}

static uint32_t *x_windows(size_t *count) {
    size_t len = 0;
    uint32_t *all = bloodcast_x() ? bloodcast_x_property(bloodcast_x_root(), bloodcast_x_atom("_NET_CLIENT_LIST"), XCB_ATOM_WINDOW, &len) : NULL;
    *count = len / 4;
    return all;
}

// --- Wayland, where the compositor tells of other windows

#define MAX_TOPS 256
typedef struct { struct zwlr_foreign_toplevel_handle_v1 *handle; char *title, *app; bool active, minimized, full_screen, child; } Top;
static struct zwlr_foreign_toplevel_manager_v1 *manager;
static Top tops[MAX_TOPS];
static size_t top_count;
static struct zwlr_foreign_toplevel_handle_v1 *chosen; // the window the user came from

static Top *top_of(struct zwlr_foreign_toplevel_handle_v1 *handle) {
    for (size_t i = 0; i < top_count; i++) if (tops[i].handle == handle) return &tops[i];
    return NULL;
}

static void put_word(char **to, const char *word) {
    free(*to);
    *to = strdup(word);
}
static void on_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title) { (void)data; Top *t = top_of(h); if (t) put_word(&t->title, title); }
static void on_app(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *app) { (void)data; Top *t = top_of(h); if (t) put_word(&t->app, app); }
static void on_output(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) { (void)data, (void)h, (void)o; }
static void on_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *states) {
    (void)data;
    Top *t = top_of(h);
    if (!t) return;
    bool was = t->active;
    t->active = t->minimized = t->full_screen = false;
    uint32_t *state;
    wl_array_for_each(state, states) {
        t->active |= *state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED;
        t->minimized |= *state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED;
        t->full_screen |= *state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN;
    }
    if (t->active && !was && t->handle != chosen) bloodcast_other_in_front();
}
static void on_top_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) { (void)data, (void)h; }
static void forget_top(Top *t) {
    zwlr_foreign_toplevel_handle_v1_destroy(t->handle);
    if (chosen == t->handle) chosen = NULL;
    free(t->title);
    free(t->app);
    memmove(t, t + 1, (size_t)(tops + --top_count - t) * sizeof *t);
}
static void on_top_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
    (void)data;
    Top *t = top_of(h);
    if (t) forget_top(t);
}
static void on_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *parent) { (void)data; Top *t = top_of(h); if (t) t->child = parent; }
static const struct zwlr_foreign_toplevel_handle_v1_listener top_events = { on_title, on_app, on_output, on_output, on_state, on_top_done, on_top_closed, on_parent };

static void on_top(void *data, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *handle) {
    (void)data, (void)m;
    if (top_count == MAX_TOPS) {
        zwlr_foreign_toplevel_handle_v1_destroy(handle);
        return;
    }
    tops[top_count++] = (Top){ .handle = handle };
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &top_events, NULL);
}
static void on_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *m) {
    (void)data;
    zwlr_foreign_toplevel_manager_v1_destroy(m);
    if (m == manager) manager = NULL;
}
static const struct zwlr_foreign_toplevel_manager_v1_listener manager_events = { on_top, on_finished };

// Listens for windows. Only while they matter: a terminal that changes its title all the time would keep us awake.
static bool tops_open(void) {
    if (manager) {
        wl_display_roundtrip(bloodcast_wl());
        return true;
    }
    if (!bloodcast_wl_places()) return false;
    manager = bloodcast_wl_bind(&zwlr_foreign_toplevel_manager_v1_interface, 3);
    if (!manager) return false;
    zwlr_foreign_toplevel_manager_v1_add_listener(manager, &manager_events, NULL);
    // One for the windows, one for what they are.
    wl_display_roundtrip(bloodcast_wl());
    wl_display_roundtrip(bloodcast_wl());
    return true;
}

static unsigned closing;
static void close_tops(void *unused) {
    (void)unused;
    closing = 0;
    if (!manager || bloodcast_windows()[0]) return;
    if (bloodcast_pasting()) return bloodcast_tops_close();
    zwlr_foreign_toplevel_manager_v1_stop(manager);
    manager = NULL;
    while (top_count) forget_top(&tops[top_count - 1]);
}
// Not at once, since pasting waits for the window it goes to.
void bloodcast_tops_close(void) { if (manager && !closing) closing = bloodcast_after(500, close_tops, NULL); }

static bool top_is_ours(const Top *t) { return t->app && !strcmp(t->app, "omakey"); }

static Top *top_active(void) {
    for (size_t i = 0; i < top_count; i++) if (tops[i].active) return &tops[i];
    return NULL;
}

size_t bloodcast_toplevels(struct toplevel *out, size_t most) {
    if (!tops_open()) return 0;
    size_t n = 0;
    for (int turn = 0; turn < 2; turn++) {
        for (size_t i = 0; i < top_count && n < most; i++) {
            Top *t = &tops[i];
            // The one in use comes first. Of the others nobody knows when they were.
            bool first = t->handle == chosen || (!chosen && t->active);
            if (top_is_ours(t) || first != (turn == 0)) continue;
            out[n++] = (struct toplevel){ t->handle, (uint64_t)(uintptr_t)t->handle, t->title ? t->title : "", t->app ? t->app : "", t->minimized, t->full_screen, t->child };
        }
    }
    return n;
}

// --- What Blood asks for

static xcb_window_t target;
static char *target_app;
static bool elsewhere; // KDE told of a window in front

xcb_window_t bloodcast_target_window(void) { return target; }
struct zwlr_foreign_toplevel_handle_v1 *bloodcast_target_toplevel(void) { return chosen; }
bool bloodcast_target_is_terminal(void) { return is_terminal(target_app); }
// The old terminals know neither Ctrl+V nor Ctrl+Shift+V.
bool bloodcast_target_is_old_terminal(void) {
    static const char *const names[] = { "XTerm", "UXTerm", "URxvt", "Rxvt" };
    for (size_t i = 0; target_app && i < sizeof names / sizeof *names; i++) if (!strcasecmp(target_app, names[i])) return true;
    return false;
}
// GNOME does not tell which app it is, and not every app does.
bool bloodcast_target_unknown(void) { return bloodcast_wl() && !target && !target_app; }

// What the app in front calls itself and its window, both to free, or nothing when that is this app or nobody knows. With `remember`
// it becomes where pasting goes.
static void find_in_front(bool remember, char **its_name, char **its_title) {
    char *called = NULL, *title = NULL;
    if (tops_open()) {
        Top *t = top_active();
        if (t && top_is_ours(t)) t = NULL;
        if (remember) chosen = t ? t->handle : NULL;
        if (t) called = strdup(t->app ? t->app : ""), title = strdup(t->title ? t->title : "");
        if (!remember && !bloodcast_windows()[0]) bloodcast_tops_close();
    } else if (bloodcast_wl() && bloodcast_desktop() == DESKTOP_KDE && bloodcast_is_kwin()) {
        elsewhere = bloodcast_kwin_front(&called, &title);
    } else {
        xcb_window_t window = x_active();
        if (window && (x_is_ours(window) || !x_is_app(window))) window = 0;
        if (remember) target = window;
        if (window) called = x_class(window), title = x_title(window);
        else if (bloodcast_wl() && !bloodcast_any_focus()) called = bloodcast_gnome_front();
    }
    if (remember) {
        free(target_app);
        target_app = called ? strdup(called) : NULL;
    }
    *its_name = called;
    *its_title = title;
}

// Writes the name of the app in front, or nothing.
uint64_t bloodcast_front_app(uint64_t remember, uint8_t *out, size_t cap) {
    char *called, *title;
    find_in_front(remember, &called, &title);
    char *name = called || title ? name_of(called, title) : NULL;
    uint64_t n = bloodcast_put_text(name, out, cap);
    free(name), free(called), free(title);
    return n;
}

// The same for the app that something was copied in just now, and then in a line each what else it is called: its name in English, and
// what it calls itself.
uint64_t bloodcast_copied_in(uint8_t *out, size_t cap) {
    char *called, *title;
    find_in_front(false, &called, &title);
    char *name = called || title ? name_of(called, title) : NULL, *english = called ? name_in(called, NULL, false) : NULL;
    char *all = name ? bloodcast_format("%s\n%s\n%s\n%s", name, english ? english : "", called ? called : "", called ? last_part(called) : "") : NULL;
    uint64_t n = bloodcast_put_text(all, out, cap);
    free(all), free(name), free(english), free(called), free(title);
    return n;
}

// The desktop goes back to it by itself.
uint64_t bloodcast_target_covered(void) { return 0; }

// Whether there is a window the palette was opened over. On a desktop that does not tell there may be one.
int64_t bloodcast_target(void) {
    if (manager) return chosen ? 1 : 0;
    if (target) return (int64_t)target;
    return elsewhere || (bloodcast_wl() && !bloodcast_wl_places()) ? 1 : 0;
}

// Whether the window the palette was opened over has the keyboard again.
bool bloodcast_target_in_front(void) {
    if (manager) {
        Top *t = top_active();
        return t && t->handle == chosen;
    }
    return target ? x_active() == target : !bloodcast_any_focus();
}

// Gives the keyboard back to it. Most desktops do so by themselves.
void bloodcast_to_target(void) {
    if (chosen && manager && bloodcast_wl_seat()) {
        Top *t = top_of(chosen);
        if (t && !t->active) zwlr_foreign_toplevel_handle_v1_activate(chosen, bloodcast_wl_seat());
        return;
    }
    if (!target) return;
    if (bloodcast_x_supports("_NET_ACTIVE_WINDOW")) bloodcast_x_tell(target, "_NET_ACTIVE_WINDOW", 2, bloodcast_x_time(), 0);
    else {
        xcb_set_input_focus(bloodcast_x(), XCB_INPUT_FOCUS_PARENT, target, XCB_CURRENT_TIME);
        xcb_flush(bloodcast_x());
    }
}

void bloodcast_own_to_front(void) {
    if (bloodcast_desktop() == DESKTOP_KDE && bloodcast_is_kwin()) return bloodcast_kwin_raise_own();
    if (!tops_open() || !bloodcast_wl_seat()) return;
    for (size_t i = 0; i < top_count; i++) if (top_is_ours(&tops[i]) && !tops[i].active) zwlr_foreign_toplevel_handle_v1_activate(tops[i].handle, bloodcast_wl_seat());
}

// Whether this desktop tells which windows there are.
bool bloodcast_tops_told(void) { return tops_open(); }

bool bloodcast_any_focus(void) {
    for (Window **w = bloodcast_windows(); *w; w++) if ((*w)->focused) return true;
    return false;
}

static void add_path(Text *all, const char *path) {
    if (!path) return;
    size_t len = strlen(path);
    for (const char *line = all->data; line && *line;) {
        const char *end = strchrnul(line, '\n');
        if ((size_t)(end - line) == len && !strncmp(line, path, len)) return;
        line = *end ? end + 1 : end;
    }
    bloodcast_add(all, path);
    bloodcast_add(all, "\n");
}

// The desktops keep each app in a scope of its own, named after its desktop file. That tells what runs where windows
// can't be seen: "app-gnome-org.gnome.Nautilus-1234.scope", "app-flatpak-org.foo.Bar-99.scope",
// "app-org.kde.dolphin@abc.service".
static void each_scope(void (*found)(const char *id, const char *folder, void *data), void *data) {
    char *root = bloodcast_format("/sys/fs/cgroup/user.slice/user-%d.slice/user@%d.service/app.slice", (int)getuid(), (int)getuid());
    DIR *dir = opendir(root);
    for (struct dirent *e; dir && (e = readdir(dir));) {
        if (strncmp(e->d_name, "app-", 4)) continue;
        char id[256];
        size_t n = 0;
        for (const char *c = e->d_name + 4; *c && n < sizeof id - 1; c++) {
            unsigned code;
            if (c[0] == '\\' && c[1] == 'x' && sscanf(c + 2, "%2x", &code) == 1) id[n++] = (char)code, c += 3;
            else id[n++] = *c;
        }
        id[n] = 0;
        char *at = strrchr(id, '@'), *end = strstr(id, ".scope");
        if (at) *at = 0;
        else if (end) {
            *end = 0;
            char *dash = strrchr(id, '-');
            if (dash) *dash = 0;
        } else continue;
        // Whoever started it comes first.
        const char *name = id;
        for (const char *const *who = (const char *const[]){ "gnome-", "flatpak-", "omakey-", "KDE-", "cinnamon-", NULL }; *who; who++) if (!strncmp(name, *who, strlen(*who))) name += strlen(*who);
        char *folder = bloodcast_format("%s/%s", root, e->d_name);
        found(name, folder, data);
        free(folder);
    }
    if (dir) closedir(dir);
    free(root);
}

static void add_scope(const char *id, const char *folder, void *all) {
    (void)folder;
    const char *path = bloodcast_app_of(id);
    for (size_t i = 0; path && i < known_count; i++) if (known[i].path == path && known[i].hidden) path = NULL;
    add_path(all, path);
}

// The answer to `bloodcast_ask_around`, until it is taken.
static Text around;

static int by_text(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void answer_around(char *more) {
    Text all = {};
    char *rights = bloodcast_format("%d\t%llu\n", bloodcast_can_paste() ? 1 : 0, (unsigned long long)bloodcast_window_powers());
    bloodcast_add(&all, rights);
    free(rights);
    if (tops_open()) {
        for (size_t i = 0; i < top_count; i++) add_path(&all, bloodcast_app_of(tops[i].app));
    } else {
        size_t count;
        uint32_t *windows = x_windows(&count);
        for (size_t i = 0; i < count; i++) {
            char *class = x_class(windows[i]);
            add_path(&all, bloodcast_app_of(class));
            free(class);
        }
        free(windows);
        if (bloodcast_wl()) each_scope(add_scope, &all);
        char *names = bloodcast_wl() && bloodcast_kwin_apps() ? strdup(bloodcast_kwin_apps()) : NULL, *left = names;
        for (char *name; (name = strsep(&left, "\n"));) add_path(&all, bloodcast_app_of(name));
        free(names);
    }
    char *rest = more;
    for (char *path; (path = strsep(&rest, "\n"));) if (*path) add_path(&all, path);
    free(more);
    // Always in the same order, or the same apps look like others and the palette is drawn once more.
    char *paths[256], *after = strchr(all.data, '\n') + 1, *left = strdup(after);
    size_t n = 0;
    for (char *path = strtok_r(left, "\n", &rest); path && n < 256; path = strtok_r(NULL, "\n", &rest)) paths[n++] = path;
    qsort(paths, n, sizeof *paths, by_text);
    for (size_t i = 0; i < n; i++) after += sprintf(after, "%s\n", paths[i]);
    *after = 0;
    free(left);
    free(around.data);
    around = all;
    bloodcast_wake_loop();
}

static void ask_now(void *data) {
    (void)data;
    if (bloodcast_wl() && bloodcast_desktop() == DESKTOP_GNOME) bloodcast_gnome_apps(answer_around);
    else answer_around(NULL);
}

// Finds out, once the palette has its first picture, whether Omakey may paste into the app remembered by
// `bloodcast_front_app`, what it may do with windows, and which apps run. The answer comes through `bloodcast_around`.
void bloodcast_ask_around(void) { bloodcast_on_main(ask_now, NULL); }

// Writes that answer, once: a line with 1 when Omakey may paste, else 0, a tab and `bloodcast_window_powers`, then
// the desktop file of each running app. Returns the length, or 0 while there is nothing new. When `out` is too small it
// only returns the length.
uint64_t bloodcast_around(uint8_t *out, size_t cap) {
    size_t need = around.data ? strlen(around.data) : 0;
    if (!need || cap < need) return need;
    memcpy(out, around.data, need);
    free(around.data);
    around = (Text){};
    return need;
}

typedef struct { const char *path; int *ids; size_t count, most; } Processes;

static void add_process(const char *id, const char *folder, void *data) {
    Processes *p = data;
    const char *is = bloodcast_app_of(id);
    if (!is || strcmp(is, p->path)) return;
    char *list = bloodcast_format("%s/cgroup.procs", folder), *text = bloodcast_read_file(list, NULL);
    // Its first process started the others.
    int pid = text ? atoi(text) : 0;
    if (pid > 1 && p->count < p->most) p->ids[p->count++] = pid;
    free(list);
    free(text);
}

// The processes the desktop started for the app at `path`. Returns how many.
size_t bloodcast_processes_of(const char *path, int *ids, size_t most) {
    Processes p = { path, ids, 0, most };
    each_scope(add_process, &p);
    return p.count;
}

// Where the keyboard went when the palette lost it: 0 nowhere, 2 to another app or window. Linux takes it only for good.
uint64_t bloodcast_keys_went(void) {
    if (bloodcast_wl_places() || bloodcast_x_dismissed()) return 2;
    xcb_window_t window = x_active();
    return window && x_is_ours(window) ? 0 : 2;
}
