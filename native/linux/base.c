// Text, files and the loop that everything on Linux waits in.
#include "host.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// --- Text

char *bloodcast_text_of(const uint8_t *bytes, size_t len) {
    char *text = malloc(len + 1);
    if (!text) abort();
    if (len) memcpy(text, bytes, len);
    text[len] = 0;
    return text;
}

uint64_t bloodcast_put_text(const char *text, uint8_t *out, size_t cap) {
    size_t len = text ? strlen(text) : 0;
    if (!len || len > cap) return 0;
    memcpy(out, text, len);
    return len;
}

char *bloodcast_format(const char *format, ...) {
    va_list args;
    va_start(args, format);
    char *text = NULL;
    if (vasprintf(&text, format, args) < 0) abort();
    va_end(args);
    return text;
}

void bloodcast_add_bytes(Text *t, const void *more, size_t len) {
    if (t->len + len + 1 > t->cap) {
        t->cap = (t->len + len + 1) * 2;
        t->data = realloc(t->data, t->cap);
        if (!t->data) abort();
    }
    if (len) memcpy(t->data + t->len, more, len);
    t->len += len;
    t->data[t->len] = 0;
}

void bloodcast_add(Text *t, const char *more) { bloodcast_add_bytes(t, more, strlen(more)); }

char *bloodcast_read_file(const char *path, size_t *len) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    Text t = {};
    char part[16384];
    for (;;) {
        ssize_t n = read(fd, part, sizeof part);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || t.len > 64u << 20) {
            free(t.data);
            close(fd);
            return NULL;
        }
        bloodcast_add_bytes(&t, part, (size_t)n);
        if (n == 0) break;
    }
    close(fd);
    if (len) *len = t.len;
    return t.data;
}

static char *kept_path(const char *name) {
    const char *state = getenv("XDG_STATE_HOME");
    return state && state[0] == '/' ? bloodcast_format("%s/omakey/%s", state, name) : bloodcast_format("%s/.local/state/omakey/%s", bloodcast_home(), name);
}

char *bloodcast_kept(const char *name) {
    char *path = kept_path(name), *text = bloodcast_read_file(path, NULL);
    free(path);
    if (text && !*text) free(text), text = NULL;
    return text;
}

void bloodcast_keep(const char *name, const char *text) {
    char *path = kept_path(name);
    // The folders on the way there.
    for (char *slash = strchr(path + 1, '/'); slash; slash = strchr(slash + 1, '/')) *slash = 0, mkdir(path, 0700), *slash = '/';
    if (!text) unlink(path);
    else {
        FILE *f = fopen(path, "we");
        if (f) fchmod(fileno(f), 0600), fputs(text, f), fclose(f);
    }
    free(path);
}

static uint32_t crc_of(uint32_t crc, const uint8_t *bytes, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= bytes[i];
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    return ~crc;
}

static void add_u32(Text *t, uint32_t v) { bloodcast_add_bytes(t, (uint8_t[]){ v >> 24, v >> 16, v >> 8, v }, 4); }

static void add_chunk(Text *t, const char *name, const Text *body) {
    add_u32(t, (uint32_t)body->len);
    size_t at = t->len;
    bloodcast_add_bytes(t, name, 4);
    bloodcast_add_bytes(t, body->data, body->len);
    add_u32(t, crc_of(0, (uint8_t *)t->data + at, body->len + 4));
}

bool bloodcast_write_png(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h) {
    Text head = {}, body = {}, none = {}, file = {};
    add_u32(&head, w);
    add_u32(&head, h);
    bloodcast_add_bytes(&head, "\x08\x06\0\0", 5);
    bloodcast_add_bytes(&body, "\x78\x01", 2);
    uint32_t a = 1, b = 0;
    size_t row = (size_t)w * 4 + 1;
    uint8_t *line = calloc(1, row);
    for (uint32_t y = 0; line && y < h; y++) {
        memcpy(line + 1, rgba + (size_t)y * w * 4, row - 1);
        for (size_t i = 0; i < row; i++) {
            a = (a + line[i]) % 65521;
            b = (b + a) % 65521;
        }
        for (size_t at = 0; at < row; at += 65535) {
            uint16_t n = (uint16_t)(row - at < 65535 ? row - at : 65535);
            bloodcast_add_bytes(&body, (uint8_t[]){ y + 1 == h && at + n == row, n, n >> 8, ~n, (uint8_t)(~n >> 8) }, 5);
            bloodcast_add_bytes(&body, line + at, n);
        }
    }
    free(line);
    add_u32(&body, b << 16 | a);
    bloodcast_add_bytes(&file, "\x89PNG\r\n\x1a\n", 8);
    add_chunk(&file, "IHDR", &head);
    add_chunk(&file, "IDAT", &body);
    add_chunk(&file, "IEND", &none);
    FILE *out = fopen(path, "wbe");
    bool ok = out && fwrite(file.data, 1, file.len, out) == file.len;
    if (out) ok = fclose(out) == 0 && ok;
    free(head.data), free(body.data), free(none.data), free(file.data);
    return ok;
}

// --- Places

const char *bloodcast_home(void) {
    const char *home = getenv("HOME");
    return home && home[0] == '/' ? home : "";
}

static const char *base_folder(char **kept, const char *name, const char *fallback) {
    if (!*kept) {
        const char *set = getenv(name);
        // The specification says to ignore a relative one.
        *kept = set && set[0] == '/' ? strdup(set) : bloodcast_format("%s/%s", bloodcast_home(), fallback);
    }
    return *kept;
}

const char *bloodcast_config_home(void) { static char *kept; return base_folder(&kept, "XDG_CONFIG_HOME", ".config"); }
const char *bloodcast_cache_home(void) { static char *kept; return base_folder(&kept, "XDG_CACHE_HOME", ".cache"); }
const char *bloodcast_data_home(void) { static char *kept; return base_folder(&kept, "XDG_DATA_HOME", ".local/share"); }

char *bloodcast_own_file(const char *name) {
    char self[4096];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    char *end = n > 0 ? (self[n] = 0, strrchr(self, '/')) : NULL;
    if (!end) return NULL;
    *end = 0;
    const char *const places[][2] = {{self, "/../share/omakey"}, {bloodcast_data_home(), "/omakey"}, {self, "/assets/linux"}, {self, "/assets"}, {self, "/build"}};
    for (size_t i = 0; i < sizeof places / sizeof *places; i++) {
        char *path = bloodcast_format("%s%s/%s", places[i][0], places[i][1], name);
        if (access(path, R_OK) == 0) return path;
        free(path);
    }
    return NULL;
}

const char *bloodcast_self_path(void) {
    static char path[4096];
    if (!path[0]) {
        // An AppImage runs from a folder that goes away with it.
        const char *image = getenv("APPIMAGE");
        ssize_t n = 0;
        if (image && image[0] == '/') snprintf(path, sizeof path, "%s", image);
        else if ((n = readlink("/proc/self/exe", path, sizeof path - 1)) > 0) path[n] = 0;
    }
    return path;
}

uint64_t bloodcast_replaced(void) {
    static bool told;
    static const char gone[] = " (deleted)";
    char path[4096];
    ssize_t n = told ? 0 : readlink("/proc/self/exe", path, sizeof path - 1);
    size_t end = n > (ssize_t)sizeof gone - 1 ? (size_t)n - (sizeof gone - 1) : 0;
    if (!end) return 0;
    path[n] = 0;
    if (strcmp(path + end, gone)) return 0;
    path[end] = 0;
    return told = access(path, X_OK) == 0;
}

// Neither X11 nor Wayland has it.
void bloodcast_hide_keys(uint64_t asked) { (void)asked; }

Desktop bloodcast_desktop(void) {
    static int kept = -1;
    if (kept >= 0) return (Desktop)kept;
    static const struct { const char *name; Desktop is; } known[] = {
        { "GNOME", DESKTOP_GNOME }, { "ubuntu", DESKTOP_GNOME }, { "Unity", DESKTOP_GNOME }, { "KDE", DESKTOP_KDE }, { "sway", DESKTOP_SWAY },
        { "Hyprland", DESKTOP_HYPRLAND }, { "COSMIC", DESKTOP_COSMIC }, { "niri", DESKTOP_NIRI },
    };
    kept = DESKTOP_OTHER;
    char *all = strdup(getenv("XDG_CURRENT_DESKTOP") ?: ""), *rest = all;
    for (char *name; kept == DESKTOP_OTHER && (name = strsep(&rest, ":"));) {
        for (size_t i = 0; i < sizeof known / sizeof *known; i++) if (!strcasecmp(name, known[i].name)) kept = (int)known[i].is;
    }
    free(all);
    if (kept == DESKTOP_OTHER && getenv("SWAYSOCK")) kept = DESKTOP_SWAY;
    if (kept == DESKTOP_OTHER && getenv("HYPRLAND_INSTANCE_SIGNATURE")) kept = DESKTOP_HYPRLAND;
    return (Desktop)kept;
}

// --- The loop

typedef struct { void (*run)(void *); void *data; } Task;
typedef struct { int fd; Task ready; } Watch;
typedef struct { unsigned id; uint64_t at; Task due; } Timer;

static Watch *watches;
static int watch_count, watch_cap;
static Timer *timers;
static int timer_count, timer_cap;
static unsigned last_timer;

static pthread_mutex_t tasks_lock = PTHREAD_MUTEX_INITIALIZER;
static Task *tasks;
static size_t task_count, task_cap;
static atomic_bool woken;
static int wake_fd = -1;
static bool (*turns[4])(void);
static int turn_count;

uint64_t bloodcast_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

__attribute__((constructor)) static void open_wake(void) { wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); }

static void ring(void) {
    uint64_t one = 1;
    ssize_t written = write(wake_fd, &one, sizeof one);
    (void)written; // It fails only when it is ringing already.
}

void bloodcast_wake_loop(void) {
    atomic_store(&woken, true);
    ring();
}

void bloodcast_on_main(void (*run)(void *), void *data) {
    pthread_mutex_lock(&tasks_lock);
    if (task_count == task_cap) {
        task_cap = task_cap ? task_cap * 2 : 16;
        tasks = realloc(tasks, task_cap * sizeof *tasks);
        if (!tasks) abort();
    }
    tasks[task_count++] = (Task){ run, data };
    pthread_mutex_unlock(&tasks_lock);
    ring();
}

void bloodcast_watch(int fd, void (*ready)(void *), void *data) {
    if (fd < 0) return;
    bloodcast_unwatch(fd);
    if (watch_count == watch_cap) {
        watch_cap = watch_cap ? watch_cap * 2 : 32;
        watches = realloc(watches, (size_t)watch_cap * sizeof *watches);
        if (!watches) abort();
    }
    watches[watch_count++] = (Watch){ fd, { ready, data } };
}

void bloodcast_unwatch(int fd) {
    for (int i = 0; i < watch_count; i++) {
        if (watches[i].fd != fd) continue;
        watches[i] = watches[--watch_count];
        return;
    }
}

unsigned bloodcast_after(uint32_t ms, void (*due)(void *), void *data) {
    if (timer_count == timer_cap) {
        timer_cap = timer_cap ? timer_cap * 2 : 16;
        timers = realloc(timers, (size_t)timer_cap * sizeof *timers);
        if (!timers) abort();
    }
    if (!++last_timer) last_timer = 1;
    timers[timer_count++] = (Timer){ last_timer, bloodcast_now_ns() + ms * 1000000ull, { due, data } };
    return last_timer;
}

void bloodcast_cancel(unsigned timer) {
    for (int i = 0; timer && i < timer_count; i++) {
        if (timers[i].id != timer) continue;
        timers[i] = timers[--timer_count];
        return;
    }
}

static void run_tasks(void) {
    pthread_mutex_lock(&tasks_lock);
    Task *all = tasks;
    size_t count = task_count;
    tasks = NULL;
    task_count = task_cap = 0;
    pthread_mutex_unlock(&tasks_lock);
    for (size_t i = 0; i < count; i++) all[i].run(all[i].data);
    free(all);
}

static void run_timers(void) {
    uint64_t now = bloodcast_now_ns();
    // One that is set from here on waits for the next turn, however short it is.
    unsigned newest = last_timer;
    for (int i = 0; i < timer_count;) {
        if (timers[i].at > now || timers[i].id > newest) {
            i++;
            continue;
        }
        Task due = timers[i].due;
        timers[i] = timers[--timer_count];
        due.run(due.data);
        i = 0;
    }
}

static int until_timer(int ms) {
    uint64_t now = bloodcast_now_ns();
    for (int i = 0; i < timer_count; i++) {
        int left = timers[i].at <= now ? 0 : (int)((timers[i].at - now + 999999) / 1000000);
        if (left < ms) ms = left;
    }
    return ms;
}

void bloodcast_each_turn(bool (*turn)(void)) {
    if (turn_count == 4) abort();
    turns[turn_count++] = turn;
}

void bloodcast_pump(uint32_t ms) {
    for (int i = 0; i < turn_count; i++) if (turns[i]()) ms = 0;
    static struct pollfd *fds;
    static int fd_cap;
    int count = watch_count;
    if (count >= fd_cap) {
        fd_cap = watch_cap + 1;
        fds = realloc(fds, (size_t)fd_cap * sizeof *fds);
        if (!fds) abort();
    }
    fds[0] = (struct pollfd){ wake_fd, POLLIN, 0 };
    for (int i = 0; i < count; i++) fds[i + 1] = (struct pollfd){ watches[i].fd, POLLIN, 0 };
    int wait = atomic_load(&woken) ? 0 : until_timer(ms > 60000 ? 60000 : (int)ms);
    if (poll(fds, (nfds_t)count + 1, wait) > 0) {
        if (fds[0].revents) {
            uint64_t rung;
            ssize_t got = read(wake_fd, &rung, sizeof rung);
            (void)got;
        }
        for (int i = 1; i <= count; i++) {
            if (!fds[i].revents) continue;
            // The list may have changed since: one handler can end another's.
            for (int k = 0; k < watch_count; k++) {
                if (watches[k].fd != fds[i].fd) continue;
                Task ready = watches[k].ready;
                ready.run(ready.data);
                break;
            }
        }
    }
    run_tasks();
    run_timers();
}

bool bloodcast_take_wake(void) { return atomic_exchange(&woken, false); }

// --- Work beside the loop

static pthread_mutex_t work_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work_there = PTHREAD_COND_INITIALIZER;
static Task *work;
static size_t work_count, work_cap;
static bool working;

static void *worker(void *unused) {
    (void)unused;
    pthread_mutex_lock(&work_lock);
    for (;;) {
        if (!work_count) {
            // The thread ends when nothing more comes, and its memory goes back.
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_sec += 5;
            while (!work_count) if (pthread_cond_timedwait(&work_there, &work_lock, &until) == ETIMEDOUT) break;
            if (!work_count) break;
        }
        Task next = work[0];
        memmove(work, work + 1, --work_count * sizeof *work);
        pthread_mutex_unlock(&work_lock);
        next.run(next.data);
        pthread_mutex_lock(&work_lock);
    }
    working = false;
    pthread_mutex_unlock(&work_lock);
    return NULL;
}

void bloodcast_in_background(void (*run)(void *), void *data) {
    pthread_mutex_lock(&work_lock);
    if (work_count == work_cap) {
        work_cap = work_cap ? work_cap * 2 : 16;
        work = realloc(work, work_cap * sizeof *work);
        if (!work) abort();
    }
    work[work_count++] = (Task){ run, data };
    pthread_t thread;
    if (!working && pthread_create(&thread, NULL, worker, NULL) == 0) {
        pthread_detach(thread);
        working = true;
    }
    pthread_cond_signal(&work_there);
    pthread_mutex_unlock(&work_lock);
}

// --- Older systems

// From glibc 2.38 on, C23 reads numbers with functions of new names, which an older one lacks. The only difference is
// that they know "0b1". These have the old ones do it, so that what is built on a new system runs on glibc 2.34.
#define OLD(result, name, ...) extern result old_##name(__VA_ARGS__) __asm__(#name)
OLD(long, strtol, const char *, char **, int);
OLD(unsigned long, strtoul, const char *, char **, int);
OLD(long long, strtoll, const char *, char **, int);
OLD(unsigned long long, strtoull, const char *, char **, int);
OLD(int, vsscanf, const char *, const char *, va_list);
OLD(int, vfscanf, FILE *, const char *, va_list);
long __isoc23_strtol(const char *from, char **end, int base) { return old_strtol(from, end, base); }
unsigned long __isoc23_strtoul(const char *from, char **end, int base) { return old_strtoul(from, end, base); }
long long __isoc23_strtoll(const char *from, char **end, int base) { return old_strtoll(from, end, base); }
unsigned long long __isoc23_strtoull(const char *from, char **end, int base) { return old_strtoull(from, end, base); }
int __isoc23_sscanf(const char *from, const char *format, ...) {
    va_list all;
    va_start(all, format);
    int n = old_vsscanf(from, format, all);
    va_end(all);
    return n;
}
int __isoc23_fscanf(FILE *from, const char *format, ...) {
    va_list all;
    va_start(all, format);
    int n = old_vfscanf(from, format, all);
    va_end(all);
    return n;
}
