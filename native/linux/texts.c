// The text in screenshots, which Tesseract reads when it is installed. Without it they are found by name and day.
#include "files.h"
#include "clipboard.h"
#include "desktop.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// How much of a text is kept.
#define MOST 6000

typedef struct { char *path, *text; time_t changed; } Known;
static Known *known;
static size_t known_count, known_cap;
static bool loaded, reading;
static pid_t reader;
// Counts how often the texts were let go, so that a reading that was under way then keeps nothing.
static unsigned forgotten;
static _Atomic uint64_t unread;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static char *cache_path(void) { return bloodcast_format("%s/omakey/screenshots.tsv", bloodcast_cache_home()); }

// --- What is known, sorted by path. The caller holds the lock.

static size_t place_of(const char *path, bool *there) {
    size_t from = 0, to = known_count;
    while (from < to) {
        size_t mid = (from + to) / 2;
        int order = strcmp(known[mid].path, path);
        if (!order) return *there = true, mid;
        if (order < 0) from = mid + 1;
        else to = mid;
    }
    *there = false;
    return from;
}

static void keep(const char *path, time_t changed, const char *text) {
    bool there;
    size_t at = place_of(path, &there);
    if (there) free(known[at].text);
    else {
        if (known_count == known_cap) {
            known_cap = known_cap ? known_cap * 2 : 128;
            known = realloc(known, known_cap * sizeof *known);
            if (!known) abort();
        }
        memmove(known + at + 1, known + at, (known_count++ - at) * sizeof *known);
        known[at].path = strdup(path);
    }
    known[at].changed = changed;
    known[at].text = strdup(text);
}

// The texts are kept between starts in a file that only the user can read.
static void save(void) {
    Text all = {};
    for (size_t i = 0; i < known_count; i++) {
        char *line = bloodcast_format("%lld:%s\t%s\n", (long long)known[i].changed, known[i].path, known[i].text);
        bloodcast_add(&all, line);
        free(line);
    }
    char *path = cache_path(), *fresh = bloodcast_format("%s.new", path), *folder = bloodcast_format("%s/omakey", bloodcast_cache_home());
    mkdir(bloodcast_cache_home(), 0700), mkdir(folder, 0700);
    int fd = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool whole = fd >= 0 && write(fd, all.data ?: "", all.len) == (ssize_t)all.len;
    if (fd >= 0) close(fd);
    if (!whole || rename(fresh, path)) unlink(fresh);
    free(path), free(fresh), free(folder), free(all.data);
}

// Those of files that changed or went are left out: what was in a screenshot goes with it.
static void load(void) {
    if (loaded) return;
    loaded = true;
    char *path = cache_path(), *all = bloodcast_read_file(path, NULL), *rest = all;
    bool dropped = false;
    for (char *line; (line = strsep(&rest, "\n"));) {
        char *of = strchr(line, ':'), *text = strchr(line, '\t');
        if (!of || !text || of > text) continue;
        *text = 0;
        struct stat st;
        time_t changed = (time_t)strtoll(line, NULL, 10);
        if (stat(of + 1, &st) == 0 && st.st_mtime == changed) keep(of + 1, changed, text + 1);
        else dropped = true;
    }
    if (dropped) save();
    free(path), free(all);
}

char *bloodcast_text_in(const char *path, time_t changed) {
    pthread_mutex_lock(&lock);
    load();
    bool there;
    size_t at = place_of(path, &there);
    char *text = there && known[at].changed == changed ? strdup(known[at].text) : NULL;
    pthread_mutex_unlock(&lock);
    return text;
}

// --- Reading

// Runs `argv` with little claim to the processor. Returns what it wrote, to free, or NULL when it did not work.
static char *said_by(char *const *argv, unsigned since) {
    int ends[2];
    if (pipe2(ends, O_CLOEXEC)) return NULL;
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, ends[1], 1);
    posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
    // One thread: it is to stay out of the user's way.
    size_t n = 0;
    while (environ[n]) n++;
    char **env = calloc(n + 2, sizeof *env);
    if (!env) abort();
    memcpy(env, environ, n * sizeof *env);
    env[n] = "OMP_THREAD_LIMIT=1";
    pthread_mutex_lock(&lock);
    bool ok = forgotten == since && posix_spawnp(&reader, argv[0], &files, NULL, argv, env) == 0;
    pid_t pid = ok ? reader : 0;
    if (!ok) reader = 0;
    pthread_mutex_unlock(&lock);
    posix_spawn_file_actions_destroy(&files);
    free(env);
    close(ends[1]);
    if (pid) setpriority(PRIO_PROCESS, (id_t)pid, 15);
    Text all = {};
    char some[4096];
    for (ssize_t got; pid && ((got = read(ends[0], some, sizeof some)) > 0 || (got < 0 && errno == EINTR));) if (got > 0) bloodcast_add_bytes(&all, some, (size_t)got);
    close(ends[0]);
    if (!pid) return NULL;
    // The process stays there, ended, until nobody can want to stop it any more.
    siginfo_t info;
    while (waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT) < 0 && errno == EINTR) {}
    pthread_mutex_lock(&lock);
    int how = 1;
    waitpid(pid, &how, 0);
    reader = 0;
    ok = forgotten == since && how == 0;
    pthread_mutex_unlock(&lock);
    if (ok) return all.data ?: strdup("");
    free(all.data);
    return NULL;
}

// The user's languages as Tesseract calls them, such as "deu+eng", but only those on `list`, one per line, if there is one.
static char *spoken(const char *list) {
    static const char names[][8] = {
        "afafr", "amamh", "arara", "azaze", "bebel", "bgbul", "bnben", "bsbos", "cacat", "csces", "cycym", "dadan", "dedeu", "elell", "eneng", "eoepo", "esspa", "etest", "eueus", "fafas",
        "fifin", "frfra", "gagle", "glglg", "guguj", "heheb", "hihin", "hrhrv", "huhun", "hyhye", "idind", "isisl", "itita", "jajpn", "kakat", "kkkaz", "kmkhm", "knkan", "kokor", "kykir",
        "lolao", "ltlit", "lvlav", "mkmkd", "mlmal", "mnmon", "mrmar", "msmsa", "mymya", "nbnor", "nenep", "nlnld", "nnnor", "nonor", "papan", "plpol", "ptpor", "roron", "rurus", "sisin",
        "skslk", "slslv", "sqsqi", "srsrp", "svswe", "swswa", "tatam", "tetel", "ththa", "trtur", "ukukr", "ururd", "uzuzb", "vivie",
    };
    Text all = {};
    char *said = bloodcast_format("%s:%s:%s:%s:en", getenv("LANGUAGE") ?: "", getenv("LC_ALL") ?: "", getenv("LC_MESSAGES") ?: "", getenv("LANG") ?: ""), *rest = said;
    int count = 0;
    for (char *one; count < 3 && (one = strsep(&rest, ":"));) {
        const char *code = NULL;
        if (!strncmp(one, "zh", 2)) code = strstr(one, "TW") || strstr(one, "HK") || strstr(one, "Hant") ? "chi_tra" : "chi_sim";
        for (size_t i = 0; i < sizeof names / sizeof *names && !code && strlen(one) >= 2; i++) if (!strncmp(one, names[i], 2) && !(one[2] >= 'a' && one[2] <= 'z')) code = names[i] + 2;
        if (!code) continue;
        char *line = bloodcast_format("\n%s\n", code);
        if ((!list || strstr(list, line)) && !(all.data && strstr(all.data, code))) {
            if (count++) bloodcast_add(&all, "+");
            bloodcast_add(&all, code);
        }
        free(line);
    }
    free(said);
    return all.data;
}

// The same among those that are installed. NULL when Tesseract is not.
static char *languages(unsigned since) {
    char *list = said_by((char *[]){ "tesseract", "--list-langs", NULL }, since), *out = list ? spoken(list) : NULL;
    free(list);
    return out;
}

typedef struct { char **paths; unsigned since; } Task;

static void *read_all(void *data) {
    Task *task = data;
    char *with = languages(task->since);
    uint64_t left = 0;
    while (task->paths[left]) left++;
    unread = with ? left : 0;
    if (with) bloodcast_wake_loop();
    int done = 0;
    for (char **path = task->paths; *path; path++) {
        struct stat st;
        // What stands anywhere in the picture, in lines of any length.
        char *text = with && stat(*path, &st) == 0 ? said_by((char *[]){ "tesseract", *path, "stdout", "-l", with, "--psm", "11", NULL }, task->since) : NULL;
        pthread_mutex_lock(&lock);
        bool wanted = with && forgotten == task->since;
        if (wanted && stat(*path, &st) == 0) {
            // Everything on one line, and one that can't be read is not tried again and again.
            size_t n = 0;
            const char *c = text ?: "";
            for (; *c && n < MOST; c++) {
                bool gap = (uint8_t)*c <= ' ';
                if (!gap || (n && text[n - 1] != ' ')) text[n++] = gap ? ' ' : *c;
            }
            // Not in the middle of a character.
            if (((uint8_t)*c & 0xC0) == 0x80) {
                while (n && ((uint8_t)text[n - 1] & 0xC0) == 0x80) n--;
                if (n) n--;
            }
            if (text) text[n] = 0;
            keep(*path, st.st_mtime, text ?: "");
            // Quitting halfway must not cost all of it.
            if (++done % 25 == 0) save();
        }
        pthread_mutex_unlock(&lock);
        free(text);
        if (!wanted) break;
        unread--;
        bloodcast_wake_loop();
    }
    pthread_mutex_lock(&lock);
    if (done && forgotten == task->since) save();
    reading = false;
    unread = 0;
    pthread_mutex_unlock(&lock);
    bloodcast_wake_loop();
    for (char **path = task->paths; *path; path++) free(*path);
    free(task->paths), free(task), free(with);
    return NULL;
}

void bloodcast_read_texts(char **paths) {
    pthread_mutex_lock(&lock);
    Task *task = reading ? NULL : malloc(sizeof *task);
    pthread_t thread;
    if (task) {
        *task = (Task){ paths, forgotten };
        reading = pthread_create(&thread, NULL, read_all, task) == 0;
    }
    bool ok = task && reading;
    pthread_mutex_unlock(&lock);
    if (ok) {
        pthread_detach(thread);
        return;
    }
    for (char **path = paths; *path; path++) free(*path);
    free(paths), free(task);
}

// Reads the text in the picture at `path`, or with none in the copied picture `id`, for `bloodcast_run_read`. Returns the
// number of the run, or 0 when the picture is gone.
uint64_t bloodcast_read_picture(uint64_t id, const uint8_t *path, size_t len) {
    int in = -1;
    if (len) {
        char *name = bloodcast_text_of(path, len);
        in = open(name, O_RDONLY | O_CLOEXEC);
        free(name);
    } else {
        // What was copied never reaches the disk.
        size_t size;
        const uint8_t *bytes = bloodcast_picture(id, &size);
        in = bytes ? memfd_create("picture", MFD_CLOEXEC) : -1;
        for (size_t done = 0; in >= 0 && done < size;) {
            ssize_t n = write(in, bytes + done, size - done);
            if (n > 0) done += (size_t)n;
            else if (errno != EINTR) close(in), in = -1;
        }
        if (in >= 0) lseek(in, 0, SEEK_SET);
    }
    if (in < 0) return 0;
    char *with = spoken(NULL);
    uint64_t run = bloodcast_spawn_kept((char *[]){ "sh", "-c",
        "known=\" $(tesseract --list-langs </dev/null 2>/dev/null | tr '\\n' ' ') \"; with=; IFS=+\n"
        "for l in $1; do case $known in *\" $l \"*) with=${with:+$with+}$l;; esac; done\n"
        "exec tesseract stdin stdout -l \"${with:-eng}\"", "sh", with ?: "eng", NULL }, in);
    close(in);
    free(with);
    return run;
}

// How many screenshots are still to be read.
uint64_t bloodcast_texts_unread(void) { return unread; }

// Whether the first one takes long, as it does on a Mac that gets ready for it: 1, or 2 when nothing here can read them.
uint64_t bloodcast_texts_state(void) {
    static uint64_t asked, state;
    uint64_t now = bloodcast_now_ns();
    if (!asked || now - asked > 2000000000u) asked = now, state = bloodcast_in_path("tesseract") ? 0 : 2;
    return state;
}

// Stops reading, and forgets every text, also on disk.
void bloodcast_texts_forget(void) {
    pthread_mutex_lock(&lock);
    forgotten++;
    if (reader) kill(reader, SIGTERM);
    for (size_t i = 0; i < known_count; i++) free(known[i].path), free(known[i].text);
    known_count = 0;
    char *path = cache_path();
    unlink(path);
    free(path);
    pthread_mutex_unlock(&lock);
}
