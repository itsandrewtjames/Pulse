// The opening on Linux: a window as large as the display, which the shader of ../opening.inc draws by itself. All of it is
// there only while it plays.
#include <malloc.h>
#include "behind.h"
#include "desktop.h"
#include "gl.h"
#include "icons.h"
#include "text.h"
#include "window.h"
#include "../opening.inc"

#ifndef GL_RGBA16F
#error "OpenGL ES 3.0"
#endif

// --- The words

struct Paper { uint8_t *rgba; int w, h; float scale; };

static void ink_on(Paper *p, int x, int y, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    if (x < 0 || y < 0 || x >= p->w || y >= p->h || !a) return;
    uint8_t *at = p->rgba + ((size_t)y * (size_t)p->w + (size_t)x) * 4;
    const uint32_t over[4] = { r, g, b, a };
    for (int i = 0; i < 4; i++) at[i] = (uint8_t)(over[i] + (at[i] * (255 - a) + 127) / 255);
}

// Shaded as the words around it: the paper is dark when they are light.
static float light_ink = 1;

static void put_glyph(Paper *p, const Shaped *g, float pen, int base, float a) {
    float at = pen + g->dx;
    int x = (int)floorf(at);
    uint32_t quarter = bloodcast_text_large(g->font) ? 0 : (uint32_t)((at - (float)x) * 4);
    Raster r;
    if (!bloodcast_text_raster(g->font, g->gid, quarter, false, &r)) return;
    for (uint32_t row = 0; row < r.h; row++) for (uint32_t col = 0; col < r.w; col++) {
        const uint8_t *from = r.pixels + (row * r.w + col) * (r.color ? 4 : 1);
        int px = x + r.left + (int)col, py = base - (int)lroundf(g->dy) - r.top + (int)row;
        if (r.color) ink_on(p, px, py, from[0], from[1], from[2], from[3]);
        else {
            uint32_t solid = (uint32_t)lroundf((float)*from * a), ink = (uint32_t)lroundf((float)solid * light_ink);
            ink_on(p, px, py, ink, ink, ink, solid);
        }
    }
}

static float words_width(const char *text, size_t len, float pt, int face) {
    return len ? bloodcast_text_measure(2, (const uint8_t *)text, len, pt, (uint32_t)face, NULL, 0) : 0;
}

static float paper_words(Paper *p, const char *text, float x, float baseline, float pt, int face, float a, int side, float room) {
    uint32_t n = 0, size = (uint32_t)lroundf(pt * 64);
    float width = 0, most = room * p->scale;
    const Shaped *made = *text ? bloodcast_text_shape((uint32_t)face, size, p->scale, (const uint8_t *)text, (uint32_t)strlen(text), &n, &width) : NULL;
    Shaped *all = n ? malloc(n * sizeof *all) : NULL, dots = {};
    if (!all) return 0;
    memcpy(all, made, n * sizeof *all);
    // Large words stand closer together. A Mac's own font does so by itself.
    float closer = pt > 40 ? -0.019f * pt * p->scale : 0;
    for (uint32_t i = 0; i < n; i++) all[i].adv += closer, width += closer;
    bool cut = width > most && bloodcast_text_ellipsis((uint32_t)face, size, p->scale, &dots);
    while (cut && n && width + dots.adv > most) width -= all[--n].adv;
    float pen = x * p->scale - (side == 1 ? width + dots.adv : side == 2 ? (width + dots.adv) / 2 : 0);
    int base = (int)lroundf(baseline * p->scale);
    for (uint32_t i = 0; i < n; pen += all[i++].adv) put_glyph(p, &all[i], pen, base, a);
    if (cut) put_glyph(p, &dots, pen, base, a);
    free(all);
    return (width + dots.adv) / p->scale;
}

static void paper_icon(Paper *p, uint64_t kind, const char *name, float pt, uint32_t ink, float x, float y, float box) {
    size_t side = (size_t)lroundf(box * p->scale), cap = side * side * 4;
    uint8_t *rgba = malloc(cap);
    uint64_t got = 0;
    // Pictures of files are made elsewhere, in a moment.
    for (int i = 0; rgba && i < 30 && ((got = bloodcast_draw_icon(kind, 0, box, pt, p->scale, ink, (const uint8_t *)name, strlen(name), rgba, cap)) == UINT64_MAX); i++) bloodcast_pump(8);
    int left = (int)lroundf(x * p->scale - (float)side / 2), top = (int)lroundf(y * p->scale - (float)side / 2);
    for (size_t i = 0; got && got != UINT64_MAX && i < side * side; i++) {
        const uint8_t *c = rgba + i * 4;
        ink_on(p, left + (int)(i % side), top + (int)(i / side), c[0] * c[3] / 255u, c[1] * c[3] / 255u, c[2] * c[3] / 255u, c[3]);
    }
    free(rgba);
}

static uint8_t *paper_pixels(Paper *p) { return p->rgba; }

// --- The graphics

// In points, about what macOS blurs with behind something that takes the whole screen.
#define HAZE 30.0f

static struct {
    Opening *o;
    Window *on;
    GLuint program, field, paper;
    GLint look, size;
    BloodcastHaze behind;
    bool failed;
    uint64_t last;
    float leaves, gone;
    unsigned timer;
} show;

static const char k_vertex[] =
    "void main() { vec2 at = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0); gl_Position = vec4(at, 0.0, 1.0); }";
static const char k_head[] = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
static const char k_fragment_head[] =
    "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"
    "uniform vec4 u[22]; uniform vec4 u_size; uniform vec4 u_haze_at; uniform vec4 u_sharp_at; uniform sampler2D u_field; uniform sampler2D u_paper; uniform sampler2D u_haze; uniform sampler2D u_sharp; out vec4 o_color;\n"
    "vec4 field_at(vec2 at) { return textureLod(u_field, at, 0.0); }\n"
    "vec4 paper_at(vec2 at) { return textureLod(u_paper, at / u_size.xy, 0.0); }\n"
    "vec4 paint(vec2 at, float noise);\n"
    // It is small, so it is drawn with a smooth curve through more of its pixels.
    "vec3 haze(vec2 at) {\n"
    "    vec2 size = vec2(textureSize(u_haze, 0)), c = at * size - 0.5, i = floor(c), f = c - i, g = 1.0 - f;\n"
    "    vec2 a = g * g * g / 6.0, b = (3.0 * f * f * f - 6.0 * f * f + 4.0) / 6.0, d = f * f * f / 6.0, e = 1.0 - a - b - d;\n"
    "    vec2 low = a + b, high = e + d, p = (i - 0.5 + b / low) / size, q = (i + 1.5 + d / high) / size;\n"
    "    return (textureLod(u_haze, p, 0.0).rgb * low.x + textureLod(u_haze, vec2(q.x, p.y), 0.0).rgb * high.x) * low.y\n"
    "        + (textureLod(u_haze, vec2(p.x, q.y), 0.0).rgb * low.x + textureLod(u_haze, q, 0.0).rgb * high.x) * high.y;\n"
    "}\n"
    "void main() { vec2 at = vec2(gl_FragCoord.x, u_size.z - gl_FragCoord.y);\n"
    "    float noise = fract(52.9829189 * fract(dot(at, vec2(0.06711056, 0.00583715))));\n"
    "    o_color = paint(at / u[0].z, noise);\n"
    "    vec4 under = u_size.w > 0.0 ? vec4(haze(u_haze_at.xy + at / u[0].z * u_haze_at.zw) + (noise - 0.5) / 255.0, 1.0) * u_size.w : vec4(0.0);\n"
    "    if (u_sharp_at.z > 0.0) under += vec4(textureLod(u_sharp, u_sharp_at.xy + at / u[0].z * u_sharp_at.zw, 0.0).rgb, 1.0) * (1.0 - u_size.w);\n"
    "    o_color += under * (1.0 - o_color.a); }\n";
_Static_assert(UNIFORMS == 22, "the shader has as many");

static GLuint texture(void) {
    GLuint t = 0;
    p_glGenTextures(1, &t);
    p_glBindTexture(GL_TEXTURE_2D, t);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static void begin(float scale) {
    Opening *o = show.o;
    show.program = bloodcast_gl_program_of("the opening", k_head, k_vertex, k_fragment_head, k_opening);
    if (!show.program) { show.failed = true; return; }
    show.look = p_glGetUniformLocation(show.program, "u");
    show.size = p_glGetUniformLocation(show.program, "u_size");
    GLint most = 2048;
    p_glGetIntegerv(GL_MAX_TEXTURE_SIZE, &most);
    o->paper_scale = fminf(scale * 1.75f, (float)(most < 8192 ? most : 8192) / fmaxf(o->paper_w, o->paper_h));
    Paper p = { NULL, (int)ceilf(o->paper_w * o->paper_scale), (int)ceilf(o->paper_h * o->paper_scale), o->paper_scale };
    p.rgba = calloc((size_t)p.w * (size_t)p.h, 4);
    if (!p.rgba) { show.failed = true; return; }
    light_ink = o->light ? 0.06f : 1;
    opening_draw_words(o, &p);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    show.paper = texture();
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, p.w, p.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, p.rgba);
    // The size in points of what the picture has, which is a little more than was asked for.
    o->paper_w = (float)p.w / o->paper_scale;
    o->paper_h = (float)p.h / o->paper_scale;
    free(p.rgba);
    show.field = texture();
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, FIELD_W, FIELD_H, 0, GL_RGBA, GL_HALF_FLOAT, o->field);
}

static void paint(void *data, int w, int h) {
    float scale = *(float *)data;
    Opening *o = show.o;
    if (!show.program && !show.failed) begin(scale);
    if (show.failed) return;
    make_field(o);
    OpeningLook look = opening_look(o, scale, show.gone);
    p_glActiveTexture(GL_TEXTURE0);
    p_glBindTexture(GL_TEXTURE_2D, show.field);
    if (o->there) p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FIELD_W, FIELD_H, GL_RGBA, GL_HALF_FLOAT, o->field);
    p_glActiveTexture(GL_TEXTURE0 + 1);
    p_glBindTexture(GL_TEXTURE_2D, show.paper);
    p_glActiveTexture(GL_TEXTURE0 + 2);
    p_glBindTexture(GL_TEXTURE_2D, show.behind.blurred);
    p_glActiveTexture(GL_TEXTURE0 + 3);
    p_glBindTexture(GL_TEXTURE_2D, show.behind.sharp);
    p_glUseProgram(show.program);
    p_glUniform4fv(show.look, UNIFORMS, look.v[0]);
    // What is behind gets out of focus as it gets darker, or lighter.
    p_glUniform4f(show.size, o->paper_w, o->paper_h, (float)h, show.behind.blurred ? clampf(look.v[1][2] / 0.65f, 0, 1) * look.v[1][3] : 0);
    p_glUniform4fv(p_glGetUniformLocation(show.program, "u_haze_at"), 1, show.behind.blurred_at);
    // Nothing shines through on X11 without a compositor, so there it is drawn as well.
    p_glUniform4fv(p_glGetUniformLocation(show.program, "u_sharp_at"), 1, show.on->on.alpha ? (float[4]){} : show.behind.sharp_at);
    p_glUniform1i(p_glGetUniformLocation(show.program, "u_field"), 0);
    p_glUniform1i(p_glGetUniformLocation(show.program, "u_paper"), 1);
    p_glUniform1i(p_glGetUniformLocation(show.program, "u_haze"), 2);
    p_glUniform1i(p_glGetUniformLocation(show.program, "u_sharp"), 3);
    p_glViewport(0, 0, w, h);
    p_glDisable(GL_BLEND);
    p_glDisable(GL_SCISSOR_TEST);
    p_glDrawArrays(GL_TRIANGLES, 0, 3);
    p_glActiveTexture(GL_TEXTURE0);
}

static void drop_all(void *data, int w, int h) {
    (void)data, (void)w, (void)h;
    if (show.program) p_glDeleteProgram(show.program);
    if (show.field) p_glDeleteTextures(1, &show.field);
    if (show.paper) p_glDeleteTextures(1, &show.paper);
    show.program = show.field = show.paper = 0;
}

// --- The window

static bool draw(void) {
    Window *w = show.on;
    if (!w->with->ready(w)) return true;
    // How much smaller all of it is on a display that has no room for the search.
    float scale = w->scale * (w->w_pt / show.o->screen_w);
    w->active = true;
    w->with->before_frame(w);
    bool ok = bloodcast_gpu_by_hand(w->gpu, paint, &scale) && !show.failed;
    w->with->after_frame(w);
    return ok;
}

static void end(void) {
    bloodcast_behind_hold(false);
    if (show.timer) bloodcast_cancel(show.timer);
    if (show.on) {
        if (show.on->gpu) bloodcast_gpu_by_hand(show.on->gpu, drop_all, NULL);
        __wrap_blood_ui_set_visible(show.on->handle, 0);
        __wrap_blood_ui_close(show.on->handle);
    }
    opening_free(show.o);
    memset(&show, 0, sizeof show);
    // Many small pieces were let go, and the system gets them back now.
    malloc_trim(0);
}

static float since_last(void) {
    uint64_t now = bloodcast_now_ns();
    float s = show.last ? (float)(now - show.last) / 1e9f : 0;
    show.last = now;
    return s;
}

// What came since: 0 for nothing, 1 for a tick, 2 for whoever has seen enough, and 3 for the end.
static int news(Window *w) {
    int is = 0;
    for (; w->head != w->tail; w->head = (w->head + 1) % 256) {
        uint32_t kind = w->events[w->head].kind;
        int k = kind == EV_TICK ? 1 : kind == EV_QUIT ? 3 : kind == EV_KEY || kind == EV_TEXT || kind == EV_DOWN || kind == EV_HOTKEY ? 2 : 0;
        if (k > is) is = k;
    }
    return is;
}

// Plays it up to when the search takes over, which is `right` and `down` from its middle. `text` is what opening.blood wrote. Returns 0 when
// it can't, 1 when it was seen, and 2 when it was cut short.
uint64_t bloodcast_opening(uint64_t light, float right, float down, const uint8_t *text, size_t len) {
    Window *of = NULL;
    for (Window **w = bloodcast_windows(); *w && !of; w++) if ((*w)->with && ((*w)->kind & WINDOW_KIND_MASK) == WINDOW_PANEL) of = *w;
    DisplayMetrics on;
    if (show.on || !of || !of->with->display(of, true, &on) || on.frame.z < 300) return 0;
    // A small display shows the search smaller, and all of this with it.
    float by = of->with == &bloodcast_wayland ? bloodcast_wl_shrink(of) : of->scale / bloodcast_x_scale();
    show.o = opening_new(text, len, light, on.frame.z, on.frame.w, of->x + of->w_pt / 2 - on.frame.x - right, of->y + of->h_pt / 2 - on.frame.y - down, right, down);
    if (!show.o) return 0;
    uint64_t handle = __wrap_blood_ui_open((uint64_t)lroundf(on.frame.z * by), (uint64_t)lroundf(on.frame.w * by), (const uint8_t *)"Bloodcast", 9, WINDOW_PANEL | WINDOW_START_HIDDEN | WINDOW_STAGE);
    for (Window **w = bloodcast_windows(); *w; w++) if ((*w)->handle == handle) show.on = *w;
    if (!handle || !show.on) return end(), 0;
    show.on->x = on.frame.x * by;
    show.on->y = on.frame.y * by;
    show.on->placed = true;
    show.on->look.backdrop = true;
    show.on->over_film = true;
    // The search looks at the screen before this covers it.
    BloodcastGpu *glass = bloodcast_gpu_of(of);
    if (glass && of->with == &bloodcast_wayland) bloodcast_wl_place(of);
    else if (glass) bloodcast_gpu_place(glass, NULL, of->x * of->scale, of->y * of->scale, 1);
    if (glass) bloodcast_gpu_before_show(glass);
    bloodcast_behind_hold(true);
    __wrap_blood_ui_set_visible(handle, 1);
    show.behind = bloodcast_gpu_haze(show.on->gpu, HAZE);
    uint64_t result = 1, until = bloodcast_now_ns() + 90000000000ull;
    bool due = true;
    while (show.on->visible && !opening_done(show.o) && bloodcast_now_ns() < until) {
        if (due) {
            opening_go(show.o, since_last());
            if (!draw()) { result = 0; break; }
        }
        uint64_t late = bloodcast_now_ns() + 40000000;
        due = false;
        int is = news(show.on);
        while (!is && bloodcast_now_ns() < late) {
            bloodcast_pump(8);
            is = news(show.on);
        }
        due = true;
        if (is > 2 || (is == 2 && !opening_cut(show.o))) { result = 2; break; }
    }
    if (!result) end();
    return result;
}

static void leave(void *unused) {
    (void)unused;
    show.timer = 0;
    // The first pictures of the search may take longer than all of this.
    show.leaves += fminf(since_last(), 0.04f);
    show.gone = ease(0, 1, show.leaves / 0.6f);
    if (show.gone >= 1 || !show.on->visible || !draw()) return end();
    news(show.on);
    show.timer = bloodcast_after(8, leave, NULL);
}

// The desktop decides where its window is among others.
void bloodcast_palette_plain(uint64_t on) { (void)on; }

// The search is there now, in front of it.
void bloodcast_opening_leaves(void) {
    if (!show.on) return;
    since_last();
    leave(NULL);
}
