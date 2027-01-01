// Fonts and shaping, for drawing and measuring alike. FreeType, HarfBuzz and Fontconfig are opened by the first text.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void bloodcast_hurry(void);

// One shaped glyph: `font` is a sized font, for `bloodcast_text_raster`. Lengths are in pixels.
typedef struct {
    uint32_t gid, cluster;
    float    adv, dx, dy;
    uint16_t font;
} Shaped;

typedef struct {
    float ascent, descent, line, cap;
} FontMetrics;

typedef struct {
    uint32_t w, h;
    int32_t  left, top; // from the pen, upwards
    bool     color;  // sRGB with alpha, premultiplied, instead of coverage
    uint8_t *pixels; // rows of w (or w * 4) bytes, good until the next call
} Raster;

// `size_64` is a size in 1/64 of a point, as in TextRun.
bool          bloodcast_text_font(uint32_t face, uint32_t size_64, float scale, FontMetrics *out);
// Good until the next call. The first letter says which way the line runs, and glyphs go from left to right either way.
const Shaped *bloodcast_text_shape(uint32_t face, uint32_t size_64, float scale, const uint8_t *s, uint32_t len, uint32_t *count, float *width);
// The same for a piece of a paragraph, which says itself how it runs.
typedef enum { RUNS_AS_IT_BEGINS, RUNS_RIGHT, RUNS_LEFT } Runs;
const Shaped *bloodcast_text_shape_piece(uint32_t face, uint32_t size_64, float scale, const uint8_t *s, uint32_t len, Runs runs, uint32_t *count, float *width);
// Whether any of it is written from right to left, and then how the whole of it runs.
bool          bloodcast_text_turns(const uint8_t *s, uint32_t len, Runs *runs);
// Sets `can` for each byte that may begin a line although no space is before it, and returns whether there is any.
bool          bloodcast_text_breaks(const uint8_t *s, uint32_t len, bool *can);
bool          bloodcast_text_ellipsis(uint32_t face, uint32_t size_64, float scale, Shaped *out);
bool          bloodcast_text_raster(uint16_t font, uint32_t gid, uint32_t quarter, bool heavy, Raster *out);
// Which size and file a sized font stands for: what a glyph's picture is kept under.
uint64_t      bloodcast_text_key(uint16_t font);
// Whether its glyphs stand on whole pixels, as nobody sees a quarter of one there.
bool          bloodcast_text_large(uint16_t font);
