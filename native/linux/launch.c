// Starting apps and commands, and telling of those that went wrong.
#include "desktop.h"
#include "clipboard.h"
#include "window.h"
#include "terminal.h"
#include "wayland-protocols.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include "talk.h"
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

// --- Runs. A run is named by its number.

#define MAX_FAILURES 16
static uint64_t failures[MAX_FAILURES];
static size_t failure_count;
static uint64_t runs;
static int under_way;

typedef struct { uint64_t number, from; pid_t pid; int fd; bool kept, is_app; } Run;

bool bloodcast_runs_under_way(void) { return under_way > 0; }

static void note_failure(uint64_t run, int code) {
    if (failure_count < MAX_FAILURES) failures[failure_count++] = run * 256 + (uint64_t)(code & 255);
    bloodcast_wake_loop();
}

// The next run that went wrong, as its number * 256 + exit code, or 0.
uint64_t bloodcast_run_failure(void) {
    if (!failure_count) return 0;
    uint64_t first = failures[0];
    memmove(failures, failures + 1, --failure_count * sizeof *failures);
    return first;
}

// What a run prints, kept in a file until Bloodcast drops it.
typedef struct Kept { struct Kept *next; uint64_t run, cut; pid_t pid; int fd, code; bool over, told; Terminal *terminal; } Kept;
static Kept *all_kept;

static Kept *kept_of(uint64_t run) {
    Kept *k = all_kept;
    while (k && k->run != run) k = k->next;
    return k;
}

static void keep_run(uint64_t run, pid_t pid, int fd) {
    Kept *k = calloc(1, sizeof *k), **last = &all_kept;
    if (!k) abort();
    *k = (Kept){ .run = run, .pid = pid, .fd = fd };
    while (*last) last = &(*last)->next;
    *last = k;
}

// The next run that ended whose output is kept, as its number * 256 + exit code, or 0.
uint64_t bloodcast_run_over(void) {
    Kept *k = all_kept;
    while (k && (!k->over || k->told)) k = k->next;
    if (!k) return 0;
    k->told = true;
    return k->run * 256 + (uint64_t)(k->code & 255);
}

// The most of it that stays on the disk, so that a command that prints without end does not fill it.
#define MOST_KEPT (64ull << 20)

// How many bytes `run` has printed so far.
uint64_t bloodcast_run_size(uint64_t run) {
    Kept *k = kept_of(run);
    struct stat st;
    if (!k || fstat(k->fd, &st)) return 0;
    uint64_t size = (uint64_t)st.st_size;
    if (size > k->cut + MOST_KEPT) {
        uint64_t cut = (size - (1ull << 20)) & ~0xffffull;
        if (fallocate(k->fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, (off_t)k->cut, (off_t)(cut - k->cut)) == 0) k->cut = cut;
    }
    return size;
}

// Writes what `run` printed, from the byte `from` on. Returns how many bytes that is.
uint64_t bloodcast_run_read(uint64_t run, uint64_t from, uint8_t *out, size_t cap) {
    Kept *k = kept_of(run);
    ssize_t n = k ? pread(k->fd, out, cap, (off_t)from) : 0;
    return n > 0 ? (uint64_t)n : 0;
}

// Forgets what `run` printed.
void bloodcast_run_drop(uint64_t run) {
    for (Kept **at = &all_kept, *k; (k = *at); at = &k->next) {
        if (k->run != run) continue;
        *at = k->next;
        pulse_terminal_close(k->terminal, false);
        close(k->fd);
        free(k);
        return;
    }
}

// Ends `run` and what it started, as Ctrl+C in a terminal does, or with `force` without asking. Returns whether it ran.
uint64_t bloodcast_run_stop(uint64_t run, uint64_t force) {
    Kept *k = kept_of(run);
    return k && !k->over && kill(-k->pid, force ? SIGKILL : SIGINT) == 0;
}

static void ended(void *data) {
    Run *run = data;
    int status = 0;
    bloodcast_unwatch(run->fd);
    close(run->fd);
    if (waitpid(run->pid, &status, WNOHANG) == run->pid) {
        int code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
        // How an app fares later on is its own affair. One that gives up at once did not start.
        Kept *k = run->kept ? kept_of(run->number) : NULL;
        if (k) {
            pulse_terminal_close(k->terminal, true);
            k->terminal = NULL;
            k->over = true;
            k->code = code;
            bloodcast_wake_loop();
        } else if (code && (!run->is_app || bloodcast_now_ns() - run->from < 3000000000ull)) note_failure(run->number, code);
    }
    if (!run->is_app) under_way--;
    free(run);
}

// Moves the child into a scope of its own, as the desktops do with what they start. It then outlives us even where
// we were started as a service, and does not count as our memory.
static void own_scope(pid_t pid, const char *unit) {
    DBusConnection *bus = bloodcast_bus();
    DBusMessage *call = bus ? dbus_message_new_method_call("org.freedesktop.systemd1", "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager", "StartTransientUnit") : NULL;
    if (!call) return;
    Text name = {};
    bloodcast_add(&name, "app-bloodcast-");
    for (const char *c = unit && *unit ? unit : "command"; *c; c++) {
        if (isalnum((unsigned char)*c) || strchr("._:", *c)) bloodcast_add_bytes(&name, c, 1);
        else {
            char hex[8];
            snprintf(hex, sizeof hex, "\\x%02x", (unsigned char)*c);
            bloodcast_add(&name, hex);
        }
    }
    char tail[40];
    snprintf(tail, sizeof tail, "-%d.scope", (int)pid);
    bloodcast_add(&name, tail);
    const char *mode = "fail", *key = "PIDs", *collect = "CollectMode", *how = "inactive-or-failed";
    uint32_t id = (uint32_t)pid;
    DBusMessageIter all, props, prop, value, pids;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &name.data);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &mode);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "(sv)", &props);
    dbus_message_iter_open_container(&props, DBUS_TYPE_STRUCT, NULL, &prop);
    dbus_message_iter_append_basic(&prop, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&prop, DBUS_TYPE_VARIANT, "au", &value);
    dbus_message_iter_open_container(&value, DBUS_TYPE_ARRAY, "u", &pids);
    dbus_message_iter_append_basic(&pids, DBUS_TYPE_UINT32, &id);
    dbus_message_iter_close_container(&value, &pids);
    dbus_message_iter_close_container(&prop, &value);
    dbus_message_iter_close_container(&props, &prop);
    dbus_message_iter_open_container(&props, DBUS_TYPE_STRUCT, NULL, &prop);
    dbus_message_iter_append_basic(&prop, DBUS_TYPE_STRING, &collect);
    dbus_message_iter_open_container(&prop, DBUS_TYPE_VARIANT, "s", &value);
    dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &how);
    dbus_message_iter_close_container(&prop, &value);
    dbus_message_iter_close_container(&props, &prop);
    dbus_message_iter_close_container(&all, &props);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "(sa(sv))", &props);
    dbus_message_iter_close_container(&all, &props);
    bloodcast_ask(bus, call, 5000, NULL, NULL);
    free(name.data);
}

// --- Leave to come to the front

static void token_came(void *out, struct xdg_activation_token_v1 *token, const char *text) {
    (void)token;
    *(char **)out = strdup(text);
}
static const struct xdg_activation_token_v1_listener token_events = { token_came };

// A word that lets the app we start take the keyboard, to free, or NULL. The desktop gives it only to who has it. When
// GNOME gets no use of it, it is void after `ms`.
char *bloodcast_front_token_for(const char *app, uint32_t ms) {
    if (bloodcast_wl_places()) {
        static struct xdg_activation_v1 *activation;
        if (!activation) activation = bloodcast_wl_bind(&xdg_activation_v1_interface, 1);
        if (!activation) return NULL;
        char *out = NULL;
        struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(activation);
        xdg_activation_token_v1_add_listener(token, &token_events, &out);
        if (bloodcast_wl_seat()) xdg_activation_token_v1_set_serial(token, bloodcast_wl_serial(), bloodcast_wl_seat());
        struct wl_surface *surface = bloodcast_wl_surface();
        if (surface) xdg_activation_token_v1_set_surface(token, surface);
        if (app) xdg_activation_token_v1_set_app_id(token, app);
        xdg_activation_token_v1_commit(token);
        wl_display_roundtrip(bloodcast_wl());
        xdg_activation_token_v1_destroy(token);
        return out;
    }
    if (!bloodcast_x()) return NULL;
    static unsigned count;
    char *token = bloodcast_format("bloodcast-%d-%u-%s_TIME%u", (int)getpid(), ++count, app ? app : "app", bloodcast_x_time());
    if (bloodcast_wl() && bloodcast_desktop() == DESKTOP_GNOME) bloodcast_x_announce(token, ms);
    return token;
}

char *bloodcast_front_token(const char *app) {
    const char *path = app ? bloodcast_app_with_id(app) : NULL;
    char *text = path ? bloodcast_read_file(path, NULL) : NULL, *tells = text ? bloodcast_entry(text, "Desktop Entry", "StartupNotify", false) : NULL;
    // Only these say when they are there.
    char *token = bloodcast_front_token_for(app, tells && !strcmp(tells, "true") ? 3000 : 1000);
    free(tells);
    free(text);
    return token;
}

// Adds it to a call as what the caller knows about the desktop.
void bloodcast_add_token(DBusMessageIter *call, const char *token) {
    DBusMessageIter all, pair, value;
    dbus_message_iter_open_container(call, DBUS_TYPE_ARRAY, "{sv}", &all);
    static const char *const keys[] = { "desktop-startup-id", "activation-token" };
    for (int i = 0; token && i < 2; i++) {
        dbus_message_iter_open_container(&all, DBUS_TYPE_DICT_ENTRY, NULL, &pair);
        dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &keys[i]);
        dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, "s", &value);
        dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &token);
        dbus_message_iter_close_container(&pair, &value);
        dbus_message_iter_close_container(&all, &pair);
    }
    dbus_message_iter_close_container(call, &all);
}

// --- Processes

static bool ours(const char *entry) {
    static const char *const names[] = { "BLOODCAST_", "XDG_ACTIVATION_TOKEN=", "DESKTOP_STARTUP_ID=", "GIO_LAUNCHED_", "INVOCATION_ID=", "JOURNAL_STREAM=", "SYSTEMD_EXEC_PID=", "MANAGERPID=", "NOTIFY_SOCKET=" };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strncmp(entry, names[i], strlen(names[i]))) return true;
    return false;
}

// A file without a name for what a command prints. Unlike a pipe it never fills up, and nobody waits for something that
// the command left running.
static int unnamed_file(void) {
    int fd = open(bloodcast_cache_home(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    return fd < 0 ? memfd_create("printed", MFD_CLOEXEC) : fd;
}

// A pipe could fill up while the child is still waiting for us. This also keeps secrets out of its command line.
int bloodcast_input(const void *bytes, size_t len) {
    int fd = memfd_create("input", MFD_CLOEXEC);
    if (fd < 0) return -1;
    for (size_t at = 0; at < len;) {
        ssize_t n = write(fd, (const char *)bytes + at, len - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); return -1; }
        at += (size_t)n;
    }
    if (lseek(fd, 0, SEEK_SET) == 0) return fd;
    close(fd);
    return -1;
}

static uint64_t follow(pid_t pid, int fd, int kept, bool is_app) {
    bool keep = kept >= 0;
    Run *run = malloc(sizeof *run);
    if (!run) abort();
    uint64_t number = ++runs;
    if (fd >= 0) {
        *run = (Run){ number, bloodcast_now_ns(), pid, fd, keep, is_app };
        if (keep) keep_run(number, pid, kept);
        if (!is_app) under_way++;
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        bloodcast_watch(fd, ended, run);
    } else {
        free(run);
        if (kept >= 0) close(kept);
    }
    return number;
}

uint64_t bloodcast_follow_extension(int pid, int kept) {
    int fd = (int)syscall(SYS_pidfd_open, pid, 0);
    if (fd >= 0) return follow(pid, fd, kept, false);
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    close(kept);
    return 0;
}

// With `keep` 1 its output is kept for `bloodcast_run_read`, with 2 its error messages too. It reads from `in`, or with -1
// from nothing.
static uint64_t spawn(char *const *argv, const char *folder, const char *unit, bool is_app, uint64_t keep, int in) {
    // Mode 3 gives the child a controlling terminal. Only its rendered scrollback is kept.
    int kept = keep == 3 ? memfd_create("pulse-output", MFD_CLOEXEC) : keep ? unnamed_file() : -1;
    if (keep && kept < 0) return 0;
    Terminal *terminal = keep == 3 ? pulse_terminal_open(kept) : NULL;
    if (keep == 3 && !terminal) { close(kept); return 0; }
    char *token = is_app ? bloodcast_front_token(unit) : NULL;
    size_t n = 0;
    while (environ[n]) n++;
    char **env = calloc(n + 3, sizeof *env);
    char *words[2] = {};
    if (!env) abort();
    size_t k = 0;
    for (size_t i = 0; i < n; i++) if (!ours(environ[i]) && !(terminal && (!strncmp(environ[i], "TERM=", 5) || !strncmp(environ[i], "COLORTERM=", 10)))) env[k++] = environ[i];
    if (terminal) {
        env[k++] = "TERM=xterm-256color";
        env[k++] = "COLORTERM=truecolor";
    }
    if (token) {
        env[k++] = words[0] = bloodcast_format("DESKTOP_STARTUP_ID=%s", token);
        if (bloodcast_wl_places()) env[k++] = words[1] = bloodcast_format("XDG_ACTIVATION_TOKEN=%s", token);
    }

    posix_spawnattr_t how;
    posix_spawn_file_actions_t files;
    sigset_t none, usual;
    sigemptyset(&none);
    sigfillset(&usual);
    posix_spawnattr_init(&how);
    posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setsigdefault(&how, &usual);
    posix_spawn_file_actions_init(&files);
    if (terminal) {
        // After SETSID, opening the slave without O_NOCTTY assigns the controlling tty.
        posix_spawn_file_actions_addopen(&files, STDIN_FILENO, pulse_terminal_slave(terminal), O_RDWR, 0);
        posix_spawn_file_actions_adddup2(&files, STDIN_FILENO, STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&files, STDIN_FILENO, STDERR_FILENO);
    } else {
        if (in >= 0) posix_spawn_file_actions_adddup2(&files, in, STDIN_FILENO);
        else posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        if (keep) posix_spawn_file_actions_adddup2(&files, kept, STDOUT_FILENO);
        else posix_spawn_file_actions_addopen(&files, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        if (keep == 2) posix_spawn_file_actions_adddup2(&files, kept, STDERR_FILENO);
        else posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }
    posix_spawn_file_actions_addchdir_np(&files, folder && access(folder, X_OK) == 0 ? folder : bloodcast_home());
    pid_t pid = 0;
    int bad = posix_spawnp(&pid, argv[0], &files, &how, argv, env);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    free(env);
    free(words[0]);
    free(words[1]);
    free(token);
    if (bad) {
        pulse_terminal_close(terminal, false);
        if (kept >= 0) close(kept);
        return 0;
    }
    own_scope(pid, unit);

    int fd = (int)syscall(SYS_pidfd_open, pid, 0);
    if (terminal && fd < 0) {
        pulse_terminal_close(terminal, false);
        close(kept);
        kill(pid, SIGKILL);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        return 0;
    }
    uint64_t number = follow(pid, fd, kept, is_app);
    if (terminal) {
        kept_of(number)->terminal = terminal;
        pulse_terminal_watch(terminal, number);
    }
    return number;
}

uint64_t bloodcast_spawn(char *const *argv, const char *folder, const char *unit, bool is_app) { return spawn(argv, folder, unit, is_app, 0, -1); }
uint64_t bloodcast_spawn_kept(char *const *argv, int in) { return spawn(argv, NULL, NULL, false, 1, in); }

// After Bloodcast has begun anew in its own place, what the one before it started is still its child, and would stay
// around as a dead one.
void bloodcast_adopt(void) {
    char *list = bloodcast_read_file("/proc/thread-self/children", NULL), *rest = list;
    for (char *one; list && (one = strsep(&rest, " "));) {
        pid_t pid = (pid_t)atoi(one);
        int fd = pid > 0 ? (int)syscall(SYS_pidfd_open, pid, 0) : -1;
        Run *run = fd >= 0 ? malloc(sizeof *run) : NULL;
        if (!run) continue;
        *run = (Run){ 0, 0, pid, fd, false, true };
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        bloodcast_watch(fd, ended, run);
    }
    free(list);
}

// --- Tools named by an extension. Watch both ends of the work: a tool may close its output long before it ends,
// or leave it open in another process. In neither case should Bloodcast wait for it on the main thread.
struct Tool {
    pid_t pid;
    int process, pipe;
    bool failed;
    Text body;
    Fetched done;
    void *data;
};

static void finish(Tool *t) {
    if (t->process >= 0 || t->pipe >= 0) return;
    t->done(&t->body, t->failed ? 0 : 200, t->data);
    free(t->body.data);
    free(t);
    bloodcast_wake_loop();
}

static void close_watch(int *fd) {
    if (*fd < 0) return;
    bloodcast_unwatch(*fd);
    close(*fd);
    *fd = -1;
}

void bloodcast_cancel_tool(Tool *t) {
    t->failed = true;
    // Also what it started and left running.
    kill(-t->pid, SIGKILL);
    close_watch(&t->pipe);
    finish(t);
}

static void tool_ended(void *data) {
    Tool *t = data;
    int status = 1;
    while (waitpid(t->pid, &status, 0) < 0 && errno == EINTR) {}
    close_watch(&t->process);
    if (status) bloodcast_cancel_tool(t);
    else finish(t);
}

static void tool_said(void *data) {
    Tool *t = data;
    char bytes[16384];
    ssize_t n = read(t->pipe, bytes, sizeof bytes);
    if (n < 0 && errno == EINTR) return;
    if (n < 0 || t->body.len + (size_t)n > MOST_CAME) { bloodcast_cancel_tool(t); return; }
    if (n > 0) bloodcast_add_bytes(&t->body, bytes, (size_t)n);
    else {
        close_watch(&t->pipe);
        finish(t);
    }
}

char bloodcast_itself[] = "bloodcast";

static bool start_tool(pid_t *pid, int folder, int in, int out, char **argv) {
    static const char *const dirs[] = { "/usr/bin", "/bin", "/usr/sbin", "/sbin", "/usr/local/bin", NULL };
    posix_spawn_file_actions_t files;
    posix_spawnattr_t how;
    if (posix_spawnattr_init(&how)) return false;
    bool started = false;
    if (!posix_spawn_file_actions_init(&files)) {
        if (!posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSID) &&
            !posix_spawn_file_actions_adddup2(&files, in, 0) &&
            !posix_spawn_file_actions_adddup2(&files, out, 1) &&
            !posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0) &&
            (folder == AT_FDCWD || !posix_spawn_file_actions_addfchdir_np(&files, folder)) &&
            !posix_spawn_file_actions_addclosefrom_np(&files, 3)) {
            for (int i = 0; dirs[i]; i++) {
                char *path = argv[0] == bloodcast_itself ? strdup("/proc/self/exe") : bloodcast_format("%s/%s", dirs[i], argv[0]);
                bool found = !access(path, X_OK);
                if (found) started = !posix_spawn(pid, path, &files, &how, argv, environ);
                free(path);
                if (found) break;
            }
        }
        posix_spawn_file_actions_destroy(&files);
    }
    posix_spawnattr_destroy(&how);
    return started;
}

Tool *bloodcast_tool(int folder, const char *input, char **argv, Fetched done, void *data) {
    int in = bloodcast_input(input, strlen(input)), ends[2];
    if (in < 0) return NULL;
    if (pipe2(ends, O_CLOEXEC)) { close(in); return NULL; }
    pid_t pid;
    bool started = start_tool(&pid, folder, in, ends[1], argv);
    close(in);
    close(ends[1]);
    if (!started) { close(ends[0]); return NULL; }
    int fd = (int)syscall(SYS_pidfd_open, pid, 0);
    if (fd < 0) {
        kill(-pid, SIGKILL);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
        close(ends[0]);
        return NULL;
    }
    Tool *t = calloc(1, sizeof *t);
    if (!t) abort();
    *t = (Tool){ .pid = pid, .process = fd, .pipe = ends[0], .done = done, .data = data };
    bloodcast_watch(fd, tool_ended, t);
    bloodcast_watch(t->pipe, tool_said, t);
    return t;
}

// --- Exec lines

typedef struct { char *words[128]; size_t n; } Words;

static void add_word(Words *w, char *word) {
    if (word && w->n < 127) w->words[w->n++] = word;
    else free(word);
}

static void free_words(Words *w) {
    for (size_t i = 0; i < w->n; i++) free(w->words[i]);
}

// Snapshot executable names once. Searching should never start a shell or probe disks.
uint64_t bloodcast_path_commands(uint8_t *out, size_t cap) {
    const char *path = getenv("PATH");
    if (!path || !cap) return 0;
    char *copy = strdup(path), *rest = copy, *dir;
    size_t used = 0;
    out[used++] = '\n';
    while ((dir = strsep(&rest, ":"))) {
        if (*dir != '/') continue;
        DIR *d = opendir(dir);
        if (!d) continue;
        struct dirent *entry;
        while ((entry = readdir(d))) {
            const char *name = entry->d_name;
            size_t n = strlen(name);
            if (n >= cap - used || strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-") != n) continue;
            struct stat st;
            if (fstatat(dirfd(d), name, &st, 0) || !S_ISREG(st.st_mode) || faccessat(dirfd(d), name, X_OK, 0)) continue;
            memcpy(out + used, name, n);
            used += n;
            out[used++] = '\n';
        }
        closedir(d);
    }
    free(copy);
    return used;
}

bool bloodcast_in_path(const char *name) {
    const char *path = getenv("PATH");
    if (strchr(name, '/')) return access(name, X_OK) == 0;
    char *copy = strdup(path ? path : "/usr/local/bin:/usr/bin:/bin"), *rest = copy;
    bool found = false;
    for (char *dir; !found && (dir = strsep(&rest, ":"));) {
        char *full = bloodcast_format("%s/%s", *dir ? dir : ".", name);
        found = access(full, X_OK) == 0;
        free(full);
    }
    free(copy);
    return found;
}

char *bloodcast_uri_of(const char *path) {
    Text t = {};
    bloodcast_add(&t, "file://");
    for (const unsigned char *c = (const unsigned char *)path; *c; c++) {
        char hex[4];
        if (isalnum(*c) || strchr("/-_.~!$&'()*+,;=:@", *c)) bloodcast_add_bytes(&t, c, 1);
        else {
            snprintf(hex, sizeof hex, "%%%02X", *c);
            bloodcast_add(&t, hex);
        }
    }
    return t.data;
}

char *bloodcast_path_of(const char *uri, size_t len) {
    if (len < 8 || strncasecmp(uri, "file://", 7)) return NULL;
    // The name of a computer may stand before the path.
    const char *from = memchr(uri + 7, '/', len - 7);
    if (!from) return NULL;
    char *path = strndup(from, len - (size_t)(from - uri)), *to = path;
    for (const char *c = path; c && *c; c++) {
        unsigned byte;
        if (*c == '%' && isxdigit((unsigned char)c[1]) && isxdigit((unsigned char)c[2]) && sscanf(c + 1, "%2x", &byte) == 1) *to++ = (char)byte, c += 2;
        else *to++ = *c;
    }
    if (path) *to = 0;
    return path;
}

// Takes an Exec line apart and puts what is to be opened in its place.
static void take_apart(Words *out, const char *line, const char *what, const char *text, const char *file) {
    bool link = what && what[0] != '/', put = false;
    for (const char *at = line; *at;) {
        while (*at == ' ' || *at == '\t') at++;
        if (!*at) break;
        Text word = {};
        bloodcast_add(&word, "");
        bool quoted = false, only_field = false, drop = false;
        for (; *at && (quoted || (*at != ' ' && *at != '\t')); at++) {
            if (*at == '"') quoted = !quoted;
            else if (*at == '\\' && quoted && at[1]) bloodcast_add_bytes(&word, ++at, 1);
            else if (*at == '%' && at[1]) {
                char code = *++at;
                char *value = NULL;
                switch (code) {
                    case '%': bloodcast_add(&word, "%"); break;
                    case 'u': case 'U':
                        value = !what ? NULL : link ? strdup(what) : bloodcast_uri_of(what);
                        only_field = true;
                        put = true;
                        break;
                    case 'f': case 'F':
                        value = what ? strdup(what) : NULL;
                        only_field = true;
                        put = true;
                        break;
                    case 'c': value = bloodcast_entry(text, "Desktop Entry", "Name", true); break;
                    case 'k': value = strdup(file); break;
                    case 'i': {
                        char *icon = bloodcast_entry(text, "Desktop Entry", "Icon", false);
                        if (icon && *icon) {
                            add_word(out, strdup("--icon"));
                            value = icon;
                        } else free(icon);
                        only_field = true;
                        break;
                    }
                    default: drop = true;
                }
                if (value) bloodcast_add(&word, value);
                free(value);
            } else bloodcast_add_bytes(&word, at, 1);
        }
        // A field with nothing to fill it leaves no empty word behind.
        if (word.len || !(only_field || drop)) add_word(out, word.data);
        else free(word.data);
    }
    if (what && !put) add_word(out, strdup(what));
}

// A program for the terminal, with a terminal around it.
static void add_terminal(Words *out) {
    static const struct { const char *name, *flag; } known[] = {
        { "xdg-terminal-exec", NULL }, { "ptyxis", "--" }, { "kgx", "--" }, { "gnome-terminal", "--" }, { "konsole", "-e" }, { "cosmic-term", "--" }, { "ghostty", "-e" }, { "kitty", NULL },
        { "foot", NULL }, { "alacritty", "-e" }, { "wezterm", "start" }, { "xfce4-terminal", "-x" }, { "mate-terminal", "-x" }, { "tilix", "-e" }, { "xterm", "-e" },
    };
    const char *own = getenv("TERMINAL");
    if (own && *own && bloodcast_in_path(own)) {
        add_word(out, strdup(own));
        for (size_t i = 0; i < sizeof known / sizeof *known; i++) if (!strcmp(own, known[i].name) && known[i].flag) add_word(out, strdup(known[i].flag));
        return;
    }
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        if (!bloodcast_in_path(known[i].name)) continue;
        add_word(out, strdup(known[i].name));
        if (known[i].flag) add_word(out, strdup(known[i].flag));
        return;
    }
}

static uint64_t launch(const char *desktop_file, const char *what, const char *action, bool may_bus);

// What an app on the bus was asked for, in case it can't.
typedef struct { char *app, *what, *action; uint64_t from; } Launch;

static void came_up(DBusMessage *answer, void *data) {
    Launch *l = data;
    // Then its command does it. One that only took too long is still coming.
    if (!answer && bloodcast_now_ns() - l->from < 20000000000u) launch(l->app, l->what, l->action, false);
    free(l->app);
    free(l->what);
    free(l->action);
    free(l);
}

// Has an app on the bus open itself.
static uint64_t launch_on_bus(const char *desktop_file, const char *id, const char *what, const char *action) {
    DBusConnection *bus = bloodcast_bus();
    char *path = bloodcast_format("/%s", id);
    for (char *c = path; *c; c++) *c = *c == '.' ? '/' : *c == '-' ? '_' : *c;
    DBusMessage *call = bus && dbus_validate_bus_name(id, NULL) ? dbus_message_new_method_call(id, path, "org.freedesktop.Application", action ? "ActivateAction" : what ? "Open" : "Activate") : NULL;
    free(path);
    if (!call) return 0;
    DBusMessageIter all, list;
    dbus_message_iter_init_append(call, &all);
    if (action) {
        dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &action);
        dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "v", &list);
        dbus_message_iter_close_container(&all, &list);
    } else if (what) {
        char *uri = what[0] == '/' ? bloodcast_uri_of(what) : strdup(what);
        dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "s", &list);
        dbus_message_iter_append_basic(&list, DBUS_TYPE_STRING, &uri);
        dbus_message_iter_close_container(&all, &list);
        free(uri);
    }
    char *token = bloodcast_front_token(id);
    bloodcast_add_token(&all, token);
    free(token);
    Launch *l = malloc(sizeof *l);
    *l = (Launch){ strdup(desktop_file), what ? strdup(what) : NULL, action ? strdup(action) : NULL, bloodcast_now_ns() };
    bloodcast_ask(bus, call, 25000, came_up, l);
    return ++runs;
}

static uint64_t launch(const char *desktop_file, const char *what, const char *action, bool may_bus) {
    char *text = bloodcast_read_file(desktop_file, NULL);
    if (!text) return 0;
    char *group = action ? bloodcast_format("Desktop Action %s", action) : strdup("Desktop Entry");
    char *line = bloodcast_entry(text, group, "Exec", false), *folder = bloodcast_entry(text, "Desktop Entry", "Path", false);
    char *terminal = bloodcast_entry(text, "Desktop Entry", "Terminal", false), *on_bus = bloodcast_entry(text, "Desktop Entry", "DBusActivatable", false);
    const char *name = strrchr(desktop_file, '/');
    char *id = strdup(name ? name + 1 : desktop_file);
    char *ending = strstr(id, ".desktop");
    if (ending) *ending = 0;
    uint64_t run = 0;
    bool has_line = line && *line;
    // GNOME starts these over the bus, and some come to the front only that way. Elsewhere what the bus starts may not
    // know of the display, so there it has to run already.
    if (may_bus && on_bus && !strcmp(on_bus, "true") && (!has_line || bloodcast_desktop() == DESKTOP_GNOME || bloodcast_bus_process(desktop_file))) run = launch_on_bus(desktop_file, id, what, action);
    if (!run && has_line) {
        Words words = {};
        if (terminal && !strcmp(terminal, "true")) add_terminal(&words);
        take_apart(&words, line, what, text, desktop_file);
        if (words.n) run = bloodcast_spawn(words.words, folder, id, true);
        free_words(&words);
    }
    free(text);
    free(group);
    free(line);
    free(folder);
    free(terminal);
    free(on_bus);
    free(id);
    return run;
}

uint64_t bloodcast_launch(const char *desktop_file, const char *what, const char *action) { return launch(desktop_file, what, action, true); }

// --- What Blood asks for

static bool is_desktop_file(const char *path) {
    size_t len = strlen(path);
    return path[0] == '/' && len > 8 && !strcmp(path + len - 8, ".desktop");
}

static uint64_t open_with_usual(const char *kind, const char *what) {
    char *apps[1];
    uint64_t run = 0;
    if (bloodcast_apps_for(kind, apps, 1)) {
        run = bloodcast_launch(apps[0], what, NULL);
        free(apps[0]);
    }
    if (!run && bloodcast_in_path("xdg-open")) run = bloodcast_spawn((char *[]){ "xdg-open", (char *)what, NULL }, NULL, "xdg-open", true);
    return run;
}

// Opens a file, folder or app when `what` is an absolute path, else a link, and `as_text` in the user's text editor.
// Returns a run number at once, or 0 when the file is gone or no app takes such links. An app's path may go on with
// "#" and the name of one of its actions.
uint64_t bloodcast_open(uint64_t as_text, const uint8_t *bytes, size_t len) {
    char *what = bloodcast_text_of(bytes, len);
    uint64_t run = 0;
    if (what && what[0] == '/') {
        char *action = access(what, F_OK) ? strrchr(what, '#') : NULL;
        if (action) *action++ = 0;
        if (access(what, F_OK) == 0) {
            if (as_text) run = open_with_usual("text/plain", what);
            else if (is_desktop_file(what)) run = bloodcast_launch(what, NULL, action);
            else run = open_with_usual(bloodcast_kind_of(what), what);
        }
    } else if (what && !strncmp(what, "event:", 6)) {
        run = bloodcast_show_event(what + 6);
    } else if (what && *what) {
        size_t scheme = strcspn(what, ":");
        if (what[scheme] && scheme < 60) {
            char *kind = bloodcast_format("x-scheme-handler/%.*s", (int)scheme, what);
            for (char *c = kind; *c; c++) *c = (char)tolower(*c);
            char *apps[1];
            if (bloodcast_apps_for(kind, apps, 1)) {
                run = bloodcast_launch(apps[0], what, NULL);
                free(apps[0]);
            }
            free(kind);
        }
    }
    free(what);
    return run;
}

uint64_t bloodcast_open_with(const uint8_t *path, size_t len, const uint8_t *app, size_t app_len) {
    char *file = bloodcast_text_of(path, len), *with = bloodcast_text_of(app, app_len);
    uint64_t ok = file && with && (file[0] != '/' || access(file, F_OK) == 0) && bloodcast_launch(with, file, NULL) ? 1 : 0;
    free(file);
    free(with);
    return ok;
}

static void not_revealed(DBusMessage *answer, void *data) {
    char *path = data;
    if (!answer) {
        // No file manager listens there, so at least the folder opens.
        char *slash = strrchr(path, '/');
        if (slash && slash != path) *slash = 0;
        open_with_usual("inode/directory", path);
    }
    free(path);
}

// Shows a file in the file manager. Returns 0 when it is gone.
uint64_t bloodcast_reveal(const uint8_t *bytes, size_t len) {
    char *path = bloodcast_text_of(bytes, len);
    if (!path || access(path, F_OK)) {
        free(path);
        return 0;
    }
    DBusMessage *call = dbus_message_new_method_call("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems");
    char *uri = bloodcast_uri_of(path), *token = bloodcast_front_token("files");
    const char *mark = token ? token : "", **list = (const char **)&uri;
    dbus_message_append_args(call, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &list, 1, DBUS_TYPE_STRING, &mark, DBUS_TYPE_INVALID);
    bloodcast_ask(bloodcast_bus(), call, 10000, not_revealed, path);
    free(uri);
    free(token);
    return 1;
}

// The user's shell, or the usual one when theirs has a language of its own or does not take our flags.
static char *usual_shell(void) {
    static const char *const known[] = { "/bash", "/zsh", "/dash", "/ksh" };
    const char *shell = getenv("SHELL"), *name = shell ? strrchr(shell, '/') : NULL;
    for (size_t i = 0; name && i < sizeof known / sizeof *known; i++) if (!strcmp(name, known[i]) && !access(shell, X_OK)) return (char *)shell;
    return access("/bin/bash", X_OK) == 0 ? "/bin/bash" : "/bin/sh";
}

// Runs `command` in the user's shell as if they had logged in, so that it finds their programs. What it prints
// goes nowhere, or is kept for `bloodcast_run_read`: with `keep` 1 its output, with 2 its error messages too. Returns its
// run number, or 0 when it did not start. Linux has no rights of our own a command could use, so `own_rights` changes
// nothing.
uint64_t bloodcast_run(uint64_t own_rights, uint64_t keep, const uint8_t *command, size_t len) {
    (void)own_rights;
    if (!len || memchr(command, 0, len)) return 0;
    char *text = bloodcast_text_of(command, len);
    uint64_t run = spawn((char *[]){ usual_shell(), "-lc", text, NULL }, NULL, "command", false, keep, -1);
    free(text);
    return run;
}

// Runs `command` in a new window of the terminal, where it can ask for things, and leaves the user a shell there.
// Returns its run number, or 0 when there is no terminal.
// The draft may contain shell syntax, credentials or newlines. Only the fixed route
// is passed on the command line. A private, anonymous file carries the payload.
uint64_t bloodcast_chat_draft(uint64_t route, const uint8_t *text, size_t len) {
    const char *routes[] = { "ask", "terminal", "clipboard", "path", "prompt", "image", "note", "snippet", "command" };
    if (route >= sizeof routes / sizeof *routes) return 0;
    char *chat = bloodcast_own_file("chat.py");
    if (!chat) return 0;
    if (route == 5) {
        char *number = bloodcast_text_of(text, len);
        text = bloodcast_picture(strtoull(number, NULL, 10), &len);
        free(number);
        if (!text || len > 16 * 1024 * 1024) { free(chat); return 0; }
    }
    int in = bloodcast_input(text, len);
    uint64_t run = 0;
    if (in >= 0) {
        run = spawn((char *[]){ "/usr/bin/python", "-I", chat, "compose", (char *)routes[route], NULL },
                    NULL, "pulse-chat", false, 0, in);
        close(in);
    }
    free(chat);
    return run;
}

uint64_t bloodcast_run_in_terminal(const uint8_t *command, size_t len) {
    if (!len || memchr(command, 0, len)) return 0;
    Words words = {};
    add_terminal(&words);
    uint64_t run = 0;
    if (words.n) {
        char *shell = usual_shell(), *own = getenv("SHELL");
        add_word(&words, strdup(shell));
        add_word(&words, strdup("-lc"));
        add_word(&words, strdup("printf '$ %s\\n' \"$1\"; eval \"$1\"; exec \"$2\""));
        add_word(&words, strdup("bloodcast"));
        add_word(&words, bloodcast_text_of(command, len));
        add_word(&words, strdup(own && access(own, X_OK) == 0 ? own : shell));
        run = spawn(words.words, NULL, words.words[0], true, 0, -1);
    }
    free_words(&words);
    return run;
}
