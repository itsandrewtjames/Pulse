// What the keys mean, the same for X11 and Wayland.
#include "window.h"
#include "terminal.h"
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

static int32_t named_key(xkb_keysym_t sym) {
    if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F12) return KEY_F1 + (int32_t)(sym - XKB_KEY_F1);
    switch (sym) {
        case XKB_KEY_Tab: case XKB_KEY_ISO_Left_Tab: case XKB_KEY_KP_Tab: return KEY_TAB;
        case XKB_KEY_Return: case XKB_KEY_KP_Enter: return KEY_ENTER;
        case XKB_KEY_Escape: return KEY_ESCAPE;
        case XKB_KEY_BackSpace: return KEY_BACKSPACE;
        case XKB_KEY_space: case XKB_KEY_KP_Space: return KEY_SPACE;
        case XKB_KEY_Up: case XKB_KEY_KP_Up: return KEY_UP;
        case XKB_KEY_Down: case XKB_KEY_KP_Down: return KEY_DOWN;
        case XKB_KEY_Left: case XKB_KEY_KP_Left: return KEY_LEFT;
        case XKB_KEY_Right: case XKB_KEY_KP_Right: return KEY_RIGHT;
        case XKB_KEY_Insert: case XKB_KEY_KP_Insert: return KEY_INSERT;
        case XKB_KEY_Delete: case XKB_KEY_KP_Delete: return KEY_DELETE;
        case XKB_KEY_Home: case XKB_KEY_KP_Home: return KEY_HOME;
        case XKB_KEY_End: case XKB_KEY_KP_End: return KEY_END;
        case XKB_KEY_Page_Up: case XKB_KEY_KP_Page_Up: return KEY_PAGE_UP;
        case XKB_KEY_Page_Down: case XKB_KEY_KP_Page_Down: return KEY_PAGE_DOWN;
        default: return 0;
    }
}

static struct xkb_compose_state *compose_of(struct xkb_context *context) {
    const char *locale = getenv("LC_ALL");
    if (!locale || !*locale) locale = getenv("LC_CTYPE");
    if (!locale || !*locale) locale = getenv("LANG");
    struct xkb_compose_table *table = NULL;
    if (locale && *locale && strcmp(locale, "C") && strcmp(locale, "POSIX")) table = xkb_compose_table_new_from_locale(context, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (!table) table = xkb_compose_table_new_from_locale(context, "en_US.UTF-8", XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (!table) return NULL;
    struct xkb_compose_state *state = xkb_compose_state_new(table, XKB_COMPOSE_STATE_NO_FLAGS);
    xkb_compose_table_unref(table);
    return state;
}

void bloodcast_keyboard_set(Keyboard *k, struct xkb_keymap *map, struct xkb_state *state) {
    xkb_state_unref(k->state);
    xkb_keymap_unref(k->map);
    k->map = map;
    k->state = state;
}

uint32_t bloodcast_keyboard_mods(const Keyboard *k) {
    if (!k->state) return 0;
    static const struct { const char *name; uint32_t is; } known[] = {
        { XKB_MOD_NAME_CTRL, MOD_CTRL }, { XKB_MOD_NAME_SHIFT, MOD_SHIFT }, { XKB_MOD_NAME_ALT, MOD_ALT }, { XKB_MOD_NAME_LOGO, MOD_SUPER },
    };
    uint32_t mods = 0;
    for (int i = 0; i < 4; i++) if (xkb_state_mod_name_is_active(k->state, known[i].name, XKB_STATE_MODS_EFFECTIVE) > 0) mods |= known[i].is;
    return mods;
}

bool bloodcast_key_repeats(const Keyboard *k, uint32_t code) { return k->map && xkb_keymap_key_repeats(k->map, code); }

static void type(Window *w, uint32_t ch, uint32_t mods) {
    bool text = ch >= 32 && ch != 127 && !(ch >= 0xD800 && ch <= 0xDFFF) && !(ch >= 0xF700 && ch <= 0xF8FF) && ch <= 0x10FFFF;
    if (text) bloodcast_push(w, (HostEvent){ .kind = EV_TEXT, .mods = mods, .b = (int32_t)ch });
}

// Dead keys and the Compose key. True when a sequence took the key.
static bool compose(Window *w, Keyboard *k, xkb_keysym_t sym, uint32_t mods, bool repeat) {
    if (repeat) return k->composing;
    if (!k->compose && k->context) k->compose = compose_of(k->context);
    struct xkb_compose_state *state = k->compose;
    if (!state || xkb_compose_state_feed(state, sym) == XKB_COMPOSE_FEED_IGNORED) return false;
    if (mods & (MOD_CTRL | MOD_ALT | MOD_SUPER)) {
        xkb_compose_state_reset(state);
        return k->composing = false;
    }
    enum xkb_compose_status now = xkb_compose_state_get_status(state);
    if (now == XKB_COMPOSE_COMPOSED) {
        char text[128];
        xkb_compose_state_get_utf8(state, text, sizeof text);
        for (const unsigned char *at = (const unsigned char *)text; *at;) {
            uint32_t ch = *at < 0x80 ? *at : *at < 0xE0 ? *at & 31u : *at < 0xF0 ? *at & 15u : *at & 7u;
            for (at++; (*at & 0xC0) == 0x80; at++) ch = ch << 6 | (*at & 63u);
            type(w, ch, mods);
        }
    }
    if (now == XKB_COMPOSE_COMPOSED || now == XKB_COMPOSE_CANCELLED) xkb_compose_state_reset(state);
    return k->composing = now != XKB_COMPOSE_NOTHING;
}

// The keys of an American keyboard, from the 1 on.
static const char rows[] = "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./";

// The letter a shortcut is written with. On a layout without Latin letters the one that the first layout
// with them has on that key counts, as in every other app.
static uint32_t chord_letter(const Keyboard *k, uint32_t code, xkb_keysym_t sym) {
    uint32_t ch = xkb_keysym_to_utf32(xkb_keysym_to_lower(sym));
    // A French keyboard has the digits with Shift. They count without it too, as in a browser.
    const xkb_keysym_t *shifted;
    if (xkb_keymap_key_get_syms_by_level(k->map, code, xkb_state_key_get_layout(k->state, code), 1, &shifted) == 1 && shifted[0] >= XKB_KEY_0 && shifted[0] <= XKB_KEY_9) return shifted[0];
    if (ch < 128) return ch;
    for (xkb_layout_index_t i = 0; i < xkb_keymap_num_layouts_for_key(k->map, code); i++) {
        const xkb_keysym_t *syms;
        if (xkb_keymap_key_get_syms_by_level(k->map, code, i, 0, &syms) == 1 && syms[0] >= XKB_KEY_space && syms[0] <= XKB_KEY_asciitilde) return syms[0];
    }
    // Only one layout is set up. Letters are where they are on an American keyboard then.
    return code >= 10 && code < 10 + sizeof rows - 1 && rows[code - 10] >= ' ' ? (uint32_t)rows[code - 10] : ch;
}

uint32_t bloodcast_american_key(uint32_t letter) {
    const char *at = letter > ' ' && letter < 127 ? memchr(rows, (int)letter, sizeof rows - 1) : NULL;
    return at ? 10 + (uint32_t)(at - rows) : 0;
}

void bloodcast_pressed(Window *w, Keyboard *k, const Press *p) {
    if (compose(w, k, p->sym, p->mods, p->repeat)) return;
    uint32_t flags = p->mods | (p->repeat ? MOD_REPEAT : 0);
    // The older way to cut, copy and paste, which a Mac doesn't know.
    int32_t older = p->mods == MOD_SHIFT && p->named == KEY_INSERT ? 'v' : p->mods == MOD_CTRL && p->named == KEY_INSERT ? 'c' : p->mods == MOD_SHIFT && p->named == KEY_DELETE ? 'x' : 0;
    if (older) {
        bloodcast_push(w, (HostEvent){ .kind = EV_KEY, .mods = MOD_CTRL | (flags & MOD_REPEAT), .a = older });
    } else if (p->named) {
        bloodcast_push(w, (HostEvent){ .kind = EV_KEY, .mods = flags, .a = p->named });
    } else if (p->mods & (MOD_CTRL | MOD_SUPER)) {
        if (p->letter >= 32 && p->letter < 0xF700) bloodcast_push(w, (HostEvent){ .kind = EV_KEY, .mods = flags, .a = (int32_t)p->letter });
    } else {
        // Where Alt types nothing else, Alt and a letter are a shortcut of the menu bar. There is none.
        type(w, p->text, flags & ~(uint32_t)MOD_ALT);
    }
}

static Press press_of(const Keyboard *k, uint32_t code) {
    Press p = { .code = code, .sym = xkb_state_key_get_one_sym(k->state, code), .text = xkb_state_key_get_utf32(k->state, code), .mods = bloodcast_keyboard_mods(k),
        .held = xkb_state_serialize_mods(k->state, XKB_STATE_MODS_EFFECTIVE) & 0xFF };
    p.named = named_key(p.sym);
    if (!p.named) p.letter = chord_letter(k, code, p.sym);
    return p;
}

Press bloodcast_press_for(uint32_t code, uint32_t sym, uint32_t held) {
    Press p = { .code = code, .sym = sym, .text = xkb_keysym_to_utf32(sym), .letter = xkb_keysym_to_utf32(xkb_keysym_to_lower(sym)), .named = named_key(sym), .held = held };
    p.mods = (held & 1 ? MOD_SHIFT : 0) | (held & 4 ? MOD_CTRL : 0) | (held & 8 ? MOD_ALT : 0) | (held & 64 ? MOD_SUPER : 0);
    return p;
}

void bloodcast_key_down(Window *w, Keyboard *k, uint32_t code, bool repeat) {
    if (!k->state) return;
    Press p = press_of(k, code);
    p.repeat = repeat;
    bloodcast_press(w, k, &p);
}

// The window where Control is held without any other key.
static const Window *held_in;

static bool is_control(uint32_t sym) { return sym == XKB_KEY_Control_L || sym == XKB_KEY_Control_R; }

uint64_t bloodcast_holds_command(void) { return held_in && held_in->focused; }

void bloodcast_press(Window *w, Keyboard *k, const Press *p) {
    if (pulse_terminal_press(w, p)) return;
    held_in = is_control(p->sym) && !(p->mods & (MOD_SHIFT | MOD_ALT | MOD_SUPER)) ? w : NULL;
    if (bloodcast_recorded(p->mods, p->named ? p->named : p->letter >= 32 && p->letter < 0xF700 ? (int32_t)p->letter : 0)) return;
    if (!bloodcast_method_takes(w, k, p)) bloodcast_pressed(w, k, p);
}

void bloodcast_key_up(Window *w, Keyboard *k, uint32_t code) {
    if (!k->state) return;
    Press p = press_of(k, code);
    p.up = true;
    held_in = NULL;
    bloodcast_method_takes(w, k, &p);
}
