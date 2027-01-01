// Commands and other programs that Bloodcast starts, and what they print. Part of bloodcast_mac.m.
#include <libproc.h>
#include <sys/resource.h>

// What a run prints, kept in a file until Bloodcast drops it.
@interface BloodcastKept : NSObject {
@public
    pid_t pid;
    int fd;
    uint64_t cut;
    bool over;
}
@end
@implementation BloodcastKept
- (void)dealloc { close(fd); }
@end

static NSMutableDictionary<NSNumber *, BloodcastKept *> *g_kept_runs;
// Those that ended, with their exit codes, until Bloodcast has been told.
static NSMutableArray<NSNumber *> *g_over;

static void keep_run(uint64_t run, pid_t pid, int fd) {
    if (!g_kept_runs) { g_kept_runs = [NSMutableDictionary dictionary]; g_over = [NSMutableArray array]; }
    BloodcastKept *k = [BloodcastKept new];
    k->pid = pid;
    k->fd = fd;
    g_kept_runs[@(run)] = k;
}

// The next run that ended whose output is kept, as its number * 256 + exit code, or 0.
uint64_t bloodcast_run_over(void) {
    NSNumber *first = g_over.firstObject;
    if (!first) return 0;
    [g_over removeObjectAtIndex:0];
    return first.unsignedLongLongValue;
}

// The most of it that stays on the disk, so that a command that prints without end does not fill it.
#define MOST_KEPT (64ull << 20)

// How many bytes `run` has printed so far.
uint64_t bloodcast_run_size(uint64_t run) {
    BloodcastKept *k = g_kept_runs[@(run)];
    struct stat st;
    if (!k || fstat(k->fd, &st)) return 0;
    uint64_t size = (uint64_t)st.st_size;
    if (size > k->cut + MOST_KEPT) {
        uint64_t cut = (size - (1ull << 20)) & ~0xffffull;
        fpunchhole_t hole = { .fp_offset = (off_t)k->cut, .fp_length = (off_t)(cut - k->cut) };
        if (fcntl(k->fd, F_PUNCHHOLE, &hole) == 0) k->cut = cut;
    }
    return size;
}

// Writes what `run` printed, from the byte `from` on. Returns how many bytes that is.
uint64_t bloodcast_run_read(uint64_t run, uint64_t from, uint8_t *out, size_t cap) {
    BloodcastKept *k = g_kept_runs[@(run)];
    ssize_t n = k ? pread(k->fd, out, cap, (off_t)from) : 0;
    return n > 0 ? (uint64_t)n : 0;
}

// Forgets what `run` printed.
void bloodcast_run_drop(uint64_t run) { [g_kept_runs removeObjectForKey:@(run)]; }

// Ends `run` and what it started, as Ctrl+C in a terminal does, or with `force` without asking. Returns whether it ran.
uint64_t bloodcast_run_stop(uint64_t run, uint64_t force) {
    BloodcastKept *k = g_kept_runs[@(run)];
    return k && !k->over && kill(-k->pid, force ? SIGKILL : SIGINT) == 0;
}

// A file without a name for what a command prints. Unlike a pipe it never fills up, and nobody waits for
// something that the command left running.
static int unnamed_file(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/bloodcast.XXXXXX", NSTemporaryDirectory().fileSystemRepresentation);
    int fd = mkstemp(path);
    if (fd >= 0) unlink(path);
    return fd;
}

// Runs `program` in its own session and in the folder `where`, or with NULL in the home folder, with `in` for its input, or with
// -1 without any. It gets the environment `around`, or with NULL that of Bloodcast. The rest is as in `bloodcast_run`.
static uint64_t spawn_in(const char *where, char *const around[], const char *program, char *const argv[], bool own_rights, uint64_t keep, int in) {
    int (*disclaim)(posix_spawnattr_t *, int) = NULL;
    if (own_rights) {
        disclaim = (int (*)(posix_spawnattr_t *, int))dlsym(RTLD_DEFAULT, "responsibility_spawnattrs_setdisclaim");
        if (!disclaim) return 0;
    }
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t files;
    if (posix_spawnattr_init(&attr) != 0) return 0;
    if (posix_spawn_file_actions_init(&files) != 0) { posix_spawnattr_destroy(&attr); return 0; }
    int kept = keep ? unnamed_file() : -1;
    sigset_t none, usual;
    sigemptyset(&none);
    sigfillset(&usual);
    sigdelset(&usual, SIGKILL);
    sigdelset(&usual, SIGSTOP);
    short flags = POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    pid_t pid = 0;
    int bad = keep && kept < 0 ? EIO : posix_spawnattr_setflags(&attr, flags);
    if (!bad) bad = posix_spawnattr_setsigmask(&attr, &none);
    if (!bad) bad = posix_spawnattr_setsigdefault(&attr, &usual);
    if (!bad && disclaim) bad = disclaim(&attr, 1);
    if (!bad) bad = in >= 0 ? posix_spawn_file_actions_adddup2(&files, in, STDIN_FILENO)
                            : posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (!bad) bad = keep ? posix_spawn_file_actions_adddup2(&files, kept, STDOUT_FILENO)
                         : posix_spawn_file_actions_addopen(&files, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    if (!bad) bad = keep == 2 ? posix_spawn_file_actions_adddup2(&files, kept, STDERR_FILENO)
                              : posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    // Start in the home folder, as a terminal does: the app itself runs in "/". The newer name of this
    // call needs macOS 26.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (!bad) bad = posix_spawn_file_actions_addchdir_np(&files, where ?: NSHomeDirectory().fileSystemRepresentation);
#pragma clang diagnostic pop
    if (!bad) bad = posix_spawn(&pid, program, &files, &attr, argv, around ?: *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attr);
    if (bad) {
        if (kept >= 0) close(kept);
        return 0;
    }
    uint64_t run = ++g_runs;
    if (keep) keep_run(run, pid, kept);
    // Collect it when it ends: that prevents zombies and tells whether it worked.
    dispatch_source_t ended = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)pid, DISPATCH_PROC_EXIT, dispatch_get_main_queue());
    dispatch_source_set_event_handler(ended, ^{
        int status = 0;
        waitpid(pid, &status, 0);
        dispatch_source_cancel(ended);
        g_under_way--;
        int code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
        BloodcastKept *k = g_kept_runs[@(run)];
        if (k) {
            k->over = true;
            [g_over addObject:@(run * 256 + (uint64_t)(code & 255))];
        } else if (code != 0) note_failure(run, code);
    });
    dispatch_resume(ended);
    g_under_way++;
    return run;
}

static uint64_t spawn(const char *program, char *const argv[], bool own_rights, uint64_t keep, int in) { return spawn_in(NULL, NULL, program, argv, own_rights, keep, in); }

uint64_t bloodcast_spawn_kept(const char *program, char *const argv[], int in) { return spawn(program, argv, false, 1, in); }

// Runs `command` through `zsh -lc`, in its own session and without input. What it prints goes nowhere, or is
// kept for `bloodcast_run_read`: with `keep` 1 its output, with 2 its error messages too. Returns its run number,
// or 0 when it did not start.
//
// macOS lets a child use its parent's permissions, such as Accessibility. With `own_rights` the child
// gives them up and has to ask for its own. The call for that is private, so it is looked up at run
// time, and without it such a command does not run at all.
uint64_t bloodcast_run(uint64_t own_rights, uint64_t keep, const uint8_t *command, size_t len) {
    NSString *text = bloodcast_text_of(command, len);
    if (!text.length || memchr(command, 0, len)) return 0;
    return spawn("/bin/zsh", (char *[]){"zsh", "-lc", (char *)text.UTF8String, NULL}, own_rights, keep, -1);
}

// The most that a program of an extension holds in memory, and writes to the disk.
enum { MOST_HELD = 512 << 20, MOST_WRITTEN = 256 << 20 };

// Ends `run` once it takes more. Most are over before it is looked at for the first time.
static void watch_run(uint64_t run) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        BloodcastKept *k = g_kept_runs[@(run)];
        struct rusage_info_v4 use;
        if (!k || k->over || proc_pid_rusage(k->pid, RUSAGE_INFO_V4, (rusage_info_t *)&use)) return;
        if (use.ri_phys_footprint > MOST_HELD || use.ri_logical_writes > MOST_WRITTEN) bloodcast_run_stop(run, 1);
        else watch_run(run);
    });
}

// Runs `program` in the folder `where` with `all` to read. Its output is kept, and it has to ask macOS for rights of its own.
// Nothing that surrounds Bloodcast is told to it: a key can stand there.
uint64_t bloodcast_spawn_told(const char *program, char *const argv[], NSData *all, const char *where) {
    int in = unnamed_file();
    if (in < 0) return 0;
    uint64_t run = 0;
    const uint8_t *at = all.bytes;
    size_t left = all.length;
    while (left > 0) {
        ssize_t n = write(in, at, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        at += n;
        left -= (size_t)n;
    }
    if (!left && lseek(in, 0, SEEK_SET) == 0) {
        char *around[] = { (char *)[@"HOME=" stringByAppendingString:NSHomeDirectory()].fileSystemRepresentation, "LANG=en_US.UTF-8", NULL };
        run = spawn_in(where, around, program, argv, true, 1, in);
    }
    close(in);
    if (run) watch_run(run);
    return run;
}

// Runs `command` in a new window of the terminal, where it can ask for things, and leaves the user a shell there.
// Terminals open files, so it gets one with the command. That can hold a password, so the file removes itself as it starts, or
// else is gone half a minute later. Returns its run number, or 0 when that failed.
uint64_t bloodcast_chat_draft(uint64_t route, const uint8_t *text, size_t len) { return 0; }

uint64_t bloodcast_run_in_terminal(const uint8_t *command, size_t len) {
    NSString *text = bloodcast_text_of(command, len);
    if (!text.length || memchr(command, 0, len)) return 0;
    NSString *quoted = [NSString stringWithFormat:@"'%@'", [text stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"]];
    NSString *script = [NSString stringWithFormat:@"#!/bin/zsh -l\nrm -f -- \"$0\"\ncd\nclear\nprint -r -- '%%' %@\neval %@\nexec \"$SHELL\" -l\n", quoted, quoted];
    NSString *path = [NSTemporaryDirectory() stringByAppendingPathComponent:[NSString stringWithFormat:@"Bloodcast %@.command", NSUUID.UUID.UUIDString]];
    if (![NSFileManager.defaultManager createFileAtPath:path contents:[script dataUsingEncoding:NSUTF8StringEncoding] attributes:@{ NSFilePosixPermissions: @0700 }]) return 0;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [NSFileManager.defaultManager removeItemAtPath:path error:nil]; });
    NSData *what = [path dataUsingEncoding:NSUTF8StringEncoding];
    return bloodcast_open(0, what.bytes, what.length);
}
