// Windows, keys and the pointer on Wayland. The palette is a surface of the layer shell, which KDE, the wlroots
// desktops, Hyprland, COSMIC and niri have and GNOME does not.
#include "settings.h"
#include "window.h"
#include "wayland-protocols.h"
#include <math.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>

typedef enum { AWAY, MEASURED, ASKED, READY } Stage;

typedef struct {
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    struct zxdg_toplevel_decoration_v1 *frame_by;
    struct wp_viewport *viewport;
    struct wp_fractional_scale_v1 *fraction;
    struct org_kde_kwin_blur *kde_blur;
    struct ext_background_effect_surface_v1 *effect;
    struct wl_callback *frame;
    struct wl_callback *landing; // the compositor is about to move the palette from `was` to `at`
    float was_x, was_y, at_x, at_y;
    float held_x, held_y, from_x, from_y; // where on it the left button was pressed, and where it was then
    bool lands; // that is in what gets committed next
    struct wl_output *output; // the display it opened on, where that is known
    Stage stage;
    float room_w, room_h; // the size of the display
    float sharp;  // how many pixels the desktop has for one of its points
    float shrink; // how many of those points are one of ours, which is 1 where there is room
    int32_t told_w, told_h;
    bool panel;
    bool in_front; // the desktop counts it as the window in use, which only one that is no panel is told
} WlWindow;

// What the seat has is only said once, so whoever asks for the seat first has it listened to.
static const struct wl_seat_listener seat_events;

typedef struct { uint32_t name, version; char *interface; } Global;
typedef struct {
    uint32_t name;
    struct wl_output *output;
    struct zxdg_output_v1 *place; // tells the next four
    char *title;
    int32_t x, y, w, h; // where it is among the others, in points
    int32_t px_w, px_h; // its pixels, before it is turned
    int32_t scale;      // in whole numbers
} Output;

static struct wl_display *display;
static struct wl_registry *registry;
static Global globals[128];
static int global_count;
static Output outputs[16];
static int output_count;

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct xdg_wm_base *wm_base;
static struct wp_viewporter *viewporter;
static struct wp_fractional_scale_manager_v1 *fractions;
static struct wl_seat *seat;

static struct wl_keyboard *board;
static struct wl_pointer *mouse;
static Keyboard keyboard;
static Window *typed_in, *pointed_at, *let_go; // the last one is where the keyboard just was
static uint64_t let_go_at;
static uint32_t serial, repeat_rate = 25, repeat_delay = 600, repeat_code;
static unsigned repeat_timer;
static double at_x, at_y;
static float wheel_x, wheel_y;
static bool wheel_fine;
// Clear surfaces behind the palette, one for each display, tell of a click on the bare desktop, which takes the keyboard
// from nobody. Sway takes it from a panel that stops insisting on it. So there the palette insists as long as it is open,
// and the clear surfaces are above all windows.
typedef struct { struct wl_surface *surface; struct zwlr_layer_surface_v1 *layer; struct wp_viewport *viewport; } Catcher;
static Catcher catchers[16];
static int catcher_count;
static bool insists, over_catcher;
static Window *caught; // the palette they are behind
// Sway hands the keyboard back at once when another window comes to the front. By then the palette is on its way out.
static bool turned_away;
static uint64_t eased_at; // when it stopped insisting
// Sway gives it to the list of an input method as well, when that comes through Xwayland, and has to be asked for it.
static bool asks_back;
static unsigned given_up; // the timer for that

struct wl_seat *bloodcast_wl_seat(void) {
    if (!seat && (seat = bloodcast_wl_bind(&wl_seat_interface, 8))) wl_seat_add_listener(seat, &seat_events, NULL);
    return seat;
}
uint32_t bloodcast_wl_serial(void) { return serial; }
Keyboard *bloodcast_wl_keyboard(void) { return &keyboard; }
struct wl_surface *bloodcast_wl_surface(void) { return typed_in ? ((WlWindow *)typed_in->own)->surface : NULL; }

static Window *window_with(struct wl_surface *surface) {
    for (Window **w = bloodcast_windows(); surface && *w; w++) if ((*w)->with == &bloodcast_wayland && ((WlWindow *)(*w)->own)->surface == surface) return *w;
    return NULL;
}

float bloodcast_wl_shrink(const Window *w) { return ((WlWindow *)w->own)->shrink; }
static float inside(const Window *w, double at) { return (float)at / bloodcast_wl_shrink(w) - w->margin_pt; }

static bool is_panel(const Window *w) { return w && ((WlWindow *)w->own)->panel; }

// --- Clicks elsewhere

static void on_catcher(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t at, uint32_t width, uint32_t height) {
    static struct wl_buffer *clear;
    Catcher *c = data;
    zwlr_layer_surface_v1_ack_configure(layer, at);
    if (!width || !height) return;
    if (!clear) {
        int fd = memfd_create("omakey-clear", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, 4)) { if (fd >= 0) close(fd); return; }
        struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, 4);
        clear = wl_shm_pool_create_buffer(pool, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
        close(fd);
    }
    if (c->viewport) wp_viewport_set_destination(c->viewport, (int32_t)width, (int32_t)height);
    wl_surface_attach(c->surface, clear, 0, 0);
    wl_surface_damage(c->surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(c->surface);
}
static void on_catcher_closed(void *data, struct zwlr_layer_surface_v1 *layer) { (void)data, (void)layer; }
static const struct zwlr_layer_surface_v1_listener catcher_events = { on_catcher, on_catcher_closed };

static void open_catchers(void) {
    caught = typed_in;
    if (catcher_count || !viewporter) return;
    for (int i = 0; i < output_count; i++) {
        Catcher *c = &catchers[catcher_count++];
        c->surface = wl_compositor_create_surface(compositor);
        c->viewport = wp_viewporter_get_viewport(viewporter, c->surface);
        c->layer = zwlr_layer_shell_v1_get_layer_surface(layer_shell, c->surface, outputs[i].output, insists ? ZWLR_LAYER_SHELL_V1_LAYER_TOP : ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "omakey-around");
        zwlr_layer_surface_v1_add_listener(c->layer, &catcher_events, c);
        zwlr_layer_surface_v1_set_anchor(c->layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_exclusive_zone(c->layer, -1);
        wl_surface_commit(c->surface);
    }
}

static void close_catchers(void) {
    caught = NULL;
    while (catcher_count) {
        Catcher *c = &catchers[--catcher_count];
        wp_viewport_destroy(c->viewport);
        zwlr_layer_surface_v1_destroy(c->layer);
        wl_surface_destroy(c->surface);
    }
    over_catcher = false;
}

static void turn_away(void) {
    if (!caught) return;
    turned_away = true;
    bloodcast_set_focus(caught, false);
}

void bloodcast_other_in_front(void) { if (insists && !asks_back) turn_away(); }

// --- The keyboard

static void stop_repeat(void) {
    bloodcast_cancel(repeat_timer);
    repeat_timer = 0;
}

static void repeat(void *unused) {
    (void)unused;
    repeat_timer = 0;
    if (!typed_in || !repeat_rate) return;
    repeat_timer = bloodcast_after(1000 / repeat_rate, repeat, NULL);
    bloodcast_key_down(typed_in, &keyboard, repeat_code, true);
}

static void on_keymap(void *data, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size) {
    (void)data, (void)k;
    char *text = format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 ? mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    if (text != MAP_FAILED) {
        if (!keyboard.context) keyboard.context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        struct xkb_keymap *map = xkb_keymap_new_from_string(keyboard.context, text, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
        struct xkb_state *state = map ? xkb_state_new(map) : NULL;
        if (state) bloodcast_keyboard_set(&keyboard, map, state);
        munmap(text, size);
    }
    close(fd);
}

static void on_enter(void *data, struct wl_keyboard *k, uint32_t at, struct wl_surface *surface, struct wl_array *keys) {
    (void)data, (void)k, (void)keys;
    serial = at;
    typed_in = window_with(surface);
    // Closed again already.
    if (typed_in && ((WlWindow *)typed_in->own)->stage == AWAY) typed_in = NULL;
    if (!typed_in) return;
    asks_back = false;
    if (turned_away && is_panel(typed_in)) return;
    bloodcast_set_focus(typed_in, true);
    WlWindow *own = typed_in->own;
    insists |= bloodcast_desktop() == DESKTOP_SWAY;
    if (own->layer) open_catchers();
    if (insists) return;
    // It had to have the keyboard at once. From here on a click elsewhere may take it away.
    if (own->layer && zwlr_layer_surface_v1_get_version(own->layer) >= ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND_SINCE_VERSION) {
        zwlr_layer_surface_v1_set_keyboard_interactivity(own->layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
        wl_surface_commit(own->surface);
        eased_at = bloodcast_now_ns();
    }
}

static void not_given_back(void *unused) {
    (void)unused;
    given_up = 0;
    if (!asks_back) return;
    asks_back = false;
    if (caught) bloodcast_set_focus(caught, false);
}

// Sway only looks at who insists when that changes. The window behind has the keyboard in between.
static void ask_back(Window *w) {
    WlWindow *own = w->own;
    asks_back = true;
    zwlr_layer_surface_v1_set_keyboard_interactivity(own->layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(own->surface);
    zwlr_layer_surface_v1_set_keyboard_interactivity(own->layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    wl_surface_commit(own->surface);
    bloodcast_cancel(given_up);
    given_up = bloodcast_after(300, not_given_back, NULL);
}

static void on_leave(void *data, struct wl_keyboard *k, uint32_t at, struct wl_surface *surface) {
    (void)data, (void)k, (void)at;
    stop_repeat();
    Window *w = window_with(surface);
    // One that was closed in the meantime has let go of it, and may be open anew.
    if (w != typed_in) return;
    typed_in = NULL;
    let_go = w;
    let_go_at = bloodcast_now_ns();
    if (is_panel(w) && !insists && ((WlWindow *)w->own)->stage == READY && bloodcast_now_ns() - eased_at < 100000000ull) {
        // Nobody can click that fast. This desktop is like Sway.
        insists = true;
        close_catchers();
        zwlr_layer_surface_v1_set_keyboard_interactivity(((WlWindow *)w->own)->layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
        wl_surface_commit(((WlWindow *)w->own)->surface);
        return;
    }
    if (w && insists && w == caught && !asks_back && bloodcast_method_writes(w)) return ask_back(w);
    // GNOME takes the keyboard for a moment to show what one writes with now. The palette stays.
    if (w && !((w->kind & WINDOW_KIND_MASK) == WINDOW_PANEL && ((WlWindow *)w->own)->in_front)) bloodcast_set_focus(w, false);
}

static void on_key(void *data, struct wl_keyboard *k, uint32_t at, uint32_t time, uint32_t key, uint32_t state) {
    (void)data, (void)k, (void)time;
    serial = at;
    uint32_t code = key + 8;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
        if (code == repeat_code) stop_repeat();
        if (typed_in) bloodcast_key_up(typed_in, &keyboard, code);
        return;
    }
    if (!typed_in) return;
    if (bloodcast_key_repeats(&keyboard, code) && repeat_rate) {
        stop_repeat();
        repeat_code = code;
        repeat_timer = bloodcast_after(repeat_delay, repeat, NULL);
    }
    bloodcast_key_down(typed_in, &keyboard, code, false);
}

static void on_modifiers(void *data, struct wl_keyboard *k, uint32_t at, uint32_t down, uint32_t latched, uint32_t locked, uint32_t group) {
    (void)data, (void)k, (void)at;
    if (keyboard.state) xkb_state_update_mask(keyboard.state, down, latched, locked, 0, 0, group);
}

static void on_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)data, (void)k;
    repeat_rate = rate > 0 ? (uint32_t)rate : 0;
    repeat_delay = delay > 0 ? (uint32_t)delay : 1;
}

static const struct wl_keyboard_listener keyboard_events = { on_keymap, on_enter, on_leave, on_key, on_modifiers, on_repeat };

// --- The pointer

static struct wp_cursor_shape_device_v1 *shape;
static struct wl_surface *shape_surface;
static struct wl_cursor_theme *shapes;
static int32_t shape_scale;
static uint32_t over_serial; // of when the pointer came, which it takes to change it

// The size and the look are the desktop's. Where it doesn't draw the pointer itself, we find both.
static void show_pointer(bool text) {
    static bool asked;
    static struct wp_cursor_shape_manager_v1 *by;
    if (!asked) by = bloodcast_wl_bind(&wp_cursor_shape_manager_v1_interface, 1);
    asked = true;
    if (!mouse) return;
    if (pointed_at && pointed_at->over_film) return wl_pointer_set_cursor(mouse, over_serial, NULL, 0, 0);
    if (by) {
        if (!shape) shape = wp_cursor_shape_manager_v1_get_pointer(by, mouse);
        return wp_cursor_shape_device_v1_set_shape(shape, over_serial, text ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    }
    int32_t scale = pointed_at ? (int32_t)ceilf(((WlWindow *)pointed_at->own)->sharp) : 1;
    if (!shapes || shape_scale != scale) {
        if (shapes) wl_cursor_theme_destroy(shapes);
        const char *name = getenv("XCURSOR_THEME"), *size = getenv("XCURSOR_SIZE");
        if (!name || !*name) name = bloodcast_setting("cursor-theme");
        if (!size || !*size) size = bloodcast_setting("cursor-size");
        int points = size ? atoi(size) : 0;
        shapes = wl_cursor_theme_load(name, (points > 0 ? points : 24) * scale, shm);
        shape_scale = scale;
    }
    static const char *const names[2][3] = { { "default", "left_ptr", "arrow" }, { "text", "xterm", "ibeam" } };
    struct wl_cursor *found = NULL;
    for (int i = 0; shapes && i < 3 && !found; i++) found = wl_cursor_theme_get_cursor(shapes, names[text][i]);
    if (!found) return;
    struct wl_cursor_image *image = found->images[0];
    if (!shape_surface) shape_surface = wl_compositor_create_surface(compositor);
    wl_surface_set_buffer_scale(shape_surface, scale);
    wl_surface_attach(shape_surface, wl_cursor_image_get_buffer(image), 0, 0);
    wl_surface_damage(shape_surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(shape_surface);
    wl_pointer_set_cursor(mouse, over_serial, shape_surface, (int32_t)image->hotspot_x / scale, (int32_t)image->hotspot_y / scale);
}

static void point(Window *w, uint32_t kind, uint32_t mods) {
    bloodcast_push_point(w, kind, bloodcast_keyboard_mods(&keyboard) | mods, inside(w, at_x), inside(w, at_y));
}

static void on_over(void *data, struct wl_pointer *p, uint32_t at, struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y) {
    (void)data, (void)p;
    pointed_at = window_with(surface);
    over_catcher = false;
    for (int i = 0; i < catcher_count; i++) over_catcher |= catchers[i].surface == surface;
    at_x = wl_fixed_to_double(x);
    at_y = wl_fixed_to_double(y);
    over_serial = at;
    if (pointed_at) bloodcast_over(pointed_at, true, inside(pointed_at, at_x), inside(pointed_at, at_y));
    show_pointer(pointed_at && pointed_at->over_text);
    // Having been opened under a pointer that rests is no move.
}

static void on_gone(void *data, struct wl_pointer *p, uint32_t at, struct wl_surface *surface) {
    (void)data, (void)p, (void)at, (void)surface;
    if (pointed_at) bloodcast_over(pointed_at, false, 0, 0);
    pointed_at = NULL;
    over_catcher = false;
}

// While the button is down, KWin and others count the pointer's points from where the palette is by now, Sway and others
// from where it was when it was pressed. So from the first step on this adds up how far the pointer goes, which nearly all
// of them tell too.
static struct zwp_relative_pointer_v1 *travels;
static bool travel_told;
static float hand_x, hand_y; // where the pointer is on the palette's display, in our points

// The pointer stops where the displays end, whatever the hand does.
static void stop_hand(const WlWindow *own) {
    const Output *on = NULL;
    for (int i = 0; i < output_count; i++) if (outputs[i].output == own->output) on = &outputs[i];
    float left = 0, top = 0, right = own->room_w, bottom = own->room_h;
    for (int i = 0; on && i < output_count; i++) {
        const Output *o = &outputs[i];
        left = fminf(left, (float)(o->x - on->x) / own->shrink);
        top = fminf(top, (float)(o->y - on->y) / own->shrink);
        right = fmaxf(right, (float)(o->x + o->w - on->x) / own->shrink);
        bottom = fmaxf(bottom, (float)(o->y + o->h - on->y) / own->shrink);
    }
    hand_x = fmaxf(left, fminf(hand_x, right));
    hand_y = fmaxf(top, fminf(hand_y, bottom));
}

static void on_travel(void *window, struct zwp_relative_pointer_v1 *p, uint32_t high, uint32_t low, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t raw_x, wl_fixed_t raw_y) {
    (void)p, (void)high, (void)low, (void)raw_x, (void)raw_y;
    const WlWindow *own = ((Window *)window)->own;
    travel_told = true;
    hand_x += (float)wl_fixed_to_double(dx) / own->shrink;
    hand_y += (float)wl_fixed_to_double(dy) / own->shrink;
    stop_hand(own);
}
static const struct zwp_relative_pointer_v1_listener travel_events = { on_travel };

static void end_travel(void) {
    if (travels) zwp_relative_pointer_v1_destroy(travels);
    travels = NULL;
}

static void begin_travel(Window *w) {
    static struct zwp_relative_pointer_manager_v1 *all;
    if (!all) all = bloodcast_wl_bind(&zwp_relative_pointer_manager_v1_interface, 1);
    end_travel();
    travel_told = false;
    if (all && (travels = zwp_relative_pointer_manager_v1_get_relative_pointer(all, mouse))) zwp_relative_pointer_v1_add_listener(travels, &travel_events, w);
}

// Moves the palette along with the pointer. Another display would take another window, so it stays on this one.
static void go_along(Window *w) {
    WlWindow *own = w->own;
    bool still = !own->landing && !own->lands && own->at_x == own->from_x && own->at_y == own->from_y;
    if (still || !travel_told) {
        // A virtual machine's pointer goes to a place and not by a way. Until the compositor has the palette where it was
        // sent last, KWin counts from the place before.
        bool now = bloodcast_desktop() == DESKTOP_KDE;
        hand_x = inside(w, at_x) + (!now ? own->from_x : own->landing ? own->was_x : own->at_x);
        hand_y = inside(w, at_y) + (!now ? own->from_y : own->landing ? own->was_y : own->at_y);
    }
    float x = fmaxf(0, fminf(hand_x - own->held_x, own->room_w - w->w_pt)), y = fmaxf(0, fminf(hand_y - own->held_y, own->room_h - w->h_pt));
    // Only to whole points of the desktop, which is all that a margin can be.
    bloodcast_carry_to(w, roundf(x * own->shrink) / own->shrink, roundf(y * own->shrink) / own->shrink);
}

static bool went_on;
static void on_frame(void *data, struct wl_pointer *p);

static void on_move(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
    (void)data, (void)p, (void)time;
    at_x = wl_fixed_to_double(x);
    at_y = wl_fixed_to_double(y);
    if (!pointed_at) return;
    if (bloodcast_carries(pointed_at)) {
        // How far it went comes along with this, but not always before it.
        went_on = true;
        if (wl_pointer_get_version(p) < WL_POINTER_FRAME_SINCE_VERSION) on_frame(data, p);
        return;
    }
    point(pointed_at, EV_MOVE, 0);
    bloodcast_over(pointed_at, true, inside(pointed_at, at_x), inside(pointed_at, at_y));
}

static void on_button(void *data, struct wl_pointer *p, uint32_t at, uint32_t time, uint32_t which, uint32_t state) {
    (void)data, (void)p, (void)time;
    serial = at;
    enum { LEFT = 0x110, RIGHT = 0x111, MIDDLE = 0x112 };
    if (over_catcher && state == WL_POINTER_BUTTON_STATE_PRESSED) return turn_away();
    if (!pointed_at || which < LEFT || which > MIDDLE) return;
    if (which == LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED) {
        WlWindow *own = pointed_at->own;
        own->held_x = inside(pointed_at, at_x);
        own->held_y = inside(pointed_at, at_y);
        if (own->layer) begin_travel(pointed_at);
    }
    if (which == LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) end_travel();
    point(pointed_at, state == WL_POINTER_BUTTON_STATE_PRESSED ? EV_DOWN : EV_UP, which == RIGHT ? BUTTON_RIGHT : which == MIDDLE ? BUTTON_MIDDLE : 0);
}

// A notch of a wheel is ten or fifteen here, and 48 for Blood. A finger moves things by as much as it moved.
static void on_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)data, (void)p, (void)time;
    float by = -(float)wl_fixed_to_double(value);
    if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) wheel_x += by;
    else wheel_y += by;
}

static void on_frame(void *data, struct wl_pointer *p) {
    (void)data, (void)p;
    if (went_on && pointed_at && bloodcast_carries(pointed_at)) go_along(pointed_at);
    went_on = false;
    if (pointed_at && (wheel_x != 0 || wheel_y != 0)) {
        point(pointed_at, EV_MOVE, 0);
        bloodcast_push_wheel(pointed_at, bloodcast_keyboard_mods(&keyboard) | (wheel_fine ? WHEEL_PRECISE : 0), wheel_x, wheel_y);
    }
    wheel_x = wheel_y = 0;
    wheel_fine = false;
}

static void on_source(void *data, struct wl_pointer *p, uint32_t source) {
    (void)data, (void)p;
    wheel_fine = source == WL_POINTER_AXIS_SOURCE_FINGER || source == WL_POINTER_AXIS_SOURCE_CONTINUOUS;
}

static void on_stop(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis) { (void)data, (void)p, (void)time, (void)axis; }

static float notch_x, notch_y;
static void notches(uint32_t axis, float count) {
    if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) notch_x = -count * 48.0f;
    else notch_y = -count * 48.0f;
}
static void on_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t count) { (void)data, (void)p; notches(axis, (float)count); }
static void on_value120(void *data, struct wl_pointer *p, uint32_t axis, int32_t count) { (void)data, (void)p; notches(axis, (float)count / 120.0f); }

static void on_whole_frame(void *data, struct wl_pointer *p) {
    if (notch_x != 0) wheel_x = notch_x;
    if (notch_y != 0) wheel_y = notch_y;
    notch_x = notch_y = 0;
    on_frame(data, p);
}

static const struct wl_pointer_listener pointer_events = {
    .enter = on_over, .leave = on_gone, .motion = on_move, .button = on_button, .axis = on_axis, .frame = on_whole_frame,
    .axis_source = on_source, .axis_stop = on_stop, .axis_discrete = on_discrete, .axis_value120 = on_value120,
};

static void on_capabilities(void *data, struct wl_seat *s, uint32_t can) {
    (void)data;
    if (can & WL_SEAT_CAPABILITY_KEYBOARD && !board) {
        board = wl_seat_get_keyboard(s);
        wl_keyboard_add_listener(board, &keyboard_events, NULL);
    } else if (!(can & WL_SEAT_CAPABILITY_KEYBOARD) && board) {
        stop_repeat();
        wl_keyboard_destroy(board);
        board = NULL;
        typed_in = NULL;
        // The last keyboard is gone, say a wireless one that fell asleep. That is not the user going elsewhere.
        for (Window **w = bloodcast_windows(); *w; w++) if (*w == let_go && (*w)->visible && bloodcast_now_ns() - let_go_at < 50000000ull) bloodcast_set_focus(*w, true);
        let_go = NULL;
    }
    if (can & WL_SEAT_CAPABILITY_POINTER && !mouse) {
        mouse = wl_seat_get_pointer(s);
        wl_pointer_add_listener(mouse, &pointer_events, NULL);
    } else if (!(can & WL_SEAT_CAPABILITY_POINTER) && mouse) {
        if (shape) wp_cursor_shape_device_v1_destroy(shape);
        shape = NULL;
        wl_pointer_destroy(mouse);
        mouse = NULL;
        pointed_at = NULL;
    }
}

static void on_seat_name(void *data, struct wl_seat *s, const char *name) { (void)data, (void)s, (void)name; }
static const struct wl_seat_listener seat_events = { on_capabilities, on_seat_name };

// --- Displays

static void on_geometry(void *data, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t sub, const char *make, const char *model, int32_t turn) {
    (void)data, (void)o, (void)x, (void)y, (void)w, (void)h, (void)sub, (void)make, (void)model, (void)turn;
}
static void on_mode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t rate) {
    (void)data, (void)rate;
    for (int i = 0; i < output_count; i++) if (outputs[i].output == o && flags & WL_OUTPUT_MODE_CURRENT) outputs[i].px_w = w, outputs[i].px_h = h;
}
static void on_done(void *data, struct wl_output *o) { (void)data, (void)o; }
static void on_scale(void *data, struct wl_output *o, int32_t scale) {
    (void)data;
    for (int i = 0; i < output_count; i++) if (outputs[i].output == o) outputs[i].scale = scale;
}
static void on_name(void *data, struct wl_output *o, const char *name) {
    (void)data;
    for (int i = 0; i < output_count; i++) {
        if (outputs[i].output != o) continue;
        free(outputs[i].title);
        outputs[i].title = strdup(name);
    }
}
static void on_words(void *data, struct wl_output *o, const char *words) { (void)data, (void)o, (void)words; }
static const struct wl_output_listener output_events = { on_geometry, on_mode, on_done, on_scale, on_name, on_words };

static void on_place(void *data, struct zxdg_output_v1 *place, int32_t x, int32_t y) {
    (void)data;
    for (int i = 0; i < output_count; i++) if (outputs[i].place == place) outputs[i].x = x, outputs[i].y = y;
}
static void on_logical_size(void *data, struct zxdg_output_v1 *place, int32_t w, int32_t h) {
    (void)data;
    for (int i = 0; i < output_count; i++) if (outputs[i].place == place) outputs[i].w = w, outputs[i].h = h;
}
static void on_place_done(void *data, struct zxdg_output_v1 *place) { (void)data, (void)place; }
static void on_place_words(void *data, struct zxdg_output_v1 *place, const char *words) { (void)data, (void)place, (void)words; }
static const struct zxdg_output_v1_listener place_events = { on_place, on_logical_size, on_place_done, on_place_words, on_place_words };

static void ask_places(void) {
    static struct zxdg_output_manager_v1 *places;
    if (!places) places = bloodcast_wl_bind(&zxdg_output_manager_v1_interface, 2);
    for (int i = 0; places && i < output_count; i++) {
        if (!outputs[i].place) zxdg_output_v1_add_listener(outputs[i].place = zxdg_output_manager_v1_get_xdg_output(places, outputs[i].output), &place_events, NULL);
    }
}

void bloodcast_wl_origin(const Window *w, float *x, float *y) {
    for (int i = 0; i < output_count; i++) if (outputs[i].output == ((WlWindow *)w->own)->output) *x += (float)outputs[i].x, *y += (float)outputs[i].y;
}

// --- The server

static void on_ping(void *data, struct xdg_wm_base *base, uint32_t at) {
    (void)data;
    xdg_wm_base_pong(base, at);
}
static const struct xdg_wm_base_listener base_events = { on_ping };

static void on_global(void *data, struct wl_registry *r, uint32_t name, const char *interface, uint32_t version) {
    (void)data;
    if (global_count < 128) globals[global_count++] = (Global){ name, version, strdup(interface) };
    if (strcmp(interface, wl_output_interface.name) || output_count == 16) return;
    struct wl_output *o = wl_registry_bind(r, name, &wl_output_interface, version < 4 ? version : 4);
    outputs[output_count++] = (Output){ .name = name, .output = o, .scale = 1 };
    wl_output_add_listener(o, &output_events, NULL);
}

static void on_global_gone(void *data, struct wl_registry *r, uint32_t name) {
    (void)data, (void)r;
    for (int i = 0; i < global_count; i++) {
        if (globals[i].name != name) continue;
        free(globals[i].interface);
        globals[i] = globals[--global_count];
        break;
    }
    for (int i = 0; i < output_count; i++) {
        if (outputs[i].name != name) continue;
        if (outputs[i].place) zxdg_output_v1_destroy(outputs[i].place);
        if (wl_output_get_version(outputs[i].output) >= WL_OUTPUT_RELEASE_SINCE_VERSION) wl_output_release(outputs[i].output);
        else wl_output_destroy(outputs[i].output);
        free(outputs[i].title);
        outputs[i] = outputs[--output_count];
        break;
    }
}
static const struct wl_registry_listener registry_events = { on_global, on_global_gone };

void *bloodcast_wl_bind_as(const char *name, const struct wl_interface *interface, uint32_t version) {
    if (!bloodcast_wl()) return NULL;
    for (int i = 0; i < global_count; i++) {
        if (strcmp(globals[i].interface, name)) continue;
        if (globals[i].version < version) version = globals[i].version;
        return wl_proxy_marshal_flags((struct wl_proxy *)registry, WL_REGISTRY_BIND, interface, version, 0, globals[i].name, name, version, NULL);
    }
    return NULL;
}

void *bloodcast_wl_bind(const struct wl_interface *interface, uint32_t version) { return bloodcast_wl_bind_as(interface->name, interface, version); }

static void over(void) {
    // The session has ended, or the compositor found fault with us.
    const struct wl_interface *in = NULL;
    uint32_t id, code = wl_display_get_protocol_error(display, &in, &id);
    if (in) fprintf(stderr, "bloodcast: Wayland says no: %s, error %u\n", in->name, code);
    exit(in ? 1 : 0);
}

static bool turn(void) {
    int n = wl_display_dispatch_pending(display);
    if (n < 0 || (wl_display_flush(display) < 0 && wl_display_get_error(display))) over();
    return n > 0;
}

static void readable(void *unused) {
    (void)unused;
    while (wl_display_prepare_read(display)) if (wl_display_dispatch_pending(display) < 0) over();
    if (wl_display_read_events(display) < 0) over();
    turn();
}

// Waits until `done` says so, for a compositor that answers in a moment or not at all.
static bool wait_for(const Stage *at, Stage stage, uint64_t ms) {
    uint64_t until = bloodcast_now_ns() + ms * 1000000;
    while (*at < stage) {
        while (wl_display_prepare_read(display)) if (wl_display_dispatch_pending(display) < 0) over();
        if (*at >= stage) {
            wl_display_cancel_read(display);
            break;
        }
        wl_display_flush(display);
        uint64_t now = bloodcast_now_ns();
        struct pollfd on = { wl_display_get_fd(display), POLLIN, 0 };
        if (now >= until || poll(&on, 1, (int)((until - now) / 1000000) + 1) <= 0) {
            wl_display_cancel_read(display);
            return false;
        }
        if (wl_display_read_events(display) < 0) over();
        turn();
    }
    return true;
}

struct wl_display *bloodcast_wl(void) {
    static bool tried;
    if (tried) return display;
    tried = true;
    const char *name = getenv("WAYLAND_DISPLAY");
    if ((!name || !*name) && !getenv("WAYLAND_SOCKET")) return NULL;
    struct wl_display *made = wl_display_connect(NULL);
    if (!made) return NULL;
    display = made;
    registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_events, NULL);
    wl_display_roundtrip(display);
    bloodcast_watch(wl_display_get_fd(display), readable, NULL);
    bloodcast_each_turn(turn);
    return display;
}

// Whether windows can be opened here and put where they belong.
bool bloodcast_wl_places(void) {
    static int can = -1;
    if (can >= 0) return can;
    can = 0;
    if (!bloodcast_wl()) return false;
    layer_shell = bloodcast_wl_bind(&zwlr_layer_shell_v1_interface, 4);
    // Without it a desktop is asked through Xwayland, which knows how to do all but the scaling.
    if (!layer_shell && bloodcast_x()) return false;
    compositor = bloodcast_wl_bind(&wl_compositor_interface, 4);
    shm = bloodcast_wl_bind(&wl_shm_interface, 1);
    wm_base = bloodcast_wl_bind(&xdg_wm_base_interface, 5);
    viewporter = bloodcast_wl_bind(&wp_viewporter_interface, 1);
    fractions = bloodcast_wl_bind(&wp_fractional_scale_manager_v1_interface, 1);
    if (!compositor || !shm || !wm_base || !bloodcast_wl_seat()) return false;
    xdg_wm_base_add_listener(wm_base, &base_events, NULL);
    ask_places();
    // The seat tells of its keyboard, and that of its keys.
    wl_display_roundtrip(display);
    wl_display_roundtrip(display);
    return can = 1;
}

// --- Windows

static int32_t whole(const Window *w, float pt) { return (int32_t)lroundf((pt + 2 * w->margin_pt) * bloodcast_wl_shrink(w)); }

static void rescale(Window *w, float sharp) {
    WlWindow *own = w->own;
    if (sharp <= 0) return;
    own->sharp = sharp;
    if (sharp * own->shrink == w->scale) return;
    bloodcast_window_sized(w, w->w_pt, w->h_pt, sharp * own->shrink);
    if (!own->viewport) wl_surface_set_buffer_scale(own->surface, (int32_t)sharp);
}

static void make_room(Window *w, float room_w, float room_h) {
    WlWindow *own = w->own;
    own->shrink = own->viewport ? bloodcast_shrink(w, room_w, room_h, false) : 1;
    own->room_w = room_w / own->shrink;
    own->room_h = room_h / own->shrink;
    rescale(w, own->sharp);
}

static void on_layer_configure(void *window, struct zwlr_layer_surface_v1 *layer, uint32_t at, uint32_t width, uint32_t height) {
    Window *w = window;
    WlWindow *own = w->own;
    zwlr_layer_surface_v1_ack_configure(layer, at);
    if (own->stage == AWAY) {
        make_room(w, (float)width, (float)height);
        own->stage = MEASURED;
    } else if (own->stage == ASKED) own->stage = READY;
}

static void on_layer_closed(void *window, struct zwlr_layer_surface_v1 *layer) {
    (void)layer;
    Window *w = window;
    // Its display is gone.
    bloodcast_push(w, (HostEvent){ .kind = EV_BLUR });
    bloodcast_wake_loop();
}
static const struct zwlr_layer_surface_v1_listener layer_events = { on_layer_configure, on_layer_closed };

static void on_xdg_configure(void *window, struct xdg_surface *xdg, uint32_t at) {
    Window *w = window;
    WlWindow *own = w->own;
    xdg_surface_ack_configure(xdg, at);
    if (own->told_w > 0 && own->told_h > 0) bloodcast_window_sized(w, (float)own->told_w / own->shrink, (float)own->told_h / own->shrink, w->scale);
    own->stage = READY;
    w->with->resize(w);
}
static const struct xdg_surface_listener xdg_events = { on_xdg_configure };

static void on_top_configure(void *window, struct xdg_toplevel *top, int32_t width, int32_t height, struct wl_array *states) {
    (void)top;
    Window *w = window;
    WlWindow *own = w->own;
    own->told_w = width;
    own->told_h = height;
    own->in_front = false;
    uint32_t *state;
    wl_array_for_each(state, states) own->in_front |= *state == XDG_TOPLEVEL_STATE_ACTIVATED;
    if (!own->in_front && typed_in != w) bloodcast_set_focus(w, false);
}
static void on_top_close(void *window, struct xdg_toplevel *top) {
    (void)top;
    bloodcast_push(window, (HostEvent){ .kind = EV_QUIT });
    bloodcast_wake_loop();
}
static void on_top_bounds(void *window, struct xdg_toplevel *top, int32_t width, int32_t height) {
    (void)top;
    Window *w = window;
    if (width > 0 && height > 0 && ((WlWindow *)w->own)->stage != READY) make_room(w, (float)width, (float)height);
}
// What the desktop does with a window. One that never says so is an old one, and does it all.
static bool folds = true;
static void on_top_can(void *window, struct xdg_toplevel *top, struct wl_array *what) {
    (void)window, (void)top;
    folds = false;
    for (const uint32_t *w = what->data; (const char *)w < (const char *)what->data + what->size; w++) if (*w == XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE) folds = true;
}
static const struct xdg_toplevel_listener top_events = { on_top_configure, on_top_close, on_top_bounds, on_top_can };

static Output *output_of(const struct wl_output *o) {
    for (int i = 0; o && i < output_count; i++) if (outputs[i].output == o) return &outputs[i];
    return NULL;
}

static void on_fraction(void *window, struct wp_fractional_scale_v1 *f, uint32_t scale) {
    (void)f;
    rescale(window, (float)scale / 120.0f);
}
static const struct wp_fractional_scale_v1_listener fraction_events = { on_fraction };

static void on_surface_enter(void *window, struct wl_surface *s, struct wl_output *o) {
    (void)s;
    Output *on = output_of(o);
    if (on && !((WlWindow *)((Window *)window)->own)->fraction) rescale(window, (float)on->scale);
}
static void on_surface_leave(void *window, struct wl_surface *s, struct wl_output *o) { (void)window, (void)s, (void)o; }
static const struct wl_surface_listener surface_events = { .enter = on_surface_enter, .leave = on_surface_leave };

static struct wl_output *entered;
static Stage probe_stage;
static void on_probe_enter(void *data, struct wl_surface *s, struct wl_output *o) {
    (void)data, (void)s;
    entered = o;
    probe_stage = READY;
}
static const struct wl_surface_listener probe_events = { .enter = on_probe_enter, .leave = on_surface_leave };

// The display that the next window opens on. The compositor only tells that of a surface that is there, so among several
// displays a clear one of a single point goes ahead.
static void find_output(Window *w) {
    WlWindow *own = w->own;
    own->output = output_count == 1 ? outputs[0].output : NULL;
    if (output_count > 1 && layer_shell) {
        Catcher probe = { .surface = wl_compositor_create_surface(compositor) };
        probe_stage = AWAY;
        wl_surface_add_listener(probe.surface, &probe_events, NULL);
        probe.layer = zwlr_layer_shell_v1_get_layer_surface(layer_shell, probe.surface, NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "omakey-around");
        zwlr_layer_surface_v1_add_listener(probe.layer, &catcher_events, &probe);
        zwlr_layer_surface_v1_set_size(probe.layer, 1, 1);
        wl_surface_commit(probe.surface);
        if (wait_for(&probe_stage, READY, 60)) own->output = entered;
        zwlr_layer_surface_v1_destroy(probe.layer);
        wl_surface_destroy(probe.surface);
    }
    // Drawn as sharp as that one is from the first picture on. KWin tells how sharp that is once the window is there, and
    // Sway not at all when it was on another display before.
    Output *on = output_of(own->output);
    ask_places();
    if (on && on->place && !on->w) wl_display_roundtrip(display);
    float points = on ? fmaxf((float)on->w, (float)on->h) : 0, pixels = on ? fmaxf((float)on->px_w, (float)on->px_h) : 0;
    if (on && !own->fraction) rescale(w, (float)on->scale);
    else if (points > 0 && pixels > 0) rescale(w, roundf(pixels / points * 120) / 120);
}

static void open_layer(Window *w) {
    WlWindow *own = w->own;
    find_output(w);
    own->layer = zwlr_layer_shell_v1_get_layer_surface(layer_shell, own->surface, own->output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "omakey");
    zwlr_layer_surface_v1_add_listener(own->layer, &layer_events, w);
    // Places count from the edge of the whole display. How much of it a bar takes is told, but not on which side.
    zwlr_layer_surface_v1_set_exclusive_zone(own->layer, -1);
    own->stage = AWAY;
}

// Asks for a window as large as the display, to learn how large that is. Nothing is drawn in it.
static bool measure(Window *w) {
    WlWindow *own = w->own;
    if (own->stage != AWAY) return true;
    if (!own->layer) open_layer(w);
    zwlr_layer_surface_v1_set_size(own->layer, 0, 0);
    zwlr_layer_surface_v1_set_anchor(own->layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    wl_surface_commit(own->surface);
    return wait_for(&own->stage, MEASURED, 400);
}

static bool wl_display_of(Window *w, bool at_pointer, DisplayMetrics *out) {
    (void)at_pointer; // The compositor opens it on the display in use.
    WlWindow *own = w->own;
    if (!own->panel || !measure(w)) return false;
    *out = (DisplayMetrics){ .frame = { 0, 0, own->room_w, own->room_h }, .visible = { 0, 0, own->room_w, own->room_h }, .scale = w->scale, .flags = DISPLAY_IS_PRIMARY };
    return true;
}

// A region with round corners, in points of the surface.
static struct wl_region *round_region(int32_t x, int32_t y, int32_t width, int32_t height, int32_t r) {
    struct wl_region *region = wl_compositor_create_region(compositor);
    wl_region_add(region, x, y + r, width, height - 2 * r);
    for (int32_t i = 0; i < r; i++) {
        double up = r - i - 0.5;
        int32_t in = (int32_t)lround(r - sqrt(r * (double)r - up * up));
        wl_region_add(region, x + in, y + i, width - 2 * in, 1);
        wl_region_add(region, x + in, y + height - 1 - i, width - 2 * in, 1);
    }
    return region;
}

static struct wl_region *panel_region(const Window *w) {
    float by = bloodcast_wl_shrink(w);
    int32_t m = (int32_t)lroundf(w->margin_pt * by);
    return round_region(m, m, (int32_t)lroundf(w->w_pt * by), (int32_t)lroundf(w->h_pt * by), (int32_t)ceilf(fmaxf(w->look.panel_radius * by, 0)));
}

static void fit(Window *w);

static bool can_blur; // The user can turn it off in the desktop's settings.

static void on_effects(void *data, struct ext_background_effect_manager_v1 *m, uint32_t flags) {
    (void)data, (void)m;
    can_blur = flags & 1u;
    for (Window **w = bloodcast_windows(); *w; w++) {
        Stage stage = (*w)->with == &bloodcast_wayland ? ((WlWindow *)(*w)->own)->stage : AWAY;
        // The first answer comes while the first window is on its way.
        if (stage == ASKED || stage == READY) fit(*w);
        if (stage == READY) bloodcast_draw_again(*w);
    }
}
static const struct ext_background_effect_manager_v1_listener EFFECTS = { on_effects };

// Has the compositor blur what lies behind the panel, where it knows how.
static void blur(Window *w, struct wl_region *region) {
    static struct ext_background_effect_manager_v1 *effects;
    static struct org_kde_kwin_blur_manager *kde;
    static bool tried;
    WlWindow *own = w->own;
    if (!tried) {
        tried = true;
        effects = bloodcast_wl_bind(&ext_background_effect_manager_v1_interface, 1);
        if (effects) ext_background_effect_manager_v1_add_listener(effects, &EFFECTS, NULL);
        else kde = bloodcast_wl_bind(&org_kde_kwin_blur_manager_interface, 1);
    }
    bool want = w->gpu && bloodcast_gpu_wants_blur(w->gpu);
    if (effects) {
        if (!own->effect && want) own->effect = ext_background_effect_manager_v1_get_background_effect(effects, own->surface);
        if (own->effect) ext_background_effect_surface_v1_set_blur_region(own->effect, want ? region : NULL);
    } else if (kde && want) {
        if (!own->kde_blur) own->kde_blur = org_kde_kwin_blur_manager_create(kde, own->surface);
        org_kde_kwin_blur_set_region(own->kde_blur, region);
        org_kde_kwin_blur_commit(own->kde_blur);
    } else if (own->kde_blur) {
        org_kde_kwin_blur_manager_unset(kde, own->surface);
        org_kde_kwin_blur_release(own->kde_blur);
        own->kde_blur = NULL;
    }
    bool does = want && (effects ? can_blur : kde != NULL);
    if (w->gpu && does != w->look.blurs) {
        w->look.blurs = does;
        bloodcast_gpu_look(w->gpu, &w->look);
    }
}

// Tells the glass where it is, as far as that is known.
void bloodcast_wl_place(Window *w) {
    const WlWindow *own = w->own;
    // Where a window that isn't a layer goes is not said. Most put a dialog in the middle.
    const Output *on = output_of(own->output);
    if (w->gpu) bloodcast_gpu_place(w->gpu, on ? on->title : NULL, own->layer || w->told ? w->x : UNTOLD, own->layer || w->told ? w->y : UNTOLD, own->shrink);
}

static void fit(Window *w) {
    WlWindow *own = w->own;
    int32_t width = whole(w, w->w_pt), height = whole(w, w->h_pt), m = (int32_t)lroundf(w->margin_pt * own->shrink);
    if (own->viewport) wp_viewport_set_destination(own->viewport, width, height);
    else wl_surface_set_buffer_scale(own->surface, (int32_t)w->scale);
    struct wl_region *region = panel_region(w);
    // Clicks beside the panel, on its shadow, go to what is below.
    wl_surface_set_input_region(own->surface, region);
    blur(w, region);
    wl_region_destroy(region);
    if (own->layer) {
        if (own->stage == READY && (own->at_x != w->x || own->at_y != w->y)) {
            // One that is under way already has the pointer's points count from the last place still.
            if (!own->landing) own->was_x = own->at_x, own->was_y = own->at_y;
            own->lands = true;
        }
        own->at_x = w->x;
        own->at_y = w->y;
        w->shifted = false;
        zwlr_layer_surface_v1_set_size(own->layer, (uint32_t)width, (uint32_t)height);
        zwlr_layer_surface_v1_set_anchor(own->layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
        zwlr_layer_surface_v1_set_margin(own->layer, (int32_t)lroundf(w->y * own->shrink) - m, 0, 0, (int32_t)lroundf(w->x * own->shrink) - m);
    } else if (own->top) {
        xdg_surface_set_window_geometry(own->xdg, m, m, width - 2 * m, height - 2 * m);
        xdg_toplevel_set_min_size(own->top, (int32_t)(w->min_w * own->shrink), (int32_t)(w->min_h * own->shrink));
        bool fixed = w->min_w >= w->w_pt && w->min_h >= w->h_pt;
        xdg_toplevel_set_max_size(own->top, fixed ? width - 2 * m : 0, fixed ? height - 2 * m : 0);
    }
    bloodcast_wl_place(w);
}

static bool wl_open(Window *w) {
    WlWindow *own = calloc(1, sizeof *own);
    if (!own) return false;
    own->panel = (w->kind & WINDOW_KIND_MASK) == WINDOW_PANEL && layer_shell;
    own->surface = wl_compositor_create_surface(compositor);
    wl_surface_add_listener(own->surface, &surface_events, w);
    if (viewporter) own->viewport = wp_viewporter_get_viewport(viewporter, own->surface);
    if (viewporter && fractions) {
        own->fraction = wp_fractional_scale_manager_v1_get_fractional_scale(fractions, own->surface);
        wp_fractional_scale_v1_add_listener(own->fraction, &fraction_events, w);
    }
    w->own = own;
    w->on.kind = BLOODCAST_GPU_WAYLAND;
    w->on.display = display;
    w->on.surface = own->surface;
    w->on.alpha = true;
    w->margin_pt = w->kind & WINDOW_STAGE ? 0 : (w->kind & WINDOW_KIND_MASK) == WINDOW_PANEL ? PANEL_SHADOW_PT : SHADOW_PT;
    w->scale = own->sharp = output_count ? (float)outputs[0].scale : 1.0f;
    own->shrink = 1;
    return true;
}

static void drop_role(WlWindow *own) {
    end_travel();
    if (own->frame) wl_callback_destroy(own->frame);
    if (own->landing) wl_callback_destroy(own->landing);
    if (own->layer) zwlr_layer_surface_v1_destroy(own->layer);
    if (own->frame_by) zxdg_toplevel_decoration_v1_destroy(own->frame_by);
    if (own->top) xdg_toplevel_destroy(own->top);
    if (own->xdg) xdg_surface_destroy(own->xdg);
    own->frame = own->landing = NULL;
    own->lands = false;
    own->layer = NULL;
    own->frame_by = NULL;
    own->top = NULL;
    own->xdg = NULL;
    own->stage = AWAY;
}

static void wl_close(Window *w) {
    WlWindow *own = w->own;
    if (typed_in == w) typed_in = NULL;
    if (pointed_at == w) pointed_at = NULL;
    if (own->panel) close_catchers();
    drop_role(own);
    if (own->effect) ext_background_effect_surface_v1_destroy(own->effect);
    if (own->kde_blur) org_kde_kwin_blur_release(own->kde_blur);
    if (own->fraction) wp_fractional_scale_v1_destroy(own->fraction);
    if (own->viewport) wp_viewport_destroy(own->viewport);
    wl_surface_destroy(own->surface);
    wl_display_flush(display);
    free(own);
}

static void show_panel(Window *w) {
    WlWindow *own = w->own;
    if (own->stage == READY) {
        // It is there already, and wants the keyboard back.
        zwlr_layer_surface_v1_set_keyboard_interactivity(own->layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
        wl_surface_commit(own->surface);
        return;
    }
    measure(w);
    if (!w->placed) {
        w->x = roundf((own->room_w - w->w_pt) / 2);
        w->y = roundf((own->room_h - w->h_pt) / 4);
    }
    fit(w);
    if (w->gpu) bloodcast_gpu_before_show(w->gpu);
    zwlr_layer_surface_v1_set_keyboard_interactivity(own->layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    own->stage = ASKED;
    wl_surface_commit(own->surface);
    wait_for(&own->stage, READY, 400);
}

static void show_top(Window *w) {
    WlWindow *own = w->own;
    if (own->top) return bloodcast_own_to_front();
    find_output(w);
    // Not every desktop says by itself how large a window may be.
    Output *on = output_of(own->output);
    if (on && on->w > 0 && on->h > 0) make_room(w, (float)on->w, (float)on->h);
    own->xdg = xdg_wm_base_get_xdg_surface(wm_base, own->surface);
    xdg_surface_add_listener(own->xdg, &xdg_events, w);
    own->top = xdg_surface_get_toplevel(own->xdg);
    xdg_toplevel_add_listener(own->top, &top_events, w);
    xdg_toplevel_set_title(own->top, w->title);
    xdg_toplevel_set_app_id(own->top, "omakey");
    fit(w);
    if (w->gpu) bloodcast_gpu_before_show(w->gpu);
    wl_surface_commit(own->surface);
    wait_for(&own->stage, READY, 400);
}

static void wl_show(Window *w) {
    turned_away = false;
    if (((WlWindow *)w->own)->panel) show_panel(w);
    else show_top(w);
    wl_display_flush(display);
}

static void wl_hide(Window *w) {
    WlWindow *own = w->own;
    if (own->panel) close_catchers();
    if (typed_in == w) {
        typed_in = NULL;
        stop_repeat();
    }
    if (pointed_at == w) pointed_at = NULL;
    wl_surface_attach(own->surface, NULL, 0, 0);
    wl_surface_commit(own->surface);
    drop_role(own);
    wl_display_flush(display);
}

static void on_landed(void *window, struct wl_callback *callback, uint32_t time) {
    (void)time;
    Window *w = window;
    WlWindow *own = w->own;
    if (own->landing == callback) own->landing = NULL;
    wl_callback_destroy(callback);
    // It was let go before it got there, and nobody says where on it a pointer is that rests.
    if (w == pointed_at && !bloodcast_carries(w)) at_x += (own->was_x - own->at_x) * own->shrink, at_y += (own->was_y - own->at_y) * own->shrink;
    // The pointer went on meanwhile.
    if (w->shifted) bloodcast_draw_again(w);
}
static const struct wl_callback_listener landing_events = { on_landed };

// Something was committed. Once the compositor says that it got this far, the pointer's points count from the new place.
static void committed(Window *w) {
    WlWindow *own = w->own;
    if (!own->lands) return;
    own->lands = false;
    if (own->landing) wl_callback_destroy(own->landing);
    own->landing = wl_display_sync(display);
    wl_callback_add_listener(own->landing, &landing_events, w);
}

static void wl_resize(Window *w) {
    WlWindow *own = w->own;
    if (own->stage != READY) return;
    fit(w);
    wl_surface_commit(own->surface);
    committed(w);
}

static void wl_rename(Window *w) {
    WlWindow *own = w->own;
    if (own->top) xdg_toplevel_set_title(own->top, w->title);
}

static bool wl_ready(Window *w) { return ((WlWindow *)w->own)->stage == READY; }

static void on_shown(void *window, struct wl_callback *callback, uint32_t time) {
    (void)time;
    WlWindow *own = ((Window *)window)->own;
    if (own->frame == callback) own->frame = NULL;
    wl_callback_destroy(callback);
    bloodcast_tick(window);
}
static const struct wl_callback_listener frame_events = { on_shown };

static void wl_before(Window *w) {
    WlWindow *own = w->own;
    // It gets there together with this picture, on whose glass is what lies behind it there.
    if (w->shifted && !own->landing) fit(w);
    if (!(w->active || bloodcast_flows(w)) || own->frame) return;
    own->frame = wl_surface_frame(own->surface);
    wl_callback_add_listener(own->frame, &frame_events, w);
}

static void wl_after(Window *w) { committed(w); }

static void wl_drag(Window *w) {
    WlWindow *own = w->own;
    if (!own->top) return;
    xdg_toplevel_move(own->top, seat, serial);
    wl_display_flush(display);
    // Nobody tells us any more when it is let go.
    bloodcast_push_point(w, EV_UP, 0, -1, -1);
}

static void wl_carry(Window *w) {
    WlWindow *own = w->own;
    // Where the palette is a window like any other, the desktop moves it, and doesn't say where to.
    if (!own->layer) return wl_drag(w);
    own->from_x = own->at_x;
    own->from_y = own->at_y;
}

static bool wl_fold(Window *w, bool now) {
    WlWindow *own = w->own;
    if (!own->top || !folds) return false;
    if (now) {
        xdg_toplevel_set_minimized(own->top);
        wl_display_flush(display);
    }
    return true;
}

// The compositor blurs only what the glass covers now.
static void wl_reshape(Window *w, const BloodcastFlow *part) {
    if (!w->gpu || !bloodcast_gpu_wants_blur(w->gpu)) return;
    float by = bloodcast_wl_shrink(w), m = w->margin_pt;
    int32_t x = part ? (int32_t)ceilf((m + part->x) * by) : 0, y = part ? (int32_t)ceilf((m + part->y) * by) : 0;
    struct wl_region *region = !part ? panel_region(w) : part->seen < 0.5f ? wl_compositor_create_region(compositor)
        : round_region(x, y, (int32_t)((m + part->x + part->w) * by) - x, (int32_t)((m + part->y + part->h) * by) - y, (int32_t)ceilf(part->radius * by));
    blur(w, region);
    wl_region_destroy(region);
}

static void wl_point(Window *w, bool text) { if (w == pointed_at) show_pointer(text); }

const Backend bloodcast_wayland = {
    .open = wl_open, .close = wl_close, .show = wl_show, .hide = wl_hide, .resize = wl_resize, .rename = wl_rename, .move = wl_resize,
    .ready = wl_ready, .before_frame = wl_before, .after_frame = wl_after, .display = wl_display_of, .drag = wl_drag, .carry = wl_carry, .point = wl_point, .fold = wl_fold, .reshape = wl_reshape,
};
