// The app as a whole: that there is only one, how it starts and rests, and what it says.
#include "clipboard.h"
#include "desktop.h"
#include "hotkeys.h"
#include "icons.h"
#include "settings.h"
#include "talk.h"
#include "window.h"
#include <errno.h>
#include <malloc.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

// --- What it was started with

static char **words(void) {
    static char **all;
    if (all) return all;
    size_t len = 0, n = 0;
    char *line = bloodcast_read_file("/proc/self/cmdline", &len);
    all = calloc(64, sizeof *all);
    for (size_t at = 0; line && at < len && n < 63; at += strlen(line + at) + 1) all[n++] = line + at;
    return all;
}

char *bloodcast_word(size_t n) {
    char **w = words();
    for (size_t i = 0; w[i]; i++) if (i == n) return w[i];
    return NULL;
}

bool bloodcast_started_as(const char *word) {
    char *first = bloodcast_word(1);
    return first && !strcmp(first, word);
}

static const uint8_t package[] = {
#embed "../../package.blood"
};

static void own_version(char *out, size_t cap) {
    static const char key[] = "version: \"";
    const uint8_t *at = memmem(package, sizeof package, key, sizeof key - 1);
    const uint8_t *from = at ? at + sizeof key - 1 : package, *end = at ? memchr(from, '"', sizeof package - (size_t)(from - package)) : from;
    snprintf(out, cap, "%.*s", (int)(end - from), from);
}

static void bloodcast_words_changed(void) {}
#include "../words.inc"

// Where the languages are, and the ones this session is set to.
uint64_t bloodcast_tongues(uint8_t *out, size_t cap) {
    char *folder = bloodcast_own_file("languages");
    const char *one = getenv("LC_ALL"), *many = getenv("LANGUAGE");
    if (!one || !*one) one = getenv("LC_MESSAGES");
    if (!one || !*one) one = getenv("LANG");
    // As gettext has it, the list counts only when there is a language at all.
    bool plain = !one || !*one || !strcmp(one, "C") || !strcmp(one, "POSIX");
    char *text = bloodcast_format("%s\n%s %s", folder ?: "", many && !plain ? many : "", one ?: "");
    for (char *c = strchr(text, '\n'); *c; c++) if (*c == ':') *c = ' ';
    uint64_t n = bloodcast_put_text(text, out, cap);
    free(text), free(folder);
    return n;
}

// Writes the version, or nothing when it was not installed but built here.
uint64_t bloodcast_version(uint8_t *out, size_t cap) {
    char text[32], *file = getenv("APPIMAGE") ? strdup("") : bloodcast_desktop_file("pulse.desktop");
    own_version(text, sizeof text);
    uint64_t n = file ? bloodcast_put_text(text, out, cap) : 0;
    free(file);
    return n;
}

// --- The door: a socket through which later calls of the program reach the one that runs

static int door = -1, lock = -1;
static bool reopened;
static char *front; // what lets the palette take the keyboard, from whoever called

// How long what a later call says may be, without what lets the palette take the keyboard.
enum { LONGEST_ERRAND = 4096 };

static char *door_path(const char *ending) {
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (dir && dir[0] == '/') return bloodcast_format("%s/pulse-launcher%s", dir, ending);
    char *own = bloodcast_format("/tmp/pulse-launcher-%d", (int)getuid());
    struct stat st;
    // Somebody else may have made it first.
    if ((mkdir(own, 0700) && errno != EEXIST) || lstat(own, &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid() || st.st_mode & 077) exit(1);
    char *path = bloodcast_format("%s/pulse-launcher%s", own, ending);
    free(own);
    return path;
}

static struct sockaddr_un door_address(void) {
    struct sockaddr_un at = { .sun_family = AF_UNIX };
    char *path = door_path(".sock");
    snprintf(at.sun_path, sizeof at.sun_path, "%s", path);
    free(path);
    return at;
}

// Tells the Pulse that runs. False when none does.
static bool tell_other(const char *what) {
    struct sockaddr_un at = door_address();
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&at, sizeof at)) {
        if (fd >= 0) close(fd);
        return false;
    }
    const char *token = getenv("XDG_ACTIVATION_TOKEN");
    if (!token) token = getenv("DESKTOP_STARTUP_ID");
    char *line = bloodcast_format("%s\n%s", what, token ? token : "");
    bool ok = send(fd, line, strlen(line), MSG_NOSIGNAL) == (ssize_t)strlen(line);
    shutdown(fd, SHUT_WR);
    // It answers once it has understood.
    char done;
    struct timeval wait = { 3, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    if (ok) (void)!read(fd, &done, 1);
    free(line);
    close(fd);
    return ok;
}

static uint64_t menu_choice;
static char *wanted; // a link, or the words of `pulse open`

// Takes the link that was opened since, for `wanted_by` in links.blood. With no room for it, only its length.
uint64_t bloodcast_wanted(uint8_t *out, size_t cap) {
    uint64_t n = wanted ? strlen(wanted) : 0;
    if (!n || !cap) return n;
    n = bloodcast_put_text(wanted, out, cap);
    free(wanted);
    wanted = NULL;
    return n;
}

void bloodcast_give_front(const char *token) {
    free(front);
    front = *token ? strdup(token) : NULL;
}

char *bloodcast_take_front(void) {
    char *was = front;
    front = NULL;
    return was;
}

static void do_as_told(const char *what) {
    if (!strcmp(what, "toggle")) bloodcast_hotkey_pressed(1);
    else if (!strncmp(what, "press ", 6)) bloodcast_hotkey_pressed(strtoull(what + 6, NULL, 10));
    else if (!strncmp(what, "open ", 5)) {
        free(wanted);
        wanted = strdup(what + 5);
    }
    else if (!strcmp(what, "quit")) menu_choice = MENU_QUIT;
    else {
        reopened = true;
        for (Window **w = bloodcast_windows(); *w; w++) if (((*w)->kind & WINDOW_KIND_MASK) == WINDOW_PANEL) bloodcast_push(*w, (HostEvent){ .kind = EV_REOPEN }), reopened = false;
    }
    bloodcast_wake_loop();
}

static void somebody_came(void *unused) {
    (void)unused;
    int fd = accept4(door, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0) return;
    struct timeval wait = { 0, 300000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    char line[LONGEST_ERRAND + 1024];
    size_t n = 0;
    for (ssize_t got; n < sizeof line - 1 && (got = read(fd, line + n, sizeof line - 1 - n)) > 0;) n += (size_t)got;
    line[n] = 0;
    char *token = strchr(line, '\n');
    if (token) {
        *token++ = 0;
        bloodcast_give_front(token);
        do_as_told(line);
    }
    (void)!write(fd, "", 1);
    close(fd);
}

static int kept_fd(const char *name) {
    const char *said = getenv(name);
    int fd = said ? atoi(said) : -1;
    unsetenv(name);
    return fd > 2 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 ? fd : -1;
}

// Opens the door. False when another Pulse has it.
static bool open_door(void) {
    if (door >= 0) return true;
    // Taken over from the Pulse before this one, so that nobody ever stands before a closed door.
    lock = kept_fd("BLOODCAST_LOCK");
    door = kept_fd("BLOODCAST_DOOR");
    if (lock < 0 || door < 0) {
        char *path = door_path(".lock");
        lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        free(path);
        if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) {
            if (lock >= 0) close(lock);
            lock = -1;
            return false;
        }
        struct sockaddr_un at = door_address();
        unlink(at.sun_path);
        door = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (door < 0 || bind(door, (struct sockaddr *)&at, sizeof at) || listen(door, 16)) {
            if (door >= 0) close(door);
            door = -1;
            return true; // Without a door, but the only one.
        }
    }
    bloodcast_watch(door, somebody_came, NULL);
    return true;
}

// From here on this one listens to nobody, so that a Pulse that starts now waits for its end instead of leaving to it.
static void shut_door(void) {
    if (door < 0) return;
    struct sockaddr_un at = door_address();
    unlink(at.sun_path);
    bloodcast_unwatch(door);
    close(door);
    door = -1;
}

// Waits until no Pulse runs any more, for a few seconds at most.
static void wait_for_end(void) {
    char *path = door_path(".lock");
    int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    free(path);
    for (int i = 0; fd >= 0 && i < 300 && flock(fd, LOCK_EX | LOCK_NB); i++) usleep(10000);
    if (fd >= 0) close(fd);
}

// --- Starting

static const char help[] =
    "Pulse, an Omarchy launcher\n\n"
    "  pulse            show it\n"
    "  pulse chat       toggle Quick Chat\n"
    "  pulse tools      open Pulse Tools or a named tool\n"
    "  pulse keys       toggle live Hyprland keybindings\n"
    "  pulse toggle     show or hide it; have your desktop run this for a shortcut\n"
    "  pulse search TEXT\n"
    "  pulse open VIEW [TEXT]\n"
    "                       look in clipboard, files, screenshots, snippets, emoji, windows,\n"
    "                       bookmarks, projects, processes, notes, downloads or examples\n"
    "  pulse settings   open the settings\n"
    "  pulse quit       end it\n"
    "  pulse --version\n";

// What this process was started to show, as `do_as_told` takes it: the rest of its words, or a link. Otherwise NULL.
static char *errand(void) {
    char *first = bloodcast_word(1);
    if (!first) return NULL;
    bool open = !strcmp(first, "open");
    if (!open && strcmp(first, "search") && strcmp(first, "settings") && strncasecmp(first, "bloodcast:", 10)) return NULL;
    char *line = strdup(open ? "open" : "open ");
    for (size_t i = open ? 2 : 1; bloodcast_word(i); i++) {
        char *longer = bloodcast_format("%s%s%s", line, i > 1 ? " " : "", bloodcast_word(i));
        free(line);
        line = longer;
    }
    if (open && !bloodcast_word(2)) free(line), line = strdup("open search");
    size_t n = strlen(line);
    if (n > LONGEST_ERRAND) {
        for (n = LONGEST_ERRAND; n && ((uint8_t)line[n] & 0xC0) == 0x80;) n--;
        line[n] = 0;
    }
    for (char *c = line; *c; c++) if (*c == '\n') *c = ' ';
    return line;
}

// Whether this process has done all it was started for: it said something to the Pulse that runs, or helps it.
uint64_t bloodcast_reader(void) {
    if (bloodcast_pictures_served() || bloodcast_fetched() || bloodcast_altered() || bloodcast_tool_locked() || bloodcast_film_played() || bloodcast_said() || bloodcast_prepared()) return 1;
    char **w = words();
    if (!w[0] || !w[1] || getenv("BLOODCAST_VERIFY_DIR")) return 0;
    if (bloodcast_started_as("tools")) {
        char *tools = bloodcast_own_file("suite.py");
        if (tools) execl("/usr/bin/python", "python", "-I", tools, w[2] ? w[2] : "home", (char *)NULL);
        perror("Pulse Tools");
        exit(1);
    }
    if (bloodcast_started_as("chat") || bloodcast_started_as("keys")) {
        char *chat = bloodcast_own_file("chat.py");
        if (chat && w[2] && !strcmp(w[1], "chat") && !strcmp(w[2], "--command") && w[3])
            execl("/usr/bin/python", "python", "-I", chat, "command", w[3], (char *)NULL);
        if (chat) execl("/usr/bin/python", "python", "-I", chat, w[1], (char *)NULL);
        perror("Pulse overlay");
        exit(1);
    }
    if (bloodcast_started_as("--version") || bloodcast_started_as("-v")) {
        char text[32];
        own_version(text, sizeof text);
        printf("Pulse %s\n", text);
        return 1;
    }
    if (bloodcast_started_as("--help") || bloodcast_started_as("-h") || bloodcast_started_as("help")) return fputs(help, stdout), 1;
    if (bloodcast_started_as("quit")) {
        if (tell_other("quit")) wait_for_end();
        return 1;
    }
    // For install.sh --remove.
    if (bloodcast_started_as("--give-back")) return bloodcast_give_back(), 1;
    char *line = errand();
    static const char *const known[] = { "toggle", "show", "press", "--autostart", NULL };
    bool is_known = line;
    for (int i = 0; known[i]; i++) is_known |= !strcmp(w[1], known[i]);
    if (!is_known) {
        fprintf(stderr, "bloodcast: I don't know \"%s\"\n\n%s", w[1], help);
        return 1;
    }
    if (bloodcast_started_as("--autostart")) return 0;
    if (!line) line = bloodcast_started_as("press") && w[2] ? bloodcast_format("press %s", w[2]) : strdup(w[1]);
    bool told = tell_other(line);
    free(line);
    return told;
}

// When another Pulse is running, has it show its palette and returns 1.
uint64_t bloodcast_hand_over(void) {
    char *line = errand();
    if (!line) line = strdup(bloodcast_started_as("--autostart") ? "nothing" : "show");
    bool alone = false;
    for (int i = 0; i < 40 && !(alone = open_door()); i++) {
        // It may be just starting, or just ending.
        if (tell_other(line)) break;
        usleep(50000);
    }
    free(line);
    if (alone) bloodcast_prepare_soon();
    return !alone;
}

uint64_t bloodcast_opened_at_login(void) { return bloodcast_started_as("--autostart"); }

static atomic_bool ending;

static void asked_to_end(int unused) {
    (void)unused;
    // Both are safe in here. The loop sees to the rest.
    atomic_store(&ending, true);
    bloodcast_wake_loop();
}

static void at_the_end(void) {
    shut_door();
    bloodcast_clipboard_leave();
}

void bloodcast_start(void) {
    signal(SIGPIPE, SIG_IGN);
    struct sigaction end = { .sa_handler = asked_to_end, .sa_flags = SA_RESETHAND };
    sigaction(SIGTERM, &end, NULL);
    sigaction(SIGINT, &end, NULL);
    atexit(at_the_end);
    open_door();
    bloodcast_settings_read();
    bloodcast_reader_find();
    bloodcast_paste_find();
    char *line = errand();
    if (line) do_as_told(line);
    free(line);
}

uint64_t bloodcast_reopened(void) {
    bool was = reopened;
    reopened = false;
    return was;
}

void bloodcast_turn(void) {}
void bloodcast_offscreen_turn(void) { bloodcast_pump(0); }

// --- Resting: Pulse becomes a new process in its own place, and hands itself what it knows in memory.

static uint8_t *carried;
static size_t carried_len, carried_text;

uint64_t bloodcast_busy(void) { return bloodcast_runs_under_way() || bloodcast_pasting() || bloodcast_picks_color() || bloodcast_restarts() || bloodcast_texts_unread() > 0; }

static void keep_open(const char *name, int fd) {
    if (fd < 0) return;
    char text[16];
    snprintf(text, sizeof text, "%d", fd);
    setenv(name, text, 1);
    fcntl(fd, F_SETFD, 0);
}

// Starts anew, resting, with `keep`. Comes back, with nothing changed, when that did not work.
uint64_t bloodcast_renew(const uint8_t *keep, size_t len) {
    int fd = memfd_create("pulse", 0);
    if (fd < 0) return 0;
    Text all = {};
    uint64_t size = len;
    bloodcast_add_bytes(&all, &size, sizeof size);
    bloodcast_add_bytes(&all, keep, len);
    bloodcast_clipboard_pack(&all);
    bool ok = true;
    for (size_t at = 0; ok && at < all.len;) {
        ssize_t n = write(fd, all.data + at, all.len - at);
        if (n > 0) at += (size_t)n;
        else ok = n < 0 && errno == EINTR;
    }
    free(all.data);
    if (ok) {
        char text[16], *argv[] = { words()[0] ? words()[0] : "pulse", NULL };
        snprintf(text, sizeof text, "%d", fd);
        setenv("BLOODCAST_CARRIED", text, 1);
        keep_open("BLOODCAST_LOCK", lock);
        keep_open("BLOODCAST_DOOR", door);
        keep_open("BLOODCAST_BUS", bloodcast_bus_fd());
        // The same program, even when an update has put another one in its place.
        execv("/proc/self/exe", argv);
        unsetenv("BLOODCAST_CARRIED");
        unsetenv("BLOODCAST_LOCK");
        unsetenv("BLOODCAST_DOOR");
        unsetenv("BLOODCAST_BUS");
        if (bloodcast_bus_fd() >= 0) fcntl(bloodcast_bus_fd(), F_SETFD, FD_CLOEXEC);
        if (lock >= 0) fcntl(lock, F_SETFD, FD_CLOEXEC);
        if (door >= 0) fcntl(door, F_SETFD, FD_CLOEXEC);
    }
    close(fd);
    return 0;
}

uint64_t bloodcast_renewed(void) {
    int fd = kept_fd("BLOODCAST_CARRIED");
    if (fd < 0) return 0;
    struct stat about;
    size_t size = fstat(fd, &about) == 0 ? (size_t)about.st_size : 0;
    uint8_t *all = size > 8 ? mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    close(fd);
    open_door();
    bloodcast_keep_old_bus(kept_fd("BLOODCAST_BUS"));
    bloodcast_adopt();
    if (all == MAP_FAILED) return 1;
    uint64_t text;
    memcpy(&text, all, sizeof text);
    if (text > size - 8) return 1;
    carried = all;
    carried_len = size;
    carried_text = text;
    return 1;
}

// Writes what `bloodcast_renew` was given and lets go of it. When `out` is too small it only returns the length.
uint64_t bloodcast_carried(uint8_t *out, size_t cap) {
    if (!carried) return 0;
    if (carried_text > cap) return carried_text;
    memcpy(out, carried + 8, carried_text);
    bloodcast_clipboard_unpack(carried + 8 + carried_text, carried_len - 8 - carried_text);
    munmap(carried, carried_len);
    carried = NULL;
    return carried_text;
}

void bloodcast_rest(uint64_t rest) {
    if (!rest) return;
    bloodcast_tops_close();
    malloc_trim(0);
}

// --- Its icon in the bar, and the menu (tray.c shows them)

uint64_t bloodcast_menu_choice(void) {
    uint64_t row = atomic_exchange(&ending, false) ? MENU_QUIT : menu_choice;
    menu_choice = 0;
    if (row == MENU_QUIT) shut_door();
    return row;
}

void bloodcast_choose(uint64_t row) {
    menu_choice = row;
    bloodcast_wake_loop();
}

// --- Opening at login

static char *autostart_path(void) { return bloodcast_format("%s/autostart/pulse.desktop", bloodcast_config_home()); }

// 0 no, 1 yes.
uint64_t bloodcast_login_item(void) {
    char *path = autostart_path(), *text = bloodcast_read_file(path, NULL), *hidden = text ? bloodcast_entry(text, "Desktop Entry", "Hidden", false) : NULL;
    // GNOME turns one off by a line of its own.
    char *enabled = text ? bloodcast_entry(text, "Desktop Entry", "X-GNOME-Autostart-enabled", false) : NULL;
    uint64_t on = text && !(hidden && !strcmp(hidden, "true")) && !(enabled && !strcmp(enabled, "false"));
    free(path), free(text), free(hidden), free(enabled);
    return on;
}

uint64_t bloodcast_set_login_item(uint64_t on) {
    char *path = autostart_path();
    if (!on) unlink(path);
    else {
        char *folder = bloodcast_format("%s/autostart", bloodcast_config_home());
        mkdir(bloodcast_config_home(), 0700);
        mkdir(folder, 0755);
        free(folder);
        char *text = bloodcast_format("[Desktop Entry]\nType=Application\nName=Pulse\nIcon=pulse\nExec=\"%s\" --autostart\nTerminal=false\nX-GNOME-Autostart-enabled=true\n", bloodcast_self_path());
        char *fresh = bloodcast_format("%s.new", path);
        FILE *f = fopen(fresh, "we");
        bool ok = f && fputs(text, f) >= 0;
        if (f) ok &= fclose(f) == 0;
        if (!ok || rename(fresh, path)) unlink(fresh);
        free(fresh);
        free(text);
    }
    free(path);
    return bloodcast_login_item();
}

// --- Small things

uint64_t bloodcast_app_name(const uint8_t *bytes, size_t len, uint8_t *out, size_t cap) {
    char *path = bloodcast_text_of(bytes, len), *text = bloodcast_read_file(path, NULL), *name = text ? bloodcast_entry(text, "Desktop Entry", "Name", true) : NULL;
    uint64_t n = bloodcast_put_text(name, out, cap);
    free(path), free(text), free(name);
    return n;
}

// Two names are the same here only when they are.
uint64_t bloodcast_name_key(const uint8_t *name, size_t len, uint8_t *out, size_t cap) {
    if (len > cap) return 0;
    memcpy(out, name, len);
    return len;
}

float bloodcast_scale(uint64_t settings) {
    for (Window **w = bloodcast_windows(); *w; w++) if ((((*w)->kind & WINDOW_KIND_MASK) == WINDOW_PANEL) == !settings) return (*w)->scale;
    return 1.0f;
}

static void add_hint(DBusMessageIter *list, const char *key, int type, const void *is) {
    DBusMessageIter pair, value;
    dbus_message_iter_open_container(list, DBUS_TYPE_DICT_ENTRY, NULL, &pair);
    dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, (char[]){ (char)type, 0 }, &value);
    dbus_message_iter_append_basic(&value, type, is);
    dbus_message_iter_close_container(&pair, &value);
    dbus_message_iter_close_container(list, &pair);
}

typedef struct { int32_t ms; char text[]; } Said;

static void notified(DBusMessage *answer, void *data) {
    Said *said = data;
    if (!answer) bloodcast_say(said->text, said->ms);
    free(said);
}

// Says `text` for `ms`. With a `sound`, by its name in the desktop's theme, it stays in the desktop's list after that.
static void notify(const char *text, int32_t ms, const char *sound) {
    DBusMessage *call = dbus_message_new_method_call("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify");
    const char *name = "Pulse", *icon = "pulse", *body = "";
    uint32_t replaces = 0;
    dbus_bool_t yes = TRUE;
    DBusMessageIter all, list;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &name);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_UINT32, &replaces);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &icon);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &text);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &body);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "s", &list);
    dbus_message_iter_close_container(&all, &list);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "{sv}", &list);
    if (sound) add_hint(&list, "sound-name", DBUS_TYPE_STRING, &sound);
    else add_hint(&list, "transient", DBUS_TYPE_BOOLEAN, &yes);
    dbus_message_iter_close_container(&all, &list);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_INT32, &ms);
    Said *said = malloc(sizeof *said + strlen(text) + 1);
    if (said) said->ms = ms, strcpy(said->text, text);
    // A desktop that lacks them may still have a file of another one's, which starts nothing.
    bloodcast_ask(bloodcast_bus(), call, 1200, said ? notified : NULL, said);
}

// Says `text` for a moment, while the palette is hidden.
void bloodcast_tell(const uint8_t *bytes, size_t len) {
    char *text = bloodcast_text_of(bytes, len);
    notify(text, 2500, NULL);
    free(text);
}

#define ALARM "alarm-clock-elapsed"

// Plays the sound where the desktop's notifications have none. Without a player there is only the text.
static void sound_unless_played(DBusMessage *answer, void *unused) {
    (void)unused;
    char **can = NULL;
    int n = 0;
    bool plays = false;
    if (answer && dbus_message_get_args(answer, NULL, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &can, &n, DBUS_TYPE_INVALID)) for (int i = 0; i < n; i++) if (!strcmp(can[i], "sound")) plays = true;
    dbus_free_string_array(can);
    static const char play[] = "f=/usr/share/sounds/freedesktop/stereo/" ALARM ".oga; { canberra-gtk-play -i " ALARM " || pw-play $f || paplay $f; } >/dev/null 2>&1; true";
    if (!plays) bloodcast_run(1, 0, (const uint8_t *)play, sizeof play - 1);
}

// A timer is up: the same for longer, with a sound.
void bloodcast_ring(const uint8_t *bytes, size_t len) {
    char *text = bloodcast_text_of(bytes, len);
    notify(text, 10000, ALARM);
    free(text);
    bloodcast_ask(bloodcast_bus(), dbus_message_new_method_call("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "GetCapabilities"), 1200, sound_unless_played, NULL);
}
