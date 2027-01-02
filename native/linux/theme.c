// The user's icon theme: which one it is, and which of its files suits a size.
#include "icons.h"
#include "desktop.h"
#include "settings.h"
#include "window.h"
#include <limits.h>
#include <unistd.h>
#include <sys/inotify.h>

// --- Which theme

char *bloodcast_config_entry(const char *name, const char *group, const char *key) {
    char *path = bloodcast_format("%s/%s", bloodcast_config_home(), name), *text = bloodcast_read_file(path, NULL);
    char *value = text ? bloodcast_entry(text, group, key, false) : NULL;
    free(path);
    free(text);
    return value && *value ? value : (free(value), NULL);
}

static bool there(const char *theme) {
    if (!theme || !*theme || strchr(theme, '/')) return false;
    bool is = false;
    char *path = bloodcast_format("%s/.icons/%s/index.theme", bloodcast_home(), theme);
    is |= access(path, R_OK) == 0;
    free(path);
    for (const char *const *dir = bloodcast_data_dirs(); *dir && !is; dir++) {
        path = bloodcast_format("%s/icons/%s/index.theme", *dir, theme);
        is |= access(path, R_OK) == 0;
        free(path);
    }
    return is;
}

// The name of the theme that is set, to free, or NULL as long as the desktop may still say.
static char *find(void) {
    static uint64_t asked_at;
    bool kde = bloodcast_desktop() == DESKTOP_KDE;
    char *found = kde ? bloodcast_config_entry("kdeglobals", "Icons", "Theme") : NULL;
    if (!there(found) && !kde) free(found), found = bloodcast_x_setting("Net/IconThemeName");
    if (!there(found)) {
        const char *said = bloodcast_setting(kde ? "Theme" : "icon-theme");
        // The desktop answers soon, if it does.
        if (!asked_at) asked_at = bloodcast_now_ns();
        if (!said && bloodcast_bus() && !bloodcast_settings_known() && bloodcast_now_ns() - asked_at < 700000000ull) {
            free(found);
            return NULL;
        }
        free(found);
        found = said ? strdup(said) : NULL;
    }
    if (!there(found)) free(found), found = bloodcast_config_entry("gtk-3.0/settings.ini", "Settings", "gtk-icon-theme-name");
    static const char *const usual[] = { "Adwaita", "breeze", "Papirus", "Yaru", "Mint-Y", "elementary", "hicolor" };
    for (size_t i = 0; i < sizeof usual / sizeof *usual && !there(found); i++) free(found), found = strdup(usual[i]);
    return found;
}

static char *name;
static bool look_again;

static void use(char *found) {
    char *before = bloodcast_kept("icon-theme");
    if (!before || strcmp(before, found)) bloodcast_keep("icon-theme", found);
    free(before);
    free(name);
    name = found;
}

const char *bloodcast_icon_theme(void) {
    if (name) return name;
    char *found = find();
    if (found) use(found);
    else {
        // It is that of the last time, most likely, and then the first picture has the icons already.
        found = bloodcast_kept("icon-theme");
        if (there(found)) name = found;
        else free(found);
    }
    return name;
}

// Check for in-place updates and atomic replacements when the launcher reopens.
// A single nonblocking read avoids polling every application on each keystroke.
static int icon_events = -1;

void bloodcast_watch_icon(const char *file) {
    if (icon_events < 0) icon_events = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (icon_events >= 0) inotify_add_watch(icon_events, file, IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF);
}

static bool artwork_changed(void) {
    if (icon_events < 0) return false;
    char events[4096];
    if (read(icon_events, events, sizeof events) <= 0) return false;
    close(icon_events);
    icon_events = -1;
    return true;
}

void bloodcast_check_icons(void) {
    look_again = true;
    bloodcast_wake_loop();
}

uint64_t bloodcast_icons_outdated(void) {
    if (!look_again || !name) return 0;
    char *found = find();
    if (!found) return 0;
    look_again = false;
    bool changed = artwork_changed();
    if (!strcmp(found, name)) return free(found), changed;
    use(found);
    return 1;
}

// --- Its folders

typedef struct { char *path; int least, most, size, away; } Folder;
typedef struct {
    char *name, *parents;
    Folder *folders;
    size_t count;
    int px; // what `folders` are sorted for
} Theme;

static Theme themes[24];
static size_t theme_count;

static void add_folders(Theme *t, const char *sub, int size, int scale, char type, int least, int most, int threshold) {
    if (!size) return;
    if (type == 'T') least = size - threshold, most = size + threshold;
    else if (type != 'S') least = most = size;
    const char *const *dirs = bloodcast_data_dirs();
    for (int i = -1; i < 0 || dirs[i]; i++) {
        char *path = i < 0 ? bloodcast_format("%s/.icons/%s/%s", bloodcast_home(), t->name, sub) : bloodcast_format("%s/icons/%s/%s", dirs[i], t->name, sub);
        Folder *grown = access(path, X_OK) ? NULL : realloc(t->folders, (t->count + 1) * sizeof *grown);
        if (!grown) {
            free(path);
            continue;
        }
        t->folders = grown;
        grown[t->count++] = (Folder){ path, least * scale, most * scale, size * scale, 0 };
    }
}

static Theme *theme_called(const char *name) {
    for (size_t i = 0; i < theme_count; i++) if (!strcmp(themes[i].name, name)) return &themes[i];
    if (theme_count == 24 || !there(name)) return NULL;
    Theme *t = &themes[theme_count++];
    *t = (Theme){ .name = strdup(name) };
    char *path = bloodcast_format("%s/.icons/%s/index.theme", bloodcast_home(), name), *text = bloodcast_read_file(path, NULL);
    free(path);
    for (const char *const *dir = bloodcast_data_dirs(); *dir && !text; dir++) {
        path = bloodcast_format("%s/icons/%s/index.theme", *dir, name);
        text = bloodcast_read_file(path, NULL);
        free(path);
    }
    t->parents = text ? bloodcast_entry(text, "Icon Theme", "Inherits", false) : NULL;
    // Big ones have a few hundred folders, so all of them in one go.
    char *rest = text, folder[256] = "", type = 'T';
    int size = 0, scale = 1, least = 0, most = 0, threshold = 2;
    for (char *line; (line = strsep(&rest, "\n"));) {
        line[strcspn(line, "\r")] = 0;
        if (*line == '[') {
            if (*folder) add_folders(t, folder, size, scale, type, least ? least : size, most ? most : size, threshold);
            snprintf(folder, sizeof folder, "%.*s", (int)strcspn(line + 1, "]"), line + 1);
            if (!strcmp(folder, "Icon Theme")) folder[0] = 0;
            size = least = most = 0, scale = 1, threshold = 2, type = 'T';
            continue;
        }
        char *value = strchr(line, '=');
        if (!value) continue;
        char *end = value;
        while (end > line && end[-1] == ' ') end--;
        *end = 0;
        value += 1 + strspn(value + 1, " ");
        if (!strcmp(line, "Size")) size = atoi(value);
        else if (!strcmp(line, "Scale")) scale = atoi(value) > 0 ? atoi(value) : 1;
        else if (!strcmp(line, "MinSize")) least = atoi(value);
        else if (!strcmp(line, "MaxSize")) most = atoi(value);
        else if (!strcmp(line, "Threshold")) threshold = atoi(value);
        else if (!strcmp(line, "Type")) type = *value;
    }
    if (*folder) add_folders(t, folder, size, scale, type, least ? least : size, most ? most : size, threshold);
    free(text);
    return t;
}

static int by_distance(const void *a, const void *b) { return ((const Folder *)a)->away - ((const Folder *)b)->away; }

// Making one smaller looks better than making one larger.
static int distance(const Folder *f, int px) { return px < f->least ? f->least - px : px > f->most ? 100000 + px - f->most : 0; }

static bool no_drawings;
void bloodcast_theme_without_drawings(bool on) { no_drawings = on; }

static char *file_in(const char *folder, const char *name) {
    static const char *const endings[] = { "svg", "png", "svgz", "xpm" };
    char path[1024];
    for (int i = 0; i < 4; i++) {
        if (no_drawings && i % 2 == 0) continue;
        int n = snprintf(path, sizeof path, "%s/%s.%s", folder, name, endings[i]);
        if (n > 0 && n < (int)sizeof path && access(path, R_OK) == 0) return strdup(path);
    }
    return NULL;
}

static char *icon_in(const char *theme, const char *name, int px, int depth, const char **seen) {
    for (int i = 0; i < depth; i++) if (!strcmp(seen[i], theme)) return NULL;
    Theme *t = depth < 16 ? theme_called(theme) : NULL;
    if (!t) return NULL;
    if (t->px != px) {
        t->px = px;
        for (size_t i = 0; i < t->count; i++) t->folders[i].away = distance(&t->folders[i], px);
        if (t->count) qsort(t->folders, t->count, sizeof *t->folders, by_distance);
    }
    for (size_t i = 0; i < t->count; i++) {
        char *found = file_in(t->folders[i].path, name);
        if (found) return found;
    }
    seen[depth] = t->name;
    char *parents = t->parents ? strdup(t->parents) : NULL, *rest = parents, *found = NULL;
    for (char *one; !found && (one = strsep(&rest, ",;"));) {
        one += strspn(one, " ");
        if (*one && strcmp(one, "hicolor")) found = icon_in(one, name, px, depth + 1, seen);
    }
    free(parents);
    return found;
}

char *bloodcast_theme_icon(const char *theme, const char *name, int px) {
    if (!*name) return NULL;
    if (*name == '/') return access(name, R_OK) == 0 ? strdup(name) : NULL;
    const char *seen[17];
    char *found = theme ? icon_in(theme, name, px, 0, seen) : NULL;
    if (!found) found = icon_in("hicolor", name, px, 0, seen);
    // Where icons went before there were themes.
    for (const char *const *dir = bloodcast_data_dirs(); *dir && !found; dir++) {
        char *folder = bloodcast_format("%s/pixmaps", *dir);
        found = file_in(folder, name);
        free(folder);
        folder = bloodcast_format("%s/icons", *dir);
        if (!found) found = file_in(folder, name);
        free(folder);
    }
    // Some write the file's ending too.
    const char *dot = strrchr(name, '.');
    if (!found && dot && (!strcmp(dot, ".png") || !strcmp(dot, ".svg") || !strcmp(dot, ".xpm"))) {
        char *plain = strndup(name, (size_t)(dot - name));
        found = bloodcast_theme_icon(theme, plain, px);
        free(plain);
    }
    return found;
}
