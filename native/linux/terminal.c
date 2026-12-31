// PTYs live with the existing kept jobs. Only the foreground palette can type into one.
#include "terminal.h"
#include "bytes.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vterm.h>
#include <xkbcommon/xkbcommon.h>

enum { ROWS = 21, COLS = 84 };
struct Terminal {
    int fd, transcript;
    char slave[128];
    VTerm *vt;
    VTermScreen *screen;
    uint64_t run;
    bool dirty, cursor;
    Terminal *next;
};
static Terminal *terminals, *active;

static void send_bytes(const char *bytes, size_t len, void *user) {
    Terminal *t = user;
    while (len && t->fd >= 0) {
        ssize_t n = write(t->fd, bytes, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        bytes += n;
        len -= (size_t)n;
    }
}

static int property(VTermProp prop, VTermValue *value, void *user) {
    if (prop == VTERM_PROP_CURSORVISIBLE) ((Terminal *)user)->cursor = value->boolean;
    return 1;
}

// Live spans carry foreground and background RGB, or a dash for the theme default.
// Tabs and newlines are safe delimiters because libvterm expands control characters.
static int color(Terminal *t, VTermColor c) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&c) || VTERM_COLOR_IS_DEFAULT_BG(&c)) return -1;
    vterm_screen_convert_color_to_rgb(t->screen, &c);
    return c.rgb.red << 16 | c.rgb.green << 8 | c.rgb.blue;
}

static void row_text(Text *line, const VTermScreenCell *cells, int cols, int cursor, Terminal *t) {
    bool live = t != NULL;
    int last_fg = -2, last_bg = -2, last_reverse = -1;
    while (cols > cursor + 1 && !cells[cols-1].chars[0] && (!live || VTERM_COLOR_IS_DEFAULT_BG(&cells[cols-1].bg))) cols--;
    for (int x = 0; x < cols; x++) {
        const VTermScreenCell *cell = &cells[x];
        if (cell->chars[0] == UINT32_MAX) continue;
        if (live) {
            int fg = color(t, cell->fg), bg = color(t, cell->bg);
            int reverse = x == cursor ? 2 : cell->attrs.reverse;
            if (fg != last_fg || bg != last_bg || reverse != last_reverse) {
                char style[32];
                snprintf(style, sizeof style, "%s%d%06x%06x", x ? "\t" : "", reverse,
                         fg < 0 ? 0 : (unsigned)fg, bg < 0 ? 0 : (unsigned)bg);
                int offset = x ? 2 : 1;
                if (fg < 0) memset(style + offset, '-', 6);
                if (bg < 0) memset(style + offset + 6, '-', 6);
                bloodcast_add(line, style);
                last_fg = fg;
                last_bg = bg;
                last_reverse = reverse;
            }
        }
        if (!cell->chars[0]) bloodcast_add(line, " ");
        for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell->chars[i]; i++) {
            uint32_t c = cell->chars[i];
            if (c < 32 || c > 0x10ffff) continue;
            char utf[8];
            int n = xkb_keysym_to_utf8(xkb_utf32_to_keysym(c), utf, sizeof utf);
            if (n > 1) bloodcast_add_bytes(line, utf, (size_t)n - 1);
        }
    }
    bloodcast_add(line, "\n");
}

static int scroll_out(int cols, const VTermScreenCell *cells, void *user) {
    Terminal *t = user;
    Text line = {};
    row_text(&line, cells, cols, -1, NULL);
    ssize_t written = write(t->transcript, line.data, line.len);
    (void)written;
    free(line.data);
    return 1;
}

static void snapshot(Terminal *t, Text *text, bool live) {
    VTermPos pos;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt), &pos);
    for (int y = 0; y < ROWS; y++) {
        VTermScreenCell cells[COLS] = {};
        for (int x = 0; x < COLS; x++) vterm_screen_get_cell(t->screen, (VTermPos){y, x}, &cells[x]);
        row_text(text, cells, COLS, live && t->cursor && y == pos.row ? pos.col : -1, live ? t : NULL);
    }
}

static void receive(void *user) {
    Terminal *t = user;
    char buf[8192];
    // Yield between bursts even when a process prints indefinitely.
    for (int i = 0; i < 8 && t->fd >= 0; i++) {
        ssize_t n = read(t->fd, buf, sizeof buf);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        if (n <= 0) {
            bloodcast_unwatch(t->fd);
            close(t->fd);
            t->fd = -1;
            break;
        }
        vterm_input_write(t->vt, buf, (size_t)n);
        t->dirty = true;
    }
    vterm_screen_flush_damage(t->screen);
    if (active == t && t->dirty) bloodcast_wake_loop();
}

Terminal *pulse_terminal_open(int transcript) {
    Terminal *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->transcript = transcript;
    t->fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    struct winsize size = { .ws_row = ROWS, .ws_col = COLS };
    if (t->fd < 0 || grantpt(t->fd) || unlockpt(t->fd) || ptsname_r(t->fd, t->slave, sizeof t->slave) ||
        ioctl(t->fd, TIOCSWINSZ, &size) || !(t->vt = vterm_new(ROWS, COLS))) {
        if (t->fd >= 0) close(t->fd);
        free(t);
        return NULL;
    }
    vterm_set_utf8(t->vt, 1);
    vterm_output_set_callback(t->vt, send_bytes, t);
    t->screen = vterm_obtain_screen(t->vt);
    static const VTermScreenCallbacks callbacks = { .sb_pushline = scroll_out, .settermprop = property };
    vterm_screen_set_callbacks(t->screen, &callbacks, t);
    vterm_screen_enable_altscreen(t->screen, 1);
    vterm_screen_reset(t->screen, 1);
    t->dirty = t->cursor = true;
    return t;
}

const char *pulse_terminal_slave(Terminal *t) { return t->slave; }

void pulse_terminal_watch(Terminal *t, uint64_t run) {
    t->run = run;
    t->next = terminals;
    terminals = t;
    bloodcast_watch(t->fd, receive, t);
}

void pulse_terminal_close(Terminal *t, bool finish) {
    if (!t) return;
    if (active == t) active = NULL;
    for (Terminal **p = &terminals; *p; p = &(*p)->next) {
        if (*p == t) { *p = t->next; break; }
    }
    if (finish) {
        receive(t);
        Text text = {};
        snapshot(t, &text, false);
        ssize_t written = write(t->transcript, text.data, text.len);
        (void)written;
        free(text.data);
    }
    if (t->fd >= 0) { bloodcast_unwatch(t->fd); close(t->fd); }
    vterm_free(t->vt);
    free(t);
}

uint64_t bloodcast_terminal_screen(uint64_t run, uint8_t *out, size_t cap) {
    Terminal *t = terminals;
    while (t && t->run != run) t = t->next;
    if (active != t && t) t->dirty = true;
    active = t;
    if (!t || !t->dirty) return 0;
    Text text = {};
    snapshot(t, &text, true);
    size_t n = text.len <= cap ? text.len : 0;
    if (n) memcpy(out, text.data, n);
    free(text.data);
    t->dirty = false;
    return n;
}

bool pulse_terminal_press(Window *w, const Press *p) {
    if (!active || (w->kind & WINDOW_KIND_MASK) != WINDOW_PANEL || !w->visible || !w->focused) return false;
    if (p->named == KEY_ESCAPE && !p->mods) return false;
    VTermModifier mods = (p->mods & MOD_CTRL ? VTERM_MOD_CTRL : 0) | (p->mods & MOD_ALT ? VTERM_MOD_ALT : 0);
    VTermKey key = VTERM_KEY_NONE;
    switch (p->named) {
        case KEY_ENTER: key = VTERM_KEY_ENTER; break;
        case KEY_TAB: key = VTERM_KEY_TAB; break;
        case KEY_BACKSPACE: key = VTERM_KEY_BACKSPACE; break;
        case KEY_ESCAPE: key = VTERM_KEY_ESCAPE; mods = 0; break;
        case KEY_UP: key = VTERM_KEY_UP; break;
        case KEY_DOWN: key = VTERM_KEY_DOWN; break;
        case KEY_LEFT: key = VTERM_KEY_LEFT; break;
        case KEY_RIGHT: key = VTERM_KEY_RIGHT; break;
        case KEY_INSERT: key = VTERM_KEY_INS; break;
        case KEY_DELETE: key = VTERM_KEY_DEL; break;
        case KEY_HOME: key = VTERM_KEY_HOME; break;
        case KEY_END: key = VTERM_KEY_END; break;
        case KEY_PAGE_UP: key = VTERM_KEY_PAGEUP; break;
        case KEY_PAGE_DOWN: key = VTERM_KEY_PAGEDOWN; break;
    }
    if (p->named >= KEY_F1 && p->named < KEY_F1+12) key = VTERM_KEY_FUNCTION(p->named - KEY_F1 + 1);
    if (key) vterm_keyboard_key(active->vt, key, mods | ((p->mods & MOD_SHIFT) && p->named != KEY_ESCAPE ? VTERM_MOD_SHIFT : 0));
    else {
        uint32_t ch = p->mods & MOD_CTRL ? xkb_keysym_to_utf32(p->sym) : p->text;
        if (ch >= 32) vterm_keyboard_unichar(active->vt, ch, mods);
    }
    return true;
}
