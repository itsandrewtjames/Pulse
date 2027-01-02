// The icons of apps and files, and the pictures in files, as Blood asks for them while it draws.
#include "icons.h"
#include "../tile.inc"
#include "clipboard.h"
#include "desktop.h"
#include "window.h"
#include <dirent.h>
#include <math.h>
#include <sys/stat.h>
#include <unistd.h>

// What `bloodcast_draw_icon` says of an icon that is still being made.
#define LATER UINT64_MAX

// --- What is being made, and what is done and waits to be fetched

typedef struct Making {
    struct Making *next;
    char *key;
    uint8_t *rgba; // NULL as well when there is none
    size_t len;
    bool done, light, drawing, extension;
    char *keep_at;
} Making;
static Making *making;

static Making *made(const char *key) {
    for (Making *m = making; m; m = m->next) if (!strcmp(m->key, key)) return m;
    return NULL;
}

static void drop(Making *gone) {
    for (Making **m = &making; *m; m = &(*m)->next) {
        if (*m != gone) continue;
        *m = gone->next;
        free(gone->key), free(gone->rgba), free(gone->keep_at), free(gone);
        return;
    }
}

static void picture_came(void *data, const uint8_t *rgba) {
    Making *m = data;
    m->done = true;
    m->rgba = rgba ? malloc(m->len) : NULL;
    if (m->rgba) {
        memcpy(m->rgba, rgba, m->len);
        // Icons meant for a bar are one dark shape, whatever is behind them.
        for (size_t i = 0; m->light && i < m->len; i += 4) m->rgba[i] = 0xDC, m->rgba[i + 1] = 0xD9, m->rgba[i + 2] = 0xDA;
        if (m->keep_at) {
            char *fresh = bloodcast_format("%s.%d", m->keep_at, (int)getpid());
            FILE *f = fopen(fresh, "wbe");
            bool ok = f && fwrite(m->rgba, 1, m->len, f) == m->len;
            if (f) ok &= fclose(f) == 0;
            if (!ok || rename(fresh, m->keep_at)) unlink(fresh);
            free(fresh);
        }
    }
    bloodcast_wake_loop();
}

static Making *begin(const char *key, PictureBox box, const char *path, const uint8_t *bytes, size_t len) {
    // Those that scrolled away before they were done are nobody's any more.
    size_t count = 0;
    for (Making *m = making; m; m = m->next) count += m->done;
    for (Making *m = making, *next; m && count > 40; m = next) {
        next = m->next;
        if (m->done) { drop(m); count--; }
    }
    Making *m = calloc(1, sizeof *m);
    if (!m) abort();
    *m = (Making){ .next = making, .key = strdup(key), .len = (size_t)box.w * box.h * 4 };
    m->extension = box.kind == PICTURE_EXTENSION;
    making = m;
    bloodcast_picture_ask(box, path, bytes, len, picture_came, m);
    return m;
}

// --- Which icon

// The folders of the user's that have an icon of their own.
static const char *special_folder(const char *path) {
    static const char *const known[][2] = {
        { "XDG_DESKTOP_DIR", "user-desktop" }, { "XDG_DOWNLOAD_DIR", "folder-download" }, { "XDG_DOCUMENTS_DIR", "folder-documents" }, { "XDG_MUSIC_DIR", "folder-music" },
        { "XDG_PICTURES_DIR", "folder-pictures" }, { "XDG_VIDEOS_DIR", "folder-videos" }, { "XDG_TEMPLATES_DIR", "folder-templates" }, { "XDG_PUBLICSHARE_DIR", "folder-publicshare" },
    };
    if (!strcmp(path, bloodcast_home())) return "user-home";
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        const char *folder = bloodcast_user_folder(known[i][0]);
        if (folder && !strcmp(folder, path)) return known[i][1];
    }
    return NULL;
}

static bool ends_with(const char *text, const char *end) {
    size_t n = strlen(text), m = strlen(end);
    return n >= m && !strcmp(text + n - m, end);
}

// The picture file for what is at `path`, to free, or NULL.
static char *icon_of(const char *path, const char *theme, int px) {
    char *found = NULL;
    // One of an app's own actions has the app's icon, or its own.
    const char *hash = strstr(path, ".desktop#");
    char *file = hash ? strndup(path, (size_t)(hash - path) + 8) : strdup(path);
    if (ends_with(file, ".desktop")) {
        char *text = bloodcast_read_file(file, NULL), *group = hash ? bloodcast_format("Desktop Action %s", hash + 9) : NULL;
        char *name = text && group ? bloodcast_entry(text, group, "Icon", false) : NULL;
        if (name && *name) found = bloodcast_theme_icon(theme, name, px);
        free(name);
        name = text && !found ? bloodcast_entry(text, "Desktop Entry", "Icon", true) : NULL;
        if (name) found = bloodcast_theme_icon(theme, name, px);
        free(name), free(group), free(text), free(file);
        return found ? found : bloodcast_theme_icon(theme, "application-x-executable", px);
    }
    const char *kind = bloodcast_kind_of(file);
    char own[128] = "", plain[128] = "";
    if (!strcmp(kind, "inode/directory")) {
        const char *special = special_folder(file);
        if (special) found = bloodcast_theme_icon(theme, special, px);
        snprintf(own, sizeof own, "folder");
        snprintf(plain, sizeof plain, "inode-directory");
    } else bloodcast_kind_icons(kind, own, plain, sizeof own);
    if (!found) found = bloodcast_theme_icon(theme, own, px);
    if (!found) found = bloodcast_theme_icon(theme, plain, px);
    if (!found) found = bloodcast_theme_icon(theme, "text-x-generic", px);
    if (!found) found = bloodcast_theme_icon(theme, "unknown", px);
    free(file);
    return found;
}

static const uint8_t logo[] = {
#embed "../../assets/icon.png"
};

void bloodcast_own_icon_ask(uint32_t side, void (*done)(void *, const uint8_t *), void *data) {
    bloodcast_picture_ask((PictureBox){ .kind = PICTURE_ICON, .w = side, .h = side, .scale = 1 }, NULL, logo, sizeof logo, done, data);
}

// --- Icons kept from the last time, one file for each app, so that the palette opens complete

static uint64_t mix(uint64_t h, const void *bytes, size_t len) {
    for (size_t i = 0; i < len; i++) h = (h ^ ((const uint8_t *)bytes)[i]) * 0x100000001B3u;
    return h;
}

static const char *kept_folder(void) {
    static char *folder;
    if (folder) return folder;
    folder = bloodcast_format("%s/pulse", bloodcast_cache_home());
    mkdir(bloodcast_cache_home(), 0700);
    mkdir(folder, 0700);
    free(folder);
    folder = bloodcast_format("%s/pulse/icons", bloodcast_cache_home());
    mkdir(folder, 0700);
    // Those of apps that are gone, and of themes the user tried, go when it grows too large.
    DIR *all = opendir(folder);
    size_t count = 0;
    while (all && readdir(all)) count++;
    if (count > 3000) {
        rewinddir(all);
        for (struct dirent *e; (e = readdir(all));) if (e->d_name[0] != '.') unlinkat(dirfd(all), e->d_name, 0);
    }
    if (all) closedir(all);
    return folder;
}

static char *kept_path(const char *path, const char *theme, const char *file, size_t side) {
    struct stat st;
    if (stat(path, &st)) return NULL;
    uint64_t h = mix(0xCBF29CE484222325u, path, strlen(path));
    h = mix(h, theme, strlen(theme) + 1);
    h = mix(h, &st.st_mtim, sizeof st.st_mtim);
    // A theme can replace artwork without touching the app's desktop entry.
    if (stat(file, &st)) return NULL;
    h = mix(h, file, strlen(file));
    h = mix(h, &st.st_ino, sizeof st.st_ino);
    h = mix(h, &st.st_ctim, sizeof st.st_ctim);
    return bloodcast_format("%s/%016llx-%zu", kept_folder(), (unsigned long long)h, side);
}

static bool kept(const char *at, uint8_t *out, size_t need) {
    FILE *f = at ? fopen(at, "rbe") : NULL;
    bool ok = f && fread(out, 1, need, f) == need && fgetc(f) == EOF;
    if (f) fclose(f);
    return ok;
}

static uint64_t file_icon(const char *name, size_t side, uint8_t *out) {
    size_t need = side * side * 4;
    const char *theme = *name ? bloodcast_icon_theme() : "";
    // What the desktop answers wakes the loop, and if it does not, the next turn comes anyway.
    if (!theme) return LATER;
    char key[4400];
    snprintf(key, sizeof key, "%zu %s %s", side, theme, name);
    Making *m = made(key);
    if (m && !m->done) return LATER;
    bool again = false;
    if (m) {
        bool ok = m->rgba != NULL;
        if (ok) memcpy(out, m->rgba, need);
        // Not every system can draw SVG, and most icons are there as pictures too.
        again = !ok && m->drawing;
        drop(m);
        if (!again) return ok || bloodcast_glyph("info", (float)side * 0.6f, 1, 0x88888E, side, false, out) ? side : 0;
    }
    PictureBox box = { .kind = PICTURE_ICON, .w = (uint32_t)side, .h = (uint32_t)side, .scale = 1 };
    if (!*name) {
        begin(key, box, NULL, logo, sizeof logo);
        return LATER;
    }
    bloodcast_theme_without_drawings(again);
    char *file = icon_of(name, theme, (int)side);
    bloodcast_theme_without_drawings(false);
    if (!file) {
        return bloodcast_glyph("info", (float)side * 0.6f, 1, 0x88888E, side, false, out) ? side : 0;
    }
    char *keep_at = NULL;
    if (strstr(name, ".desktop")) {
        bloodcast_watch_icon(file);
        keep_at = kept_path(name, theme, file, side);
        if (kept(keep_at, out, need)) return free(keep_at), free(file), side;
    }
    m = begin(key, box, file, NULL, 0);
    m->light = strstr(file, "-symbolic.") != NULL;
    m->drawing = !again && (ends_with(file, ".svg") || ends_with(file, ".svgz"));
    m->keep_at = keep_at;
    free(file);
    return LATER;
}

// Draws an icon into a square of `box` points at `scale`, as straight-alpha sRGB RGBA, and returns its side in pixels,
// 0 when there is none, or all ones while it is being made. Kind 0 is that of the file at `name`, kind 1 one of our own
// at `pt` points in the colour `ink`, and kind 2 the emoji `name` at `pt` points,
// both with ON_TILE on a tile. `wait` is for macOS: here nothing waits.
uint64_t bloodcast_draw_icon(uint64_t kind, uint64_t wait, float box, float pt, float scale, uint32_t ink, const uint8_t *name, size_t len, uint8_t *out, size_t cap) {
    (void)wait;
    size_t side = (size_t)lroundf(box * scale);
    if (!side || side * side * 4 > cap) return 0;
    if (kind & 2) {
        uint64_t drawn = bloodcast_emoji_draw(name, len, box, pt, scale, out, cap);
        if (kind & ON_TILE && drawn == side) put_on_tile(out, side, scale, is_dark_ink(ink));
        return drawn;
    }
    memset(out, 0, side * side * 4);
    char *called = bloodcast_text_of(name, len);
    uint64_t is = kind & 1 ? (bloodcast_glyph(called, pt, scale, ink, side, kind & ON_TILE, out) ? side : 0) : kind == 0 ? file_icon(called, side, out) : 0;
    free(called);
    return is;
}

// Draws the picture of a file, or of the kept picture `#number`, into a box of `w` x `h` points at `scale`, as
// straight-alpha sRGB RGBA. Returns 1 when it is there, 0 while it is being made, or 2 when there is none.
uint64_t bloodcast_thumb(const uint8_t *bytes, size_t len, float w, float h, float scale, float radius, uint8_t *out, size_t cap) {
    PictureBox box = { .kind = PICTURE_THUMB, .w = (uint32_t)lroundf(w * scale), .h = (uint32_t)lroundf(h * scale), .scale = scale, .radius = radius * scale };
    size_t need = (size_t)box.w * box.h * 4;
    if (need > cap) return 2;
    char key[4200], *name = bloodcast_text_of(bytes, len);
    snprintf(key, sizeof key, "%ux%u %s", box.w, box.h, name);
    Making *m = made(key);
    uint64_t is = 0;
    if (m && m->done) {
        is = m->rgba ? 1 : 2;
        if (m->rgba) memcpy(out, m->rgba, need);
        drop(m);
    } else if (!m && name[0] == '#') {
        size_t n = 0;
        const uint8_t *picture = bloodcast_picture(strtoull(name + 1, NULL, 10), &n);
        if (picture) begin(key, box, NULL, picture, n);
        else is = 2;
    } else if (!m) begin(key, box, name, NULL, 0);
    free(name);
    return is;
}

// At most two of the four helpers can be waiting on a site. The others are free for the rest of the search.
uint64_t bloodcast_extension_thumb(const uint8_t *bytes, size_t len, float w, float h, float scale, float radius, uint32_t ink, uint8_t *out, size_t cap) {
    PictureBox box = { .kind = PICTURE_EXTENSION, .ink = ink, .w = (uint32_t)lroundf(w * scale), .h = (uint32_t)lroundf(h * scale), .scale = scale, .radius = radius * scale };
    size_t need = (size_t)box.w * box.h * 4;
    if (!need || need > cap || need > (2 << 20) || len >= 4096) return 2;
    char *name = bloodcast_text_of(bytes, len);
    char *key = bloodcast_format("picture %ux%u %x %s", box.w, box.h, ink, name);
    Making *m = made(key);
    uint64_t is = 0;
    if (m && m->done) {
        is = m->rgba ? 1 : 2;
        if (m->rgba) memcpy(out, m->rgba, need);
        drop(m);
    } else if (!m) {
        size_t busy = 0;
        for (Making *p = making; p; p = p->next) busy += p->extension && !p->done;
        if (busy < 2) begin(key, box, name, NULL, 0);
    }
    free(key);
    free(name);
    return is;
}
