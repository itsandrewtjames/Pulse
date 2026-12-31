// How each kind of glass looks.
#pragma once
#include "gpu.h"
uint64_t bloodcast_palette(uint64_t index);

// `GlassRim.glow_spread` names one of these; `glass.blood` has the numbers of those it asks for.
typedef enum {
    GLASS_REGULAR, // panels, menus and buttons: soft, and evens out what is behind it so that words on it can be read
    GLASS_CLEAR,   // shows what is behind it nearly as it is
    GLASS_LENS,    // the knob of a switch or slider under the finger
    GLASS_KINDS,
    GLASS_FLUID = GLASS_KINDS, // regular glass that runs together with what is next to it
} GlassKind;

// Goes to the shader as it is. Lengths in points, colours and amounts as seen (sRGB), shares of the glass's height.
typedef struct {
    float black, white, chroma, fill;     // where black and white come out, how strong hues do, white laid over all
    float ceiling, ceiling_large, soft, haze; // how much of white is left at the top, on small glass and large; the
                                          // blur, and how much of it small glass takes: large glass takes all
    float bevel, bend, spill, line;       // how wide the edge that bends is, how far it bends at most, how much of
                                          // what lies outside shows on the very edge, and the lit line. Both of the
                                          // first are points and no shares where `bevel` is below 0. Where `bend` is
                                          // below 0 it is a lens: all under it is that much smaller, and `haze` darker
    float glow, side, cast_blur, cast;    // light inside the edge, the dark line at the sides, or below 0 all around, the
                                          // shadow
    float face[4];                        // all there is when nothing can be seen through it, and how solid it is
} Optics;

// Glass that stands on a window which looks like `l`.
Optics bloodcast_glass_of(const BloodcastLook *l, GlassKind kind);
// The glass of that window itself.
Optics bloodcast_pane_of(const BloodcastLook *l);
