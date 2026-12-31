// System actions that need an answer: volume and media keys.
#include "host.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#define WAIT_MS 500

// Runs a tool and puts what it prints into `out`. The ones used here talk to the sound server and answer at once, unless
// that hangs.
static bool tool(char *out, size_t cap, const char *line) {
    int ends[2], status = -1;
    pid_t child;
    char full[300];
    snprintf(full, sizeof full, "LC_ALL=C; export LC_ALL; exec %s", line);
    if (pipe2(ends, O_CLOEXEC)) return false;
    posix_spawn_file_actions_t does;
    posix_spawn_file_actions_init(&does);
    posix_spawn_file_actions_adddup2(&does, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&does, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    bool began = !posix_spawn(&child, "/bin/sh", &does, NULL, (char *[]){"sh", "-c", full, NULL}, environ);
    posix_spawn_file_actions_destroy(&does);
    close(ends[1]);
    size_t len = 0;
    while (began) {
        struct pollfd wait = {ends[0], POLLIN, 0};
        if (poll(&wait, 1, WAIT_MS * 2) <= 0) { kill(child, SIGKILL); break; }
        char rest[512];
        bool room = len + 1 < cap;
        ssize_t got = read(ends[0], room ? out + len : rest, room ? cap - 1 - len : sizeof rest);
        if (got <= 0) break;
        if (room) len += (size_t)got;
    }
    out[len] = 0;
    close(ends[0]);
    return began && waitpid(child, &status, 0) == child && status == 0;
}

// The volume in percent and whether it is silent. PipeWire's own tool comes first, then the one of PulseAudio, which
// PipeWire understands too.
static bool level_of(bool in, bool *wire, int *level, bool *mute) {
    char line[200], told[4000];
    float part = 0;
    snprintf(line, sizeof line, "wpctl get-volume %s", in ? "@DEFAULT_AUDIO_SOURCE@" : "@DEFAULT_AUDIO_SINK@");
    if ((*wire = tool(told, sizeof told, line) && sscanf(told, "Volume: %f", &part) == 1)) {
        *level = (int)(part * 100 + 0.5f);
        *mute = strstr(told, "[MUTED]") != NULL;
        return true;
    }
    const char *kind = in ? "source" : "sink", *device = in ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@", *sign;
    snprintf(line, sizeof line, "pactl get-%s-volume %s", kind, device);
    if (!tool(told, sizeof told, line) || !(sign = strchr(told, '%'))) return false;
    while (sign > told && sign[-1] >= '0' && sign[-1] <= '9') sign--;
    *level = atoi(sign);
    snprintf(line, sizeof line, "pactl get-%s-mute %s", kind, device);
    *mute = tool(told, sizeof told, line) && strstr(told, "yes");
    return true;
}

static bool set_level(bool wire, int level) {
    char line[100], told[100];
    snprintf(line, sizeof line, wire ? "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%" : "pactl set-sink-volume @DEFAULT_SINK@ %d%%", level);
    return tool(told, sizeof told, line);
}

static bool set_mute(bool in, bool wire, bool mute) {
    char line[100], told[100];
    if (wire) snprintf(line, sizeof line, "wpctl set-mute %s %d", in ? "@DEFAULT_AUDIO_SOURCE@" : "@DEFAULT_AUDIO_SINK@", mute);
    else snprintf(line, sizeof line, "pactl set-%s-mute %s %d", in ? "source" : "sink", in ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@", mute);
    return tool(told, sizeof told, line);
}

// Only a Mac is late with that.
uint64_t bloodcast_volume_told(uint8_t *out, size_t cap) { (void)out, (void)cap; return 0; }

// Changes the sound and returns the volume in percent, -1 for silent, or -2 when there is no device for it.
// `what` is 0 to set the volume to `amount`, 1 and 2 to go up and down by it, 3 to mute or go on, and 4 to do
// that with the microphone: with 1 as the `amount` to mute, with 2 to go on, and with 0 the other way round than it is.
int64_t bloodcast_volume(uint64_t what, uint64_t amount) {
    bool in = what == 4, wire, mute;
    int level, by = (int)amount;
    if (!level_of(in, &wire, &level, &mute)) return -2;
    if (what >= 3) {
        bool to = amount ? amount == 1 : !mute;
        return mute != to && !set_mute(in, wire, to) ? -2 : to ? -1 : level;
    }
    // Louder than 100 is possible on Linux. Going up doesn't lead there, and doesn't take it away either.
    int to = what == 0 ? by : what == 1 ? (level >= 100 ? level : level + by > 100 ? 100 : level + by) : level > by ? level - by : 0;
    if (!set_level(wire, to)) return -2;
    // Whoever turns it up wants to hear it.
    if (mute && what != 2 && to > 0 && set_mute(in, wire, false)) mute = false;
    return mute ? -1 : to;
}

#define PLAYER "org.mpris.MediaPlayer2."
#define PLAYER_PATH "/org/mpris/MediaPlayer2"
#define PLAYER_CALLS "org.mpris.MediaPlayer2.Player"

static DBusMessage *ask(const char *who, const char *path, const char *interface, const char *method, const char *a, const char *b) {
    DBusMessage *m = dbus_message_new_method_call(who, path, interface, method);
    if (!m) return NULL;
    if (a) dbus_message_append_args(m, DBUS_TYPE_STRING, &a, DBUS_TYPE_STRING, &b, DBUS_TYPE_INVALID);
    DBusMessage *r = dbus_connection_send_with_reply_and_block(bloodcast_bus(), m, WAIT_MS, NULL);
    dbus_message_unref(m);
    return r;
}

// 3 for a player that plays, 2 for one that is paused, 1 for another, 0 for one that doesn't answer.
static int state_of(const char *player) {
    DBusMessage *r = ask(player, PLAYER_PATH, DBUS_INTERFACE_PROPERTIES, "Get", PLAYER_CALLS, "PlaybackStatus");
    DBusMessageIter i, in;
    const char *state = "";
    int out = 0;
    if (r && dbus_message_iter_init(r, &i) && dbus_message_iter_get_arg_type(&i) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&i, &in);
        if (dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_STRING) dbus_message_iter_get_basic(&in, &state);
        out = !strcmp(state, "Playing") ? 3 : !strcmp(state, "Paused") ? 2 : 1;
    }
    if (r) dbus_message_unref(r);
    return out;
}

// Tells the player that plays, or else one that is paused: 0 play or pause, 1 next, 2 previous. Returns 0 when there is
// no player.
uint64_t bloodcast_media(uint64_t which) {
    if (!bloodcast_bus()) return 0;
    DBusMessage *r = ask(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS, DBUS_INTERFACE_DBUS, "ListNames", NULL, NULL);
    char **names = NULL, best[256] = "";
    int n = 0, state = 0;
    if (r && dbus_message_get_args(r, NULL, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &names, &n, DBUS_TYPE_INVALID)) {
        for (int i = 0; i < n && state < 3; i++) {
            int now = strncmp(names[i], PLAYER, sizeof PLAYER - 1) ? 0 : state_of(names[i]);
            if (now > state) { state = now; snprintf(best, sizeof best, "%s", names[i]); }
        }
    }
    dbus_free_string_array(names);
    if (r) dbus_message_unref(r);
    r = state ? ask(best, PLAYER_PATH, PLAYER_CALLS, which == 0 ? "PlayPause" : which == 1 ? "Next" : "Previous", NULL, NULL) : NULL;
    if (r) dbus_message_unref(r);
    return r != NULL;
}

#define PORTAL "org.freedesktop.portal.Desktop"

static bool timing;
// What the desktop calls our wish to stay awake, once it has answered.
static char *held;

static void let_go(void) {
    if (!held) return;
    bloodcast_ask(bloodcast_bus(), dbus_message_new_method_call(PORTAL, held, "org.freedesktop.portal.Request", "Close"), WAIT_MS, NULL, NULL);
    free(held);
    held = NULL;
}

static void holds(DBusMessage *answer, void *unused) {
    (void)unused;
    const char *path = NULL;
    if (!answer || !dbus_message_get_args(answer, NULL, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID)) return;
    let_go();
    held = strdup(path);
    // The timer ended before the desktop answered.
    if (!timing) let_go();
}

// Has the desktop not suspend by itself while a timer runs, or no longer. The display may go off meanwhile. A desktop
// without a portal suspends, and the timer rings when it wakes. Ends with Bloodcast.
void bloodcast_keep_time(uint64_t on) {
    if (timing == (on != 0)) return;
    timing = on != 0;
    if (!timing) { let_go(); return; }
    DBusMessage *call = dbus_message_new_method_call(PORTAL, "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Inhibit", "Inhibit");
    const char *window = "", *key = "reason", *why = "A timer is running";
    uint32_t suspend = 4;
    DBusMessageIter all, list, pair, value;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &window);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_UINT32, &suspend);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "{sv}", &list);
    dbus_message_iter_open_container(&list, DBUS_TYPE_DICT_ENTRY, NULL, &pair);
    dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, "s", &value);
    dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &why);
    dbus_message_iter_close_container(&pair, &value);
    dbus_message_iter_close_container(&list, &pair);
    dbus_message_iter_close_container(&all, &list);
    bloodcast_ask(bloodcast_bus(), call, 5000, holds, NULL);
}

// A missing Control installation must not keep the launcher from starting.
uint64_t bloodcast_control_catalog(uint8_t *out, size_t cap) {
    return cap && tool((char *)out, cap, "/usr/bin/omarchy-control catalog --json")
        ? strlen((char *)out) : 0;
}
