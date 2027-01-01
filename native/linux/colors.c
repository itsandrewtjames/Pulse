// Whether the desktop is light or dark, and its accent color. The portal says so and tells of changes. Where there is none,
// the files and settings that other apps go by say it, and they are looked at again now and then.
#include "desktop.h"
#include "settings.h"
#include "window.h"

#include <sys/stat.h>

// Keep the last complete palette while Omarchy replaces the theme directory.
static unsigned palette[] = {0x1a1b26, 0xa9b1d6, 0x292e42, 0x7aa2f7, 0x24283b, 0xf7768e};
static void refresh(void) {
    static char *path;
    static struct stat last;
    if (!path) {
        const char *state = getenv("XDG_STATE_HOME");
        path = state && *state == '/' ? bloodcast_format("%s/omarchy/current/theme/colors.toml", state)
            : bloodcast_format("%s/.local/state/omarchy/current/theme/colors.toml", bloodcast_home());
    }
    struct stat st;
    if (stat(path, &st) || (st.st_ino == last.st_ino && st.st_mtim.tv_sec == last.st_mtim.tv_sec &&
                           st.st_mtim.tv_nsec == last.st_mtim.tv_nsec)) return;
    FILE *file = fopen(path, "r");
    if (!file) return;
    const char *keys[] = {"background", "foreground", "selection", "accent", "lighter_background", "red"};
    unsigned next[6] = {0}, seen = 0;
    char line[512], key[64], hex[7];
    while (fgets(line, sizeof line, file)) {
        if (sscanf(line, " %63[a-z_] = %*[\"'#]%6[0-9a-fA-F]", key, hex) != 2 || strlen(hex) != 6) continue;
        for (int i = 0; i < 6; i++) if (!strcmp(key, keys[i])) {
            next[i] = strtoul(hex, NULL, 16);
            seen |= 1u << i;
        }
    }
    fclose(file);
    if ((seen & 11) != 11) return;
    if (!(seen & 4)) next[2] = next[0];
    if (!(seen & 16)) next[4] = next[2];
    if (!(seen & 32)) next[5] = next[3];
    memcpy(palette, next, sizeof next);
    last = st;
}

uint64_t bloodcast_palette(uint64_t index) { return index < 6 ? palette[index] : 0; }

uint64_t bloodcast_desktop_colors(void) {
    refresh();
    unsigned c = palette[0];
    bool light = 299*(c>>16) + 587*((c>>8)&255) + 114*(c&255) > 128000;
    return palette[3] | ((uint64_t)light << 24);
}

uint64_t bloodcast_appear(uint64_t how) { return bloodcast_desktop_colors() >> 24; }
