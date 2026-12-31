// The short videos in What's New. Each has a still picture, which is its first frame: that is small and comes first, and is all
// there is until a click for who asked for less motion. Both come from the release on GitHub, once.
//
// The desktop's own GStreamer decodes them, in a process beside Omakey that ends with the film. It hands its pictures
// over in memory that both have, and gpu.c lays them between the words and the glass on top of them.
#define _GNU_SOURCE
#include "glass.h"
#include "icons.h"
#include "settings.h"
#include "window.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
uint64_t bloodcast_open(uint64_t as_text, const uint8_t *bytes, size_t len);

#define BEND 12.0f
#define PLAY 52.0f
#define MOST (4u << 20)
#define FILMS 8
// How long after no answer it asks again.
#define AGAIN 30000000000u
// Pictures that a film and Omakey have in common: one on its way to the screen, one that waits, one being made.
#define TURNS 3

// What Omakey tells a film, besides the number of a picture that it is done with, and what the film may answer.
enum { GO = 'g', STAY = 's', NEVER = 'n' };

typedef struct {
    char *url;  // NULL when this place is free
    float x, y, w, h, shown;
    int px_w, px_h;
    uint32_t image; // what gpu.c has of it, or 0
    // Whether any of it can be seen, whether it is to play then, and whether its file and its still were asked for.
    bool seen, wanted, asked, posed;
    uint64_t failed, unposed;
    // The process that plays it, and its pictures. `turn` is the one to show next, or below 0.
    pid_t pid;
    int fd, turn;
    uint8_t *turns;
} Film;

static Film films[FILMS];
// Nothing on this computer can play them. Then a click opens them in the browser.
static bool never;

// The name of a film of ours in `out`, or false. The notes come from the network, and nothing else may be fetched because
// of them.
static bool name_of(const char *url, char out[88], char tag[88]) {
    static const char ours[] = "https://github.com/ChloeVPin/Bloodcast/releases/download/";
    static const char fine[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.";
    if (strncmp(url, ours, sizeof ours - 1)) return false;
    const char *from = url + sizeof ours - 1, *mid = strchr(from, '/');
    if (!mid) return false;
    size_t a = (size_t)(mid - from), b = strlen(++mid);
    if (!a || a > 80 || b < 5 || b > 80 || *from == '.' || *mid == '.' || strspn(from, fine) != a || strspn(mid, fine) != b || strcmp(mid + b - 4, ".mp4")) return false;
    snprintf(out, 88, "%.*s", (int)(b - 4), mid);
    snprintf(tag, 88, "%.*s", (int)a, from);
    return true;
}

// Where its file of `type` is kept after the first time. Each release has a folder of its own there.
static char *place_of(const char *url, const char *type) {
    char name[88], tag[88];
    return name_of(url, name, tag) ? bloodcast_format("%s/omakey/news/%s/%s.%s", bloodcast_cache_home(), tag, name, type) : NULL;
}

static void fetch(const char *url, const char *type, void (*done)(Text *, void *)) {
    char *from = bloodcast_format("%.*s%s", (int)strlen(url) - 3, url, type);
    bloodcast_fetch(from, "application/octet-stream", MOST, done, strdup(url));
    free(from);
}

// Keeps what came, when it begins as a file of `type` does. The path of it, or NULL.
static char *keep(const char *url, const char *type, const Text *said, const char *start) {
    char *path = said->len > strlen(start) && !memcmp(said->data, start, strlen(start)) ? place_of(url, type) : NULL;
    if (!path) return NULL;
    char *fresh = bloodcast_format("%s.new", path);
    for (char *slash = strchr(path + 1, '/'); slash; slash = strchr(slash + 1, '/')) *slash = 0, mkdir(path, 0700), *slash = '/';
    int fd = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool whole = fd >= 0 && write(fd, said->data, said->len) == (ssize_t)said->len;
    if (fd >= 0) close(fd);
    if (!whole || rename(fresh, path)) unlink(fresh), free(path), path = NULL;
    free(fresh);
    return path;
}

// Whether `url` is a film that can be shown here. Another one stays a link.
uint64_t bloodcast_film_known(const uint8_t *url, size_t len) {
    char *text = bloodcast_text_of(url, len), name[88], tag[88];
    bool known = name_of(text, name, tag);
    free(text);
    return known;
}

static Film *film_at(const char *url) {
    for (int i = 0; i < FILMS; i++) if (films[i].url && !strcmp(films[i].url, url)) return &films[i];
    return NULL;
}

static void draw_again(void) {
    Window *w = bloodcast_palette_window();
    if (w && w->visible) bloodcast_draw_again(w);
}

// --- The process that plays one

static void tell(const Film *f, uint8_t what) { if (f->pid) send(f->fd, &what, 1, MSG_NOSIGNAL | MSG_DONTWAIT); }

static void stop(Film *f) {
    if (!f->pid) return;
    bloodcast_unwatch(f->fd);
    close(f->fd);
    kill(f->pid, SIGKILL);
    while (waitpid(f->pid, NULL, 0) < 0 && errno == EINTR) {}
    munmap(f->turns, (size_t)f->px_w * (size_t)f->px_h * 4 * TURNS);
    f->pid = 0, f->turns = NULL, f->turn = -1;
}

static void film_said(void *data) {
    Film *f = data;
    uint8_t said[16];
    ssize_t n = recv(f->fd, said, sizeof said, MSG_DONTWAIT);
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
    if (n <= 0 || memchr(said, NEVER, (size_t)n)) {
        if (n > 0) never = true;
        stop(f);
        f->asked = f->wanted = false;
        f->failed = bloodcast_now_ns();
        return draw_again();
    }
    for (ssize_t i = 0; i < n; i++) {
        if (said[i] >= TURNS) continue;
        if (f->turn >= 0) tell(f, (uint8_t)f->turn);
        f->turn = said[i];
    }
    draw_again();
}

static void play(Film *f, const char *file) {
    size_t size = (size_t)f->px_w * (size_t)f->px_h * 4 * TURNS;
    int ends[2], fd = memfd_create("film", MFD_CLOEXEC);
    if (fd < 0) return;
    void *turns = ftruncate(fd, (off_t)size) ? MAP_FAILED : mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
    if (turns == MAP_FAILED || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends)) {
        if (turns != MAP_FAILED) munmap(turns, size);
        close(fd);
        return;
    }
    char wide[16], high[16];
    snprintf(wide, sizeof wide, "%d", f->px_w), snprintf(high, sizeof high, "%d", f->px_h);
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, ends[1], 0);
    posix_spawn_file_actions_adddup2(&files, fd, 1);
    char *argv[] = { "omakey", "--film", (char *)file, wide, high, NULL };
    bool ok = posix_spawn(&f->pid, "/proc/self/exe", &files, NULL, argv, environ) == 0;
    posix_spawn_file_actions_destroy(&files);
    close(ends[1]), close(fd);
    if (!ok) {
        close(ends[0]), munmap(turns, size);
        f->pid = 0;
        return;
    }
    f->fd = ends[0], f->turns = turns, f->turn = -1;
    bloodcast_watch(f->fd, film_said, f);
}

// --- Its file

static void go(Film *f);

static void got_film(Text *said, void *data) {
    char *url = data, *path = keep(url, "webm", said, "\x1A\x45\xDF\xA3");
    Film *f = film_at(url);
    // Without an answer the picture stays, and later is another try.
    if (f && !path) f->asked = false, f->failed = bloodcast_now_ns();
    // It can have been asked for twice, when it was out of sight meanwhile.
    if (f && path && !f->pid) play(f, path);
    if (f && path) go(f);
    free(path), free(url);
}

// From the last time, or from GitHub.
static void ask(Film *f) {
    if (never || f->asked || (f->failed && bloodcast_now_ns() - f->failed < AGAIN)) return;
    f->asked = true;
    char *file = place_of(f->url, "webm");
    // Beside the one for macOS there is one that every Linux can play.
    if (file && access(file, R_OK) == 0) play(f, file);
    else fetch(f->url, "webm", got_film);
    free(file);
}

static void go(Film *f) {
    if (!f->seen || !f->wanted) return tell(f, STAY);
    if (!f->pid) ask(f);
    tell(f, GO);
}

// --- What Blood says

typedef struct { char *url; int w, h; } Pose;

static void posed(void *data, const uint8_t *rgba) {
    Pose *p = data;
    Film *f = film_at(p->url);
    Window *w = bloodcast_palette_window();
    if (rgba && f && !f->image && w && w->gpu && f->px_w == p->w && f->px_h == p->h) {
        f->image = (uint32_t)bloodcast_gpu_image(w->gpu, IMAGE_EXTERNAL | (uint32_t)(f - films + 1), rgba, (uint64_t)p->w * (uint64_t)p->h * 4, (uint32_t)p->w, (uint32_t)p->h);
        draw_again();
    }
    free(p->url), free(p);
}

static void show_still(Film *f, const char *file) {
    const Window *w = bloodcast_palette_window();
    Pose *p = w ? malloc(sizeof *p) : NULL;
    if (!p) return;
    *p = (Pose){ strdup(f->url), f->px_w, f->px_h };
    bloodcast_picture_ask((PictureBox){ PICTURE_ICON, (uint32_t)f->px_w, (uint32_t)f->px_h, w->scale, 0 }, file, NULL, 0, posed, p);
}

static void got_still(Text *said, void *data) {
    char *url = data, *path = keep(url, "jpg", said, "\xFF\xD8\xFF");
    Film *f = film_at(url);
    if (f && path) show_still(f, path);
    else if (f) f->posed = false, f->unposed = bloodcast_now_ns();
    free(path), free(url);
}

static void pose(Film *f) {
    if (f->posed || (f->unposed && bloodcast_now_ns() - f->unposed < AGAIN)) return;
    f->posed = true;
    char *file = place_of(f->url, "jpg");
    if (file && access(file, R_OK) == 0) show_still(f, file);
    else fetch(f->url, "jpg", got_still);
    free(file);
}

static void drop_image(Film *f) {
    const Window *w = bloodcast_palette_window();
    if (f->image && w && w->gpu) bloodcast_gpu_image_release(w->gpu, f->image);
    f->image = 0;
    f->posed = false;
}

static void end(Film *f) {
    stop(f);
    drop_image(f);
    free(f->url);
    *f = (Film){};
}

void bloodcast_films_end(void) { for (int i = 0; i < FILMS; i++) if (films[i].url) end(&films[i]); }

// Lays the films over the notes. `urls` has one in each line, and `rects` x, y, width, height and opacity of each, in
// points from the window's top left. Those that are not named any more go.
// Always 0: the window draws them itself, together with the words.
uint64_t bloodcast_films(const uint8_t *urls, size_t len, const float *rects, size_t count) {
    static bool any;
    const Window *w = bloodcast_palette_window();
    if (!w || !w->visible) count = 0;
    if (!count && !any) return 0;
    bool named[FILMS] = {};
    char *all = bloodcast_text_of(urls, len), *rest = all;
    for (size_t i = 0; i + 4 < count && rest; i += 5) {
        char *url = strsep(&rest, "\n"), name[88], tag[88];
        const float *r = rects + i;
        Film *f = film_at(url);
        if (!f && name_of(url, name, tag)) {
            for (int k = 0; k < FILMS && !f; k++) if (!films[k].url) f = &films[k];
            if (f) *f = (Film){ .url = strdup(url), .wanted = !never && !bloodcast_less_motion(), .turn = -1 };
        }
        if (!f) continue;
        named[f - films] = true;
        int px_w = (int)lroundf(r[2] * w->scale), px_h = (int)lroundf(r[3] * w->scale);
        if (px_w != f->px_w || px_h != f->px_h) {
            stop(f), drop_image(f);
            f->asked = false;
            f->px_w = px_w, f->px_h = px_h;
        }
        // On whole pixels, so that it is as sharp as it was made.
        const float x = bloodcast_from_right() ? w->w_pt - r[0] - r[2] : r[0];
        f->x = roundf(x * w->scale) / w->scale, f->y = roundf(r[1] * w->scale) / w->scale;
        f->w = (float)px_w / w->scale, f->h = (float)px_h / w->scale;
        f->shown = r[4];
        pose(f);
        bool seen = f->shown > 0 && f->y < w->h_pt && f->y + f->h > w->look.fade.head;
        if (seen != f->seen || (seen && f->wanted && !f->pid)) f->seen = seen, go(f);
        // One that comes next is fetched before it does.
        else if (!seen && f->wanted) ask(f);
    }
    free(all);
    any = false;
    for (int i = 0; i < FILMS; i++) {
        if (!films[i].url) continue;
        if (named[i]) any = true;
        else end(&films[i]);
    }
    return 0;
}

void bloodcast_films_go(uint64_t window) { (void)window; }

// Plays the film, or stops it.
void bloodcast_film_press(const uint8_t *url, size_t len) {
    char *text = bloodcast_text_of(url, len);
    Film *f = film_at(text);
    if (never) bloodcast_open(0, url, len);
    else if (f) {
        f->wanted = !f->wanted;
        go(f);
        draw_again();
    }
    free(text);
}

// --- On the screen

static void *longer(void **kept, size_t *room, const void *items, size_t count, size_t more, size_t size, size_t before) {
    if ((count + more) * size > *room) {
        *room = (count + more) * 2 * size;
        free(*kept);
        if (!(*kept = malloc(*room))) abort();
    }
    if (count) memcpy((char *)*kept + before * size, items, count * size);
    return *kept;
}

// How much of what lies `y` points down is not faded, as the words around it are.
static float unfaded(const Window *w, float y) {
    const typeof(w->look.fade) *f = &w->look.fade;
    float a = f->top > 0 ? (y - f->head) / f->top : 1, b = f->whole > f->gone ? (w->h_pt - y - f->gone) / (f->whole - f->gone) : 1;
    a = fminf(1, fmaxf(0, fminf(a, b)));
    return a * a * (3 - 2 * a);
}

// Adds the films to one of Blood's frames: each over the words, and the button of one that stands still over that.
void bloodcast_films_in(Window *w, BloodcastFrame *f) {
    static void *kept[3];
    static size_t room[3];
    int count = 0;
    for (int i = 0; i < FILMS; i++) count += films[i].url && films[i].shown > 0;
    if (!count || !w->gpu || f->clip_count + FILMS > 0xFFFF) return;
    ImageInst *images = longer(&kept[1], &room[1], f->images, f->image_count, 2 * FILMS, sizeof *images, 0);
    ClipRect *clips = longer(&kept[2], &room[2], f->clips, f->clip_count, FILMS, sizeof *clips, 0);
    QuadInst buttons[FILMS], empty[FILMS];
    size_t still = 0, waiting = 0;
    for (int i = 0; i < FILMS; i++) {
        Film *m = &films[i];
        if (!m->url || !(m->shown > 0)) continue;
        if (m->turn >= 0) {
            size_t one = (size_t)m->px_w * (size_t)m->px_h * 4;
            uint32_t got = (uint32_t)bloodcast_gpu_image(w->gpu, IMAGE_EXTERNAL | (uint32_t)(i + 1), m->turns + (size_t)m->turn * one, one, (uint32_t)m->px_w, (uint32_t)m->px_h);
            if (got) m->image = got;
            tell(m, (uint8_t)m->turn);
            m->turn = -1;
        }
        // It starts below the search field, where the notes do.
        float off = fmaxf(0, w->look.fade.head - m->y);
        if (off >= m->h) continue;
        _Float16 a = (_Float16)m->shown;
        clips[f->clip_count] = (ClipRect){ .rect = { m->x, m->y, m->w, m->h }, .radii = { BEND, BEND, BEND, BEND } };
        // What stands there until the picture comes.
        if (!m->image) {
            _Float16 grey = 0.07f * a, b = BEND;
            empty[waiting++] = (QuadInst){ .rect = { m->x, m->y + off, m->w, m->h - off }, .kind = QUAD_RECT, .radii = { b, b, b, b }, .fill = { grey, grey, grey, 2 * grey } };
        } else images[f->image_count++] = (ImageInst){
            .rect = { m->x, m->y + off, m->w, m->h - off }, .uv = { 0, off / m->h, 1, 1 }, .tint = { a, a, a, a }, .image = m->image,
            .flags = 255u << 8 | FLAG_CLIP_INDEX | (uint32_t)f->clip_count++ << 16,
        };
        float x = m->x + m->w / 2, y = m->y + m->h / 2, much = m->shown * unfaded(w, y);
        if (m->wanted || much <= 0) continue;
        _Float16 r = PLAY / 2, seen = (_Float16)much, dark = w->look.light ? 0.55f : 0;
        buttons[still++] = (QuadInst){ .rect = { roundf(x) - PLAY / 2, roundf(y) - PLAY / 2, PLAY, PLAY }, .kind = QUAD_GLASS_PILL, .flags = FLAG_OVERLAY, .radii = { r, r, r, r }, .border = { 1, GLASS_REGULAR, 0, seen }, .fill = { 0, 0, 0, dark } };
        static uint32_t sign;
        static float sign_scale;
        static const BloodcastGpu *sign_on;
        size_t side = (size_t)lroundf(PLAY * w->scale);
        if (sign_scale != w->scale || sign_on != w->gpu) {
            uint8_t *rgba = calloc(side, side * 4);
            if (rgba && bloodcast_glyph("play.fill", 20, w->scale, 0xFFFFFF, side, false, rgba)) sign = (uint32_t)bloodcast_gpu_image(w->gpu, IMAGE_EXTERNAL | (FILMS + 1), rgba, side * side * 4, (uint32_t)side, (uint32_t)side);
            free(rgba);
            sign_scale = w->scale, sign_on = w->gpu;
        }
        // A triangle looks right a little right of the middle.
        if (sign) images[f->image_count++] = (ImageInst){ .rect = buttons[still - 1].rect + (F4){ 2, 0, 0, 0 }, .uv = { 0, 0, 1, 1 }, .tint = { seen, seen, seen, seen }, .image = sign, .flags = FLAG_OVERLAY };
    }
    if (still || waiting) {
        // The buttons under the glass that was there before them, and what is empty over the window's own ground.
        QuadInst *quads = longer(&kept[0], &room[0], f->quads, f->quad_count, still + waiting, sizeof *quads, still);
        memcpy(quads, buttons, still * sizeof *quads);
        memcpy(quads + still + f->quad_count, empty, waiting * sizeof *quads);
        f->quads = quads;
        f->quad_count += still + waiting;
    }
    f->images = images;
    f->clips = clips;
}

// --- In the process beside it

// What of GStreamer is used, with the numbers that its headers have for it and never change.
enum { PLAYING = 4, TIME = 3, FLUSH_TO_KEY = 1 | 4, FAILED = 1 << 1 };
typedef struct { uint8_t object[64]; void *pool; uint64_t at, decoded, takes; } Buffer;
static struct {
    int (*start)(int *, char ***, void **);
    void *(*parse)(const char *, void **);
    void *(*part)(void *, const char *);
    void (*set)(void *, const char *, ...);
    int (*state)(void *, int);
    int (*seek)(void *, int, int, int64_t);
    void *(*bus)(void *);
    void *(*heard)(void *, int);
    void *(*pull)(void *, uint64_t);
    int (*over)(void *);
    Buffer *(*buffer)(void *);
    size_t (*copy)(Buffer *, size_t, void *, size_t);
    void (*drop)(void *);
} gst;

static bool load(void) {
    void *lib = dlopen("libgstreamer-1.0.so.0", RTLD_NOW), *app = dlopen("libgstapp-1.0.so.0", RTLD_NOW);
    if (!lib || !app) return false;
#define FIND(into, name, from) if (!(*(void **)&gst.into = dlsym(from, name))) return false
    FIND(start, "gst_init_check", lib); FIND(parse, "gst_parse_launch", lib); FIND(part, "gst_bin_get_by_name", lib);
    FIND(set, "g_object_set", lib); FIND(state, "gst_element_set_state", lib); FIND(seek, "gst_element_seek_simple", lib);
    FIND(bus, "gst_element_get_bus", lib); FIND(heard, "gst_bus_pop_filtered", lib); FIND(pull, "gst_app_sink_try_pull_sample", app);
    FIND(over, "gst_app_sink_is_eos", app); FIND(buffer, "gst_sample_get_buffer", lib); FIND(copy, "gst_buffer_extract", lib);
    FIND(drop, "gst_mini_object_unref", lib);
#undef FIND
    return gst.start(NULL, NULL, NULL);
}

static struct { bool goes, taken[TURNS]; } now;

// Takes what Omakey says, for `ms` at most, or until it says something below 0. Without Omakey there is no film.
static void obey(int ms) {
    uint8_t said[16];
    struct pollfd more = { 0, POLLIN, 0 };
    if (poll(&more, 1, ms) <= 0) return;
    ssize_t n = read(0, said, sizeof said);
    if (n <= 0) _exit(0);
    for (ssize_t i = 0; i < n; i++) {
        if (said[i] < TURNS) now.taken[said[i]] = false;
        else now.goes = said[i] == GO;
    }
}

static void say(uint8_t what) { if (send(0, &what, 1, MSG_NOSIGNAL) != 1) _exit(0); }

bool bloodcast_film_played(void) {
    if (!bloodcast_started_as("--film")) return false;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    const char *file = bloodcast_word(2), *wide = bloodcast_word(3), *high = bloodcast_word(4);
    size_t w = wide ? (size_t)atoi(wide) : 0, h = high ? (size_t)atoi(high) : 0, one = w * h * 4;
    uint8_t *turns = one ? mmap(NULL, one * TURNS, PROT_READ | PROT_WRITE, MAP_SHARED, 1, 0) : MAP_FAILED;
    if (turns == MAP_FAILED) _exit(1);
    // What GStreamer's parts have to say is not for a pipe of pictures.
    dup2(2, 1);
    char *line = bloodcast_format("filesrc name=file ! decodebin ! videoconvert ! videoscale add-borders=false ! video/x-raw,format=RGBA,width=%zu,height=%zu,pixel-aspect-ratio=1/1 ! appsink name=out sync=false max-buffers=6", w, h);
    void *film = load() ? gst.parse(line, NULL) : NULL, *from = film ? gst.part(film, "file") : NULL, *out = film ? gst.part(film, "out") : NULL;
    if (!from || !out) return say(NEVER), true;
    gst.set(from, "location", file, NULL);
    gst.state(film, PLAYING);
    void *bus = gst.bus(film);
    // When its first picture was due, what of it came before this round, and how far the last picture goes.
    uint64_t began = 0, rounds = 0, end = 0;
    for (;;) {
        while (!now.goes) {
            uint64_t from_here = bloodcast_now_ns();
            obey(-1);
            if (began) began += bloodcast_now_ns() - from_here;
        }
        obey(0);
        void *sample = gst.pull(out, 100000000);
        if (!sample) {
            if (gst.heard(bus, FAILED)) return say(NEVER), true;
            // Once more from the start.
            if (gst.over(out) && end) rounds += end, end = 0, gst.seek(film, TIME, FLUSH_TO_KEY, 0);
            continue;
        }
        Buffer *b = gst.buffer(sample);
        end = b->at + (b->takes + 1 ? b->takes : 16666667);
        if (!began) began = bloodcast_now_ns();
        uint64_t due = began + rounds + b->at;
        for (uint64_t at; now.goes && (at = bloodcast_now_ns()) + 500000 < due;) obey((int)((due - at + 500000) / 1000000));
        // One that comes too late is left out, as is one for which there is no room.
        int turn = 0;
        while (turn < TURNS && now.taken[turn]) turn++;
        if (turn < TURNS && bloodcast_now_ns() < due + 50000000) {
            gst.copy(b, 0, turns + (size_t)turn * one, one);
            now.taken[turn] = true;
            say((uint8_t)turn);
        }
        gst.drop(sample);
    }
}
