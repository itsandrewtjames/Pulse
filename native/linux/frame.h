// What one of Blood's frames is made of: `FrameBuffers` in its `ui` package, as `ui.WindowHost.present_frame` hands
// it over. Derived from pkg/ui/mac/ui_types.h and ui_clips.h of Blood 0.0.23.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef float F2 __attribute__((ext_vector_type(2)));
typedef float F4 __attribute__((ext_vector_type(4)));
typedef uint32_t U4 __attribute__((ext_vector_type(4)));
typedef _Float16 H4 __attribute__((ext_vector_type(4)));

typedef struct {
    F4 rect;
    F4 clip;
    uint32_t kind;
    uint32_t flags;
    H4 radii;
    H4 border;
    H4 fill;
    H4 second_ink;
    H4 shadow;
} QuadInst;
_Static_assert(sizeof(QuadInst) == 80, "QuadInst");

typedef struct {
    F4 ctrl;
    F4 end_w;
    H4 arc;
    H4 ink;
    U4 meta;
} StrokeInst;
_Static_assert(sizeof(StrokeInst) == 64, "StrokeInst");

typedef struct {
    F2 a;
    F2 b;
    F2 c;
    H4 ink_a;
    H4 ink_b;
    H4 ink_c;
    U4 meta;
} TriInst;
_Static_assert(sizeof(TriInst) == 64, "TriInst");

typedef struct {
    F4 rect;
    F4 clip;
    F4 uv;
    H4 tint;
    uint32_t image;
    uint32_t flags;
} ImageInst;
_Static_assert(sizeof(ImageInst) == 64, "ImageInst");

typedef struct {
    F4 rect;
    F4 clip;
    uint32_t byte_off;
    uint32_t byte_len;
    uint16_t size_milli; // 1/64 of a point, as encoded by Blood.
    uint8_t face;
    uint8_t align;
    uint8_t rgba[4];
    F2 shift;
    float loose;
    float fade_y;
} TextRun;
_Static_assert(sizeof(TextRun) == 64, "TextRun");

typedef struct {
    F4 rect;
    F4 radii;
} ClipRect;
_Static_assert(sizeof(ClipRect) == 32, "ClipRect");

// QuadInst.kind
#define QUAD_RECT      0u
#define QUAD_HOLE      1u
#define QUAD_GLASS     2u
#define QUAD_GLASS_PILL 3u
#define QUAD_GLOW      4u
#define QUAD_GRADIENT  5u

// QuadInst.flags, ImageInst.flags, TriInst.meta[1] and StrokeInst.meta[2]
#define FLAG_SQUIRCLE   1u
#define FLAG_OVERLAY    4u
#define FLAG_FROST      16u
#define FLAG_CLIP_INDEX 32u // bits 16..31 name one of the frame's clips
#define FLAG_BAND(f)    (((f) >> 8u) & 255u)

// TextRun.align: bits 0..1 left, middle, right
#define RUN_TRIM_CAP   0x04u
#define RUN_BANDED     0x08u
#define RUN_ON_LIGHT   0x10u
#define RUN_ON_DARK    0x20u
#define RUN_CLIP_INDEX 0x40u
#define RUN_OVERLAY    0x80u

#define NO_CLIP        0xFFFFFFFFu
#define IMAGE_EXTERNAL 0x80000000u

// TextRun.face: the system sans in regular, medium, semibold and bold, the monospace, light, monospaced digits;
// from FACE_USER on what `bloodcast_text_face` put there.
#define FACE_MONO    4u
#define FACE_LIGHT   5u
#define FACE_TABULAR 6u
#define FACE_USER    16u
#define FACE_SLOTS   256u
