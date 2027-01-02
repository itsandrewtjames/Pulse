// Icons: Bloodcast's own (glyph.c), those of apps and files (icons.c, theme.c), and what decodes pictures (pictures.c).
#pragma once
#include "host.h"

// The icon of a file (kind 0), one of our own (1) or an emoji (2) for Blood, see icons.c.
uint64_t bloodcast_draw_icon(uint64_t kind, uint64_t wait, float box, float pt, float scale, uint32_t ink, const uint8_t *name, size_t len, uint8_t *out, size_t cap);

// Draws one of Bloodcast's own icons at `pt` points in the middle of a side x side box, as straight RGBA. False when
// there is none of that name.
bool bloodcast_glyph(const char *name, float pt, float scale, uint32_t ink, size_t side, bool tile, uint8_t *out);

// The name of the user's icon theme, or NULL as long as nobody knows.
const char *bloodcast_icon_theme(void);
// Sees to it that `bloodcast_icons_outdated` looks whether the user has chosen another theme since. That says so once, and
// then the icons of files have to be drawn again.
void bloodcast_check_icons(void);
void bloodcast_watch_icon(const char *file);
uint64_t bloodcast_icons_outdated(void);
// The file of the icon called `name` that suits `px` pixels best, to free, or NULL.
char *bloodcast_theme_icon(const char *theme, const char *name, int px);
// While this is on, it only finds pictures, and no SVG.
void bloodcast_theme_without_drawings(bool on);

// Pictures are decoded in a process of their own, which ends when there is nothing more to do. So their libraries
// never stay in Bloodcast's memory, and a broken file can't take Bloodcast with it.
typedef enum {
    PICTURE_ICON,  // fills the box, whatever its own size
    PICTURE_THUMB, // the picture of a file, never larger than its own size, with round corners
    PICTURE_EXTENSION, // a permitted https address or a file under kept/
} PictureKind;
typedef struct {
    PictureKind kind;
    uint32_t w, h;     // the box, in pixels
    float scale;       // pixels of the box for one of the picture's own, at most
    float radius;      // of the corners, in pixels
    uint32_t ink;      // for a sign in one color
} PictureBox;
// Decodes the file at `path`, or `bytes` when that is NULL, into the box. `done` gets w * h straight RGBA pixels, or
// NULL when there is no picture. It is called by the loop, never at once.
void bloodcast_picture_ask(PictureBox box, const char *path, const uint8_t *bytes, size_t len, void (*done)(void *, const uint8_t *rgba), void *data);
// The same for Bloodcast's own icon, in a square of `side` pixels.
void bloodcast_own_icon_ask(uint32_t side, void (*done)(void *, const uint8_t *rgba), void *data);
// Forgets everything that has not been begun yet; `done` gets NULL for it.
void bloodcast_pictures_drop(void);
// Whether this process was started to decode pictures. If so, it has done so when this returns.
bool bloodcast_pictures_served(void);
// In emoji.c: draws the emoji `text`, `pt` points large, in the middle of a square of `box` points at `scale`, as RGBA
// with straight alpha. Returns the square's side in pixels, or 0 when there is no such emoji.
uint64_t bloodcast_emoji_draw(const uint8_t *text, size_t len, float box, float pt, float scale, uint8_t *out, size_t cap);
