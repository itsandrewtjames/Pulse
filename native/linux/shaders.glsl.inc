// The shaders. Each program is this file with VERTEX or FRAGMENT and its own name defined.
//
// Quads, strokes, triangles, images and glyphs are Blood's own (pkg/ui/mac/shaders.metal.inc), so that a frame looks the
// same here as on macOS. Colours are linear and premultiplied. The first row of every picture is its top.
precision highp float;
precision highp int;
precision highp sampler2D;

uniform vec4 u_view;  // the size of the frame in points, pixels per point, and 1 where colours mix as they are stored, 2 where a page fades as well, 3 where that is on the left
uniform sampler2D u_clips;

#define PX (u_view.z)
#define SOFT (0.5 / max(u_view.z, 1.0)) // half of the ramp of a smooth edge

const uint NO_CLIP = 0xFFFFFFFFu;

#ifdef VERTEX

vec2 corner() { return vec2(float((0x1Au >> uint(gl_VertexID)) & 1u), float((0x34u >> uint(gl_VertexID)) & 1u)); }

vec4 place(vec2 pt) { return vec4(pt / max(u_view.xy, vec2(1.0)) * 2.0 - 1.0, 0.0, 1.0); }

void clip_at(uint slot, out vec4 box, out vec4 radii) {
    ivec2 size = textureSize(u_clips, 0);
    ivec2 at = ivec2(int(slot % uint(size.x / 2)) * 2, int(slot / uint(size.x / 2)));
    if (slot == NO_CLIP) { box = vec4(0.0); radii = vec4(0.0); return; }
    if (at.y >= size.y) { box = vec4(0.0, 0.0, -1.0, -1.0); radii = vec4(0.0); return; }
    box = texelFetch(u_clips, at, 0);
    radii = texelFetch(u_clips, at + ivec2(1, 0), 0);
}

void clip_of(uint flags, vec4 own, out vec4 box, out vec4 radii) {
    box = own;
    radii = vec4(0.0);
    if ((flags & 32u) != 0u) clip_at(flags >> 16u, box, radii);
}

#else

out vec4 o_color;

// How much of a point its clip leaves, 0 to 1. No box at all leaves everything.
float clip_coverage(vec4 box, vec4 radii, vec2 pt) {
    if (box == vec4(0.0)) return 1.0;
    vec2 lo = box.xy, hi = box.xy + box.zw;
    if (!(box.z > 0.0 && box.w > 0.0) || any(lessThan(pt, lo)) || any(greaterThan(pt, hi))) return 0.0;
    // What scrolls in the settings window fades out before the header and the lower edge, as `BloodcastFade` has it.
    bool page = u_view.w > 2.5 ? box.x + box.z <= u_view.x - 200.0 : u_view.w > 1.5 && box.x >= 200.0;
    float left = page ? clamp(min((pt.y - 36.0) / 18.0, (558.0 - pt.y) / 24.0), 0.0, 1.0) : 1.0;
    vec4 r = vec4(greaterThan(radii, vec4(0.01))) * radii;
    if (max(max(r.x, r.y), max(r.z, r.w)) <= 0.01) return left;
    vec2 q = max(lo - pt, pt - hi);
    float d = max(q.x, q.y);
    if (r.x > 0.0 && pt.x < lo.x + r.x && pt.y < lo.y + r.x) d = max(d, length(pt - (lo + r.x)) - r.x);
    if (r.y > 0.0 && pt.x > hi.x - r.y && pt.y < lo.y + r.y) d = max(d, length(pt - vec2(hi.x - r.y, lo.y + r.y)) - r.y);
    if (r.z > 0.0 && pt.x > hi.x - r.z && pt.y > hi.y - r.z) d = max(d, length(pt - (hi - r.z)) - r.z);
    if (r.w > 0.0 && pt.x < lo.x + r.w && pt.y > hi.y - r.w) d = max(d, length(pt - vec2(lo.x + r.w, hi.y - r.w)) - r.w);
    return left * clamp(0.5 - d / (2.0 * SOFT), 0.0, 1.0);
}

vec3 encode(vec3 c) {
    return mix(1.055 * pow(max(c, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055, c * 12.92, vec3(lessThanEqual(c, vec3(0.0031308))));
}

vec3 decode(vec3 c) {
    return mix(pow(max(c + 0.055, vec3(0.09545)) / 1.055, vec3(2.4)), c / 12.92, vec3(lessThanEqual(c, vec3(0.04045))));
}

// Half a step of noise, so that a soft ramp shows no bands in 8 bits.
float noise() { return (fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0; }

// What a part of a frame hands over. Blood mixes in linear light, but the settings window of a Mac is macOS's own, which
// mixes colours as they are stored. Here that window does so too, so that it can have the same colours.
vec4 mixes(vec4 c) { return u_view.w > 0.5 ? vec4(encode(c.rgb / max(c.a, 1e-5)) * c.a, c.a) : c; }

vec4 dithered(vec4 c) {
    vec3 slope = clamp(2.27488 * pow(max(c.rgb / max(c.a, 1e-6), vec3(0.0031308)), vec3(7.0 / 12.0)), vec3(1.0 / 12.92), vec3(1.0));
    return vec4(max(c.rgb + noise() * slope * c.a, vec3(0.0)), c.a);
}

// Continuous corners, which go over to true arcs where a shape is nearly a pill.
float rounded(vec2 p, vec2 box, float r, bool squircle) {
    float least = min(box.x, box.y), rad = min(r, least);
    vec2 q = abs(p) - (box - rad), qp = max(q, vec2(0.0));
    float outer = length(qp);
    if (squircle && rad > 1.5 && rad < least * 0.95 && qp.x > 0.0 && qp.y > 0.0) {
        float e = mix(2.7, 2.0, smoothstep(0.55, 0.95, rad / max(least, 1e-4)));
        vec2 n = qp / rad;
        outer = pow(pow(n.x, e) + pow(n.y, e), 1.0 / e) * rad;
    }
    return outer + min(max(q.x, q.y), 0.0) - rad;
}

float corner_radius(vec2 p, vec4 r) {
    vec2 pair = p.x > 0.0 ? r.yz : r.xw;
    return max(p.y > 0.0 ? pair.y : pair.x, 0.0);
}

float erf(float x) {
    float a = abs(x), t = 1.0 / (1.0 + 0.3275911 * a);
    return sign(x) * (1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-a * a));
}

// A box with round corners after a Gaussian blur.
float soft_box(vec2 p, vec2 box, float r, float sigma, bool sharp) {
    float s = max(sigma * 0.5, 0.5), k = 1.0 / (1.41421356 * s);
    vec2 qa = abs(p);
    if (sharp) {
        float gx = 0.5 * (erf((box.x - qa.x) * k) + erf((box.x + qa.x) * k));
        float gy = 0.5 * (erf((box.y - qa.y) * k) + erf((box.y + qa.y) * k));
        return clamp(gx * gy, 0.0, 1.0);
    }
    float rad = clamp(r, 0.0, min(box.x, box.y));
    vec2 q = qa - (box - rad);
    float d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - rad;
    float base = 0.5 * (1.0 - erf(d * k));
    float delta = 3.0 * s * s / (2.0 * max(rad, 1e-3));
    float arc = 0.6666667 * base + 0.3333333 * (0.5 * (1.0 - erf((d + delta) * k)));
    float w = q.x > 0.0 && q.y > 0.0 ? 1.0 : q.y > 0.0 ? clamp(0.5 + q.x * (0.5 / s), 0.0, 1.0) : q.x > 0.0 ? clamp(0.5 + q.y * (0.5 / s), 0.0, 1.0) : 0.0;
    return clamp(mix(base, arc, w), 0.0, 1.0);
}

float cross2(vec2 a, vec2 b) { return a.x * b.y - a.y * b.x; }

#endif

// --- Quads, and the shadows that glass casts

#if defined(QUAD) || defined(GLASS) || defined(GLASS_PLAIN) || defined(GLASS_SHADOW)
#ifdef VERTEX
layout(location = 0) in vec4 a_rect;
layout(location = 1) in vec4 a_clip;
layout(location = 2) in uvec2 a_kind;
layout(location = 3) in vec4 a_radii;
layout(location = 4) in vec4 a_border;
layout(location = 5) in vec4 a_fill;
layout(location = 6) in vec4 a_ink;
layout(location = 7) in vec4 a_shadow;
out vec2 v_pt;
flat out vec4 v_rect, v_clip, v_clip_radii, v_radii, v_border, v_fill, v_ink, v_shadow;
flat out uvec2 v_kind;
#ifdef GLASS_SHADOW
uniform vec4 u_cast; // the blur of the shadow
#endif
#ifndef QUAD
uniform vec4 u_run;
#endif

void main() {
    float pad = 1.5;
    v_rect = a_rect;
#ifdef QUAD
    if (a_kind.x == 0u && a_shadow.x > 0.01 && a_shadow.w > 0.001) pad = a_shadow.x * 2.4 + abs(a_shadow.y) + 2.0;
#endif
#ifdef GLASS_SHADOW
    pad = u_cast.x * 2.7 + 2.0;
#endif
#ifndef QUAD
    if (u_run.x > 0.0) v_rect.xz = u_run.yz;
#endif
    v_pt = v_rect.xy - pad + corner() * (v_rect.zw + 2.0 * pad);
    v_radii = a_radii; v_border = a_border; v_fill = a_fill; v_ink = a_ink; v_shadow = a_shadow; v_kind = a_kind;
    clip_of(a_kind.y, a_clip, v_clip, v_clip_radii);
    gl_Position = place(v_pt);
}
#else
in vec2 v_pt;
flat in vec4 v_rect, v_clip, v_clip_radii, v_radii, v_border, v_fill, v_ink, v_shadow;
flat in uvec2 v_kind;
#endif
#endif

#if defined(QUAD) && defined(FRAGMENT)
float shadow_radius(vec2 p, float sigma) {
    float s = max(sigma * 0.5, 0.5), x = smoothstep(-s, s, p.x);
    return mix(mix(v_radii.x, v_radii.y, x), mix(v_radii.w, v_radii.z, x), smoothstep(-s, s, p.y));
}

void main() {
    float clipped = clip_coverage(v_clip, v_clip_radii, v_pt);
    if (clipped <= 0.0005) discard;
    vec2 box = v_rect.zw * 0.5, p = v_pt - (v_rect.xy + box);
    if (v_kind.x == 4u) { // a glow
        float d2 = dot(p / max(box, vec2(1e-4)), p / max(box, vec2(1e-4)));
        if (d2 >= 1.0) discard;
        float sigma = v_shadow.x > 0.01 ? v_shadow.x : 0.45, k = 0.5 / (sigma * sigma), rest = exp(-k);
        o_color = mixes(dithered(v_fill * (clamp((exp(-k * d2) - rest) / max(1.0 - rest, 1e-5), 0.0, 1.0) * (1.0 - d2) * clipped)));
        return;
    }
    float most = max(max(v_radii.x, v_radii.y), max(v_radii.z, v_radii.w));
    float d = rounded(p, box, corner_radius(p, v_radii), (v_kind.y & 1u) != 0u);
    // Boxes without round corners cover whole pixels, or two that touch would show a seam.
    float cov = most <= 0.01 ? float(abs(p.x) <= box.x && abs(p.y) <= box.y) : clamp(0.5 - d / (2.0 * SOFT), 0.0, 1.0);
    if (v_kind.x == 5u) { // two colours
        if (cov <= 0.0005) discard;
        vec2 at = clamp((v_pt - v_rect.xy) / max(v_rect.zw, vec2(1.0)), 0.0, 1.0);
        float ring = v_border.x > 0.01 && v_shadow.y > 0.001 ? clamp(v_shadow.y * (cov - clamp(0.5 - (d + v_border.x) / (2.0 * SOFT), 0.0, 1.0)), 0.0, 1.0) : 0.0;
        o_color = mixes(dithered((vec4(ring) + mix(v_fill, v_ink, v_shadow.x > 0.5 ? at.y : at.x) * max(cov - ring, 0.0)) * clipped));
        return;
    }
    vec4 shade = vec4(0.0);
    if (v_shadow.x > 0.01 && v_shadow.w > 0.001) {
        vec2 sp = p - vec2(0.0, v_shadow.y);
        shade.a = soft_box(sp, box, shadow_radius(sp, v_shadow.x), v_shadow.x, most <= 0.01) * v_shadow.w;
    }
    vec4 line = v_border.x > 0.01 && v_ink.a > 0.001 ? v_ink * clamp(cov - clamp(0.5 - (d + v_border.x) / (2.0 * SOFT), 0.0, 1.0), 0.0, 1.0) : vec4(0.0);
    vec4 face = line + v_fill * max(cov - line.a, 0.0);
    vec4 c = (face + shade * (1.0 - clamp(face.a, 0.0, 1.0))) * clipped;
    if (c.a <= 0.0005) discard;
    o_color = mixes(shade.a > 0.0 && face.a < 1.0 ? dithered(c) : c);
}
#endif

// --- Strokes

#ifdef STROKE
#ifdef VERTEX
layout(location = 0) in vec4 a_ctrl;
layout(location = 1) in vec4 a_end;
layout(location = 2) in vec4 a_arc;
layout(location = 3) in vec4 a_ink;
layout(location = 4) in uvec4 a_info;
layout(location = 5) in vec4 a_last_ctrl; // the stroke before this one
layout(location = 6) in vec4 a_last_end;
layout(location = 7) in vec4 a_last_ink;
layout(location = 8) in uvec4 a_last_info;
out vec2 v_pt;
flat out vec4 v_ctrl, v_end, v_arc, v_ink, v_clip, v_clip_radii, v_last;
flat out float v_last_is;
flat out uvec4 v_info;

void main() {
    float pad = a_end.z + 2.0;
    vec2 lo, hi;
    if (a_info.w == 2u) {
        lo = a_ctrl.xy - (a_end.x + pad);
        hi = a_ctrl.xy + (a_end.x + pad);
    } else {
        lo = min(a_ctrl.xy, min(a_ctrl.zw, a_end.xy)) - pad;
        hi = max(a_ctrl.xy, max(a_ctrl.zw, a_end.xy)) + pad;
    }
    v_pt = mix(lo, hi, corner());
    v_ctrl = a_ctrl; v_end = a_end; v_arc = a_arc; v_ink = a_ink; v_info = a_info;
    // Straight lines and whole circles are known to the next stroke of the same drawing: see `before`.
    bool same = a_ink.a < 0.999 && a_last_ink == a_ink && a_last_info.xyz == a_info.xyz && a_last_end.z == a_end.z && a_arc.xy == vec2(0.0, 1.0);
    bool straight = distance(a_last_ctrl.zw, mix(a_last_ctrl.xy, a_last_end.xy, 0.5)) < 0.01, ring = abs(a_last_ctrl.w - a_last_ctrl.z) > 6.28;
    v_last = vec4(a_last_ctrl.xy, a_last_end.xy);
    v_last_is = !same ? 0.0 : a_last_info.w == 2u ? (ring ? 2.0 : 0.0) : straight ? 1.0 : 0.0;
    clip_at(a_info.x, v_clip, v_clip_radii);
    gl_Position = place(v_pt);
}
#else
in vec2 v_pt;
flat in vec4 v_ctrl, v_end, v_arc, v_ink, v_clip, v_clip_radii, v_last;
flat in float v_last_is;
flat in uvec4 v_info;

// How much the stroke before this one covers here. Where two of a drawing meet, ink that lets something through would
// show twice.
float before(float half_w, float soft) {
    if (v_last_is < 0.5) return 0.0;
    float d = abs(length(v_pt - v_last.xy) - v_last.z);
    if (v_last_is < 1.5) {
        vec2 along = v_last.zw - v_last.xy, at = v_pt - v_last.xy;
        d = length(at - along * clamp(dot(at, along) / max(dot(along, along), 1e-6), 0.0, 1.0));
    }
    return clamp((half_w + 0.5 * soft - d) / max(soft, 1e-4), 0.0, 1.0);
}

vec2 curve(float t) { return mix(mix(v_ctrl.xy, v_ctrl.zw, t), mix(v_ctrl.zw, v_end.xy, t), t); }

float nearest(vec2 p) {
    float t = 0.5;
    for (int i = 0; i < 5; i++) {
        vec2 along = 2.0 * mix(v_ctrl.zw - v_ctrl.xy, v_end.xy - v_ctrl.zw, t);
        t = clamp(t - dot(curve(t) - p, along) / (dot(along, along) + 1e-5), 0.0, 1.0);
    }
    return t;
}

float speed_sum(float x, float d2, float eps) {
    float r = sqrt(x * x + d2);
    return 0.5 * (x * r + (d2 > eps ? d2 * sign(x) * log(max((abs(x) + r) / sqrt(d2), 1.0)) : 0.0));
}

// Half the length of the curve up to t.
float length_to(vec2 a, vec2 b, float t) {
    float c2 = dot(a, a), a2 = dot(b, b);
    if (a2 <= 1e-4 * c2) return t * length(a + (0.5 * t) * b);
    float sa = sqrt(a2), u0 = dot(a, b) / sa, d2 = max(c2 - u0 * u0, 0.0), eps = 1e-10 * max(c2, a2);
    return max((speed_sum(u0 + sa * t, d2, eps) - speed_sum(u0, d2, eps)) / sa, 0.0);
}

float at_length(vec2 a, vec2 b, float total, float part) {
    if (part <= 0.0 || part >= 1.0 || total <= 1e-6) return part;
    float lo = 0.0, hi = 1.0, t = part;
    for (int i = 0; i < 6; i++) {
        float off = length_to(a, b, t) - part * total;
        if (abs(off) <= 1e-5 * total) return t;
        if (off < 0.0) lo = t; else hi = t;
        float speed = length(a + t * b), next = speed > 1e-5 ? t - off / speed : 0.5 * (lo + hi);
        t = next > lo && next < hi ? next : 0.5 * (lo + hi);
    }
    return t;
}

void main() {
    float half_w = v_end.z, len = v_end.w, soft = 0.75 / max(PX, 1.0);
    float clipped = clip_coverage(v_clip, v_clip_radii, v_pt);
    if (clipped <= 0.0005) discard;
    float s0 = v_arc.x, s1 = v_arc.y, feather = v_arc.z, period = v_arc.w;
    bool dashed = (v_info.z & 16u) != 0u && period > 0.01, is_arc = v_info.w == 2u;
    float a0 = v_ctrl.z, sweep = v_ctrl.w - a0, d, t;
    vec2 p = v_pt;
    if (is_arc) {
        vec2 v = p - v_ctrl.xy;
        d = abs(length(v) - v_end.x);
        float turn = dot(v, v) >= 1e-12 ? atan(v.y, v.x) - a0 : 0.0;
        turn = sweep >= 0.0 ? mod(turn, 6.2831853) : -mod(-turn, 6.2831853);
        t = sweep == 0.0 ? 0.0 : turn / sweep;
    } else {
        t = nearest(p);
        d = length(p - curve(t));
    }
    float raw = t, total = 0.0;
    vec2 a = v_ctrl.zw - v_ctrl.xy, b = v_ctrl.xy - 2.0 * v_ctrl.zw + v_end.xy;
    if (!is_arc && (s0 > 0.0 || s1 < 1.0 || feather > 0.01 || dashed) && dot(b, b) > 1e-4 * dot(a, a)) {
        total = length_to(a, b, 1.0);
        if (total > 1e-6 && t > 0.0 && t < 1.0) t = clamp(length_to(a, b, t) / total, 0.0, 1.0);
    }
    if ((v_info.z & 1u) != 0u) { // round ends
        vec2 e0, e1;
        if (is_arc) {
            e0 = v_ctrl.xy + v_end.x * vec2(cos(a0 + sweep * s0), sin(a0 + sweep * s0));
            e1 = v_ctrl.xy + v_end.x * vec2(cos(a0 + sweep * s1), sin(a0 + sweep * s1));
        } else {
            e0 = curve(total > 1e-6 ? at_length(a, b, total, s0) : s0);
            e1 = curve(total > 1e-6 ? at_length(a, b, total, s1) : s1);
        }
        float d0 = length(p - e0), d1 = length(p - e1), end = min(d0, d1);
        if (t < s0 || t > s1) {
            if (end > half_w + soft) discard;
            d = end;
            t = d0 <= d1 ? s0 : s1;
        } else d = min(d, end);
    } else {
        if (t < s0 || t > s1) discard;
        if (!is_arc) {
            vec2 whole = v_end.xy - v_ctrl.xy, first = dot(a, a) < 1e-8 ? whole : a, last = v_end.xy - v_ctrl.zw;
            if (dot(last, last) < 1e-8) last = whole;
            if (s0 <= 0.0 && raw <= 0.0 && dot(p - v_ctrl.xy, first) < 0.0) discard;
            if (s1 >= 1.0 && raw >= 1.0 && dot(p - v_end.xy, last) > 0.0) discard;
        }
    }
    float cov = clamp((half_w + 0.5 * soft - d) / max(soft, 1e-4), 0.0, 1.0) * clipped;
    if (cov <= 0.002) discard;
    if (feather > 0.01) {
        float fade = clamp((t - s0) * max(len * PX, 1e-3) / feather, 0.0, 1.0);
        cov *= fade * fade;
    } else {
        float had = v_ink.a * before(half_w, soft) * clipped;
        cov = max(cov - had / max(v_ink.a, 1e-4), 0.0) / (1.0 - had);
    }
    if (dashed && fract(t * len / period) > float(v_info.y) / 255.0) discard;
    vec4 c = v_ink * cov;
    if (c.a <= 0.0005) discard;
    o_color = mixes(feather > 0.01 ? dithered(c) : c);
}
#endif
#endif

// --- Triangles

#ifdef TRIANGLE
#ifdef VERTEX
layout(location = 0) in vec4 a_ab;
layout(location = 1) in vec2 a_c;
layout(location = 2) in vec4 a_ink_a;
layout(location = 3) in vec4 a_ink_b;
layout(location = 4) in vec4 a_ink_c;
layout(location = 5) in uvec4 a_info;
out vec2 v_pt;
flat out vec4 v_ab, v_ink_a, v_ink_b, v_ink_c, v_clip, v_clip_radii;
flat out vec2 v_c;
flat out uint v_flags;

void main() {
    v_pt = mix(min(a_ab.xy, min(a_ab.zw, a_c)) - 1.5, max(a_ab.xy, max(a_ab.zw, a_c)) + 1.5, corner());
    v_ab = a_ab; v_c = a_c; v_ink_a = a_ink_a; v_ink_b = a_ink_b; v_ink_c = a_ink_c; v_flags = a_info.y;
    clip_at(a_info.x, v_clip, v_clip_radii);
    gl_Position = place(v_pt);
}
#else
in vec2 v_pt;
flat in vec4 v_ab, v_ink_a, v_ink_b, v_ink_c, v_clip, v_clip_radii;
flat in vec2 v_c;
flat in uint v_flags;

// An edge that two triangles share belongs to one of them. One that ends the shape is smooth.
float edge(float d, vec2 e, float turn, bool shared) {
    if (!shared) return clamp(0.5 + d / (2.0 * SOFT), 0.0, 1.0);
    e *= turn;
    return d > 0.0 || (d == 0.0 && (e.y < 0.0 || (e.y == 0.0 && e.x > 0.0))) ? 1.0 : 0.0;
}

void main() {
    vec2 a = v_ab.xy, b = v_ab.zw, e0 = b - a, e1 = v_c - b, e2 = a - v_c;
    float area = cross2(e0, v_c - a), turn = area >= 0.0 ? 1.0 : -1.0;
    if (abs(area) < 1e-5) discard;
    float s0 = cross2(e0, v_pt - a), s1 = cross2(e1, v_pt - b), s2 = cross2(e2, v_pt - v_c);
    float cov = min(edge(turn * s0 / max(length(e0), 1e-5), e0, turn, (v_flags & 8u) != 0u),
        min(edge(turn * s1 / max(length(e1), 1e-5), e1, turn, (v_flags & 16u) != 0u), edge(turn * s2 / max(length(e2), 1e-5), e2, turn, (v_flags & 32u) != 0u)));
    cov *= clip_coverage(v_clip, v_clip_radii, v_pt);
    if (cov <= 0.0005) discard;
    vec3 w = max(vec3(s1, s2, s0) / area, vec3(0.0));
    w /= max(w.x + w.y + w.z, 1e-6);
    o_color = mixes(dithered((v_ink_a * w.x + v_ink_b * w.y + v_ink_c * w.z) * cov));
}
#endif
#endif

// --- Images, kept premultiplied

#ifdef IMAGE
#ifdef VERTEX
layout(location = 0) in vec4 a_rect;
layout(location = 1) in vec4 a_clip;
layout(location = 2) in vec4 a_uv;
layout(location = 3) in vec4 a_tint;
layout(location = 4) in uvec2 a_image;
out vec2 v_pt, v_uv;
flat out vec4 v_tint, v_clip, v_clip_radii;

void main() {
    v_pt = a_rect.xy + corner() * a_rect.zw;
    v_uv = mix(a_uv.xy, a_uv.zw, corner());
    v_tint = a_tint;
    clip_of(a_image.y, a_clip, v_clip, v_clip_radii);
    gl_Position = place(v_pt);
}
#else
in vec2 v_pt, v_uv;
flat in vec4 v_tint, v_clip, v_clip_radii;
uniform sampler2D u_image;

void main() {
    vec4 c = texture(u_image, v_uv) * v_tint * clip_coverage(v_clip, v_clip_radii, v_pt);
    if (c.a <= 0.0005) discard;
    o_color = mixes(c);
}
#endif
#endif

// --- Glyphs

#ifdef GLYPH
#ifdef VERTEX
layout(location = 0) in vec4 a_box;   // what is left of the run, in points
layout(location = 1) in vec4 a_place; // in pixels
layout(location = 2) in vec4 a_cell;  // in texels
layout(location = 3) in vec4 a_ink;
layout(location = 4) in uvec2 a_info; // the clip; where it lies in 1..2 (on light, on dark), colour in 4, the fade from 16 on
uniform sampler2D u_atlas;
out vec2 v_pt, v_uv;
flat out vec4 v_ink, v_clip, v_clip_radii;
flat out uint v_how;

void main() {
    // Between whole pixels the letter's edge reaches one further.
    vec2 grow = vec2(notEqual(fract(a_place), vec4(0.0)));
    vec2 lo = max(a_place.xy - grow, a_box.xy * PX), hi = min(a_place.xy + a_place.zw + grow, a_box.zw * PX);
    vec2 px = mix(lo, max(lo, hi), corner());
    v_pt = px / PX;
    v_uv = (a_cell.xy + (px - a_place.xy) / a_place.zw * a_cell.zw) / vec2(textureSize(u_atlas, 0));
    v_ink = a_ink;
    v_how = a_info.y;
    clip_at(a_info.x, v_clip, v_clip_radii);
    gl_Position = place(v_pt);
}
#else
in vec2 v_pt, v_uv;
flat in vec4 v_ink, v_clip, v_clip_radii;
flat in uint v_how;
uniform sampler2D u_atlas, u_pictures;

float light(float c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }
float linear(float c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }

// Coverage that blends in linear light to what blending as seen would give on this ground, or thin letters grow fat.
float seen(float cov, float ink, float ground) {
    float under = linear(ground), span = ink - under;
    return abs(span) < 0.02 ? cov : clamp((linear(mix(ground, light(ink), cov)) - under) / span, 0.0, 1.0);
}

void main() {
    float left = clip_coverage(v_clip, v_clip_radii, v_pt);
    float feather = float(v_how >> 16u) / 64.0;
    if (feather > 0.0) left *= clamp(min(v_pt.y - v_clip.y, v_clip.y + v_clip.w - v_pt.y) / feather, 0.0, 1.0);
    if (left <= 0.0005) discard;
    if ((v_how & 4u) != 0u) {
        o_color = mixes(texture(u_pictures, v_uv) * (v_ink.a * left));
        return;
    }
    float cov = texture(u_atlas, v_uv).r;
    if (cov <= 0.002) discard;
    float ink = clamp(dot(v_ink.rgb / max(v_ink.a, 1e-6), vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    uint ground = v_how & 3u;
    float on_light = ground == 2u ? 0.0 : seen(cov, ink, 0.94), on_dark = ground == 1u ? 0.0 : seen(cov, ink, 0.06);
    if (u_view.w < 0.5) cov = ground == 1u ? on_light : ground == 2u ? on_dark : mix(on_light, on_dark, smoothstep(0.35, 0.65, light(ink)));
    o_color = mixes(v_ink * (cov * left));
}
#endif
#endif

// --- Whole pictures: smaller, softer, and out to the window

#if defined(SMALLER) || defined(SOFTER) || defined(LAYER) || defined(WINDOW) || defined(FLOW)
#ifdef VERTEX
uniform vec4 u_to; // the part to draw, in the pixels of the target, whose size is in u_view
#if defined(WINDOW) || defined(FLOW)
uniform vec4 u_at;
#endif
out vec2 v_px;
void main() {
    v_px = u_to.xy + corner() * u_to.zw;
    gl_Position = place(v_px);
#if defined(WINDOW) || defined(FLOW)
    if (u_at.w > 0.0) gl_Position.y = -gl_Position.y; // a window's first row is its lowest
#endif
}
#else
in vec2 v_px;
#endif
#endif

#if defined(SMALLER) && defined(FRAGMENT)
uniform sampler2D u_from;
uniform vec4 u_part; // the source's size, and how much of it is filled
uniform vec4 u_at;   // where the target begins in the source, and pixels of the source per pixel
// Half as large. Four taps cover a square of four pixels each, so that nothing shimmers when what is behind moves.
void main() {
    vec2 at = u_at.xy + v_px * u_at.zw, by = 0.375 * u_at.zw, texel = 1.0 / u_part.xy, last = u_part.zw - 0.5;
    vec4 c = texture(u_from, min(at - by, last) * texel) + texture(u_from, min(at + vec2(by.x, -by.y), last) * texel)
        + texture(u_from, min(at + vec2(-by.x, by.y), last) * texel) + texture(u_from, min(at + by, last) * texel);
    o_color = c * 0.25;
}
#endif

#if defined(SOFTER) && defined(FRAGMENT)
uniform sampler2D u_from;
uniform vec4 u_part;
uniform vec4 u_blur; // the direction, and the width in pixels of the source
void main() {
    vec2 texel = 1.0 / u_part.xy, last = u_part.zw - 0.5;
    float k = 0.5 / (u_blur.z * u_blur.z), sum = 1.0;
    vec4 c = texture(u_from, v_px * texel);
    // Two pixels by one tap between them.
    for (float i = 1.0; i < u_blur.z * 3.0; i += 2.0) {
        float w0 = exp(-k * i * i), w1 = exp(-k * (i + 1.0) * (i + 1.0)), w = w0 + w1;
        vec2 by = u_blur.xy * (i + w1 / w);
        c += w * (texture(u_from, clamp(v_px + by, vec2(0.5), last) * texel) + texture(u_from, clamp(v_px - by, vec2(0.5), last) * texel));
        sum += 2.0 * w;
    }
    o_color = c / sum;
}
#endif

// --- Out to the window: round corners, the shadow, and colours as the screen wants them

#if defined(LAYER) && defined(FRAGMENT)
uniform sampler2D u_from;
uniform vec4 u_part; // `BloodcastLook.fade`: head, top, gone and whole, all in points. Nothing fades when that is 0
uniform vec4 u_edge; // its width and margin, and the panel's corners

// How far a point is inside a rounded box, negative outside. The upper corners have a radius of their own.
float within(vec2 pt, vec2 lo, vec2 hi, float above, float below) {
    vec2 middle = (lo + hi) * 0.5;
    float r = pt.y < middle.y ? above : below;
    vec2 d = abs(pt - middle) - (hi - lo) * 0.5 + r;
    return r - length(max(d, vec2(0.0))) - min(max(d.x, d.y), 0.0);
}

// Whole inside the margin and gone at the edge, as `sync_fade` does it on a Mac.
float shown(vec2 pt) {
    float head = u_part.x, top = u_part.y, gone = u_part.z, whole = u_part.w, wide = abs(u_edge.x), margin = u_edge.y, r = u_edge.z;
    // Less than nothing counts from the right.
    if (u_edge.x < 0.0) pt.x = u_view.x / PX - pt.x;
    if (whole <= 0.0 || pt.y <= head || pt.x >= wide) return 1.0;
    float high = u_view.y / PX, at_top = clamp(top / 28.0, 0.0, 1.0), more = max(whole - gone - margin, 0.0);
    float in_by = within(pt, vec2(0.0, head), vec2(wide, high - gone), r * at_top, r);
    float out_by = -within(pt, vec2(margin, head + top), vec2(wide - margin, high - whole), (r - margin + top) * at_top, r - margin + more);
    return in_by <= 0.0 ? 0.0 : out_by <= 0.0 ? 1.0 : smoothstep(0.0, 1.0, in_by / (in_by + out_by));
}
// Lays one of Blood's layers over the rest. Within a layer its colours mix in linear light, but macOS puts a layer on
// others as it is stored, and faint colours come out much brighter that way. What `draw` asks for counts on that. A
// colour that is more than its alpha has room for then goes through the screen's curve too, which lifts it once more.
void main() {
    vec4 c = texelFetch(u_from, ivec2(v_px), 0);
    if (u_view.w < 0.5) {
        c.rgb = encode(c.rgb);
        c.rgb *= pow(max(c.rgb / max(c.a, 1e-4), 1.0), vec3(0.18));
    }
    o_color = c * shown(v_px / PX);
}
#endif

#if (defined(WINDOW) || defined(FLOW)) && defined(FRAGMENT)
// `soft_box` shows its seams around the corners once a shadow is as wide as that of a window. This one adds up slices of the
// box, each as wide as the corners leave it there.
float soft_window(vec2 p, vec2 box, float r, float s) {
    float lo = clamp(-3.0 * s, p.y - box.y, p.y + box.y), hi = clamp(3.0 * s, p.y - box.y, p.y + box.y), by = (hi - lo) / 12.0, k = 1.0 / (1.41421356 * s), sum = 0.0;
    for (int i = 0; i < 12; i++) {
        float y = lo + (float(i) + 0.5) * by, in_corner = min(box.y - r - abs(p.y - y), 0.0), half_w = box.x - r + sqrt(max(r * r - in_corner * in_corner, 0.0));
        sum += 0.5 * (erf((p.x + half_w) * k) - erf((p.x - half_w) * k)) * exp(-0.5 * y * y / (s * s));
    }
    return clamp(sum * by * 0.39894228 / s, 0.0, 1.0);
}
uniform sampler2D u_from, u_behind;
uniform vec4 u_part;  // the frame's size and its margin in pixels, the corners in points
uniform vec4 u_shade; // the shadow's blur and strength, the dark line around, and how far down the shadow lies

// The shadow around a box, `d` points from its edge.
float shadow_at(vec2 p, vec2 box, float d) {
    float shade = soft_window(p - vec2(0.0, u_shade.w), box, max(u_part.w, 0.0), u_shade.x * 0.5) * u_shade.y;
    shade = 1.0 - (1.0 - shade) * (1.0 - u_shade.z * clamp(1.5 - d * max(PX, 1.0), 0.0, 1.0));
    // It is gone before the surface ends.
    vec2 edge = min(v_px, u_view.xy - v_px) / (0.35 * u_part.z);
    shade *= clamp(edge.x, 0.0, 1.0) * clamp(edge.y, 0.0, 1.0);
    return max(shade + noise(), 0.0);
}

#ifdef FLOW
uniform sampler2D u_near, u_far; // the glass as the window has it, and as the other one does
uniform vec4 u_at;     // how much of all shows, in z
uniform vec4 u_edge;   // where the glass is, in pixels of the frame
uniform vec4 u_optics; // how far the sidebar and the page are from their places
uniform vec4 u_wide;   // how much of those two shows, where the page begins, and how much the glass is the other window's

// What the last frame has more than its glass, between two columns of it.
vec4 on_glass(vec2 px, float from, float to) {
    if (px.x < from || px.x >= to || px.y < 0.0 || px.y >= u_part.y) return vec4(0.0);
    return texture(u_from, px / u_part.xy) - texture(u_behind, px / u_part.xy);
}

void main() {
    vec2 px = v_px - u_part.z, box = u_edge.zw * 0.5 / PX, p = (px - u_edge.xy) / PX - box;
    float d = rounded(p, box, u_part.w, false), cov = clamp(0.5 - d / (2.0 * SOFT), 0.0, 1.0);
    vec4 c = vec4(0.0);
    if (cov > 0.0) {
        vec2 at = clamp(px, u_edge.xy + 0.5, u_edge.xy + u_edge.zw - 0.5) + u_part.z;
        c = u_wide.w <= 0.0 ? texture(u_near, at / u_view.xy) : u_wide.w >= 1.0 ? texture(u_far, at / u_view.xy) : mix(texture(u_near, at / u_view.xy), texture(u_far, at / u_view.xy), u_wide.w);
        c += u_wide.x * on_glass(px - u_optics.xy, 0.0, u_wide.z) + u_wide.y * on_glass(px - u_optics.zw, u_wide.z, u_part.x);
        c = clamp(c, 0.0, 1.0);
    }
    float shade = cov < 1.0 ? shadow_at(p, box, d) : 0.0;
    o_color = (c * cov + vec4(0.0, 0.0, 0.0, shade * (1.0 - cov))) * u_at.z;
}
#else
uniform vec4 u_at;    // where the frame lies in the picture behind it, and pixels of that per pixel; 0 without one
uniform sampler2D u_near; // the last frame of another look
uniform vec4 u_wide;  // how much is left of that, and the panel's edge color in sRGB
void main() {
    vec2 px = v_px - u_part.z, box = u_part.xy * 0.5 / PX, p = px / PX - box;
    bool square = u_part.w < 0.0;
    float d = square ? max(abs(p.x) - box.x, abs(p.y) - box.y) : rounded(p, box, u_part.w, false);
    float cov = clamp(0.5 - d / (2.0 * SOFT), 0.0, 1.0);
    vec4 c = vec4(0.0);
    if (cov > 0.0) {
        ivec2 at = clamp(ivec2(px), ivec2(0), ivec2(u_part.xy) - 1);
        c = texelFetch(u_from, at, 0);
        if (u_wide.x > 0.0) c = mix(c, texelFetch(u_near, at, 0), u_wide.x);
        if (u_part.w > 0.0) {
            float inside = clamp(0.5 - (d + 1.0) / (2.0 * SOFT), 0.0, 1.0);
            c.rgb = mix(c.rgb, u_wide.yzw * c.a, clamp((cov - inside) / cov, 0.0, 1.0));
        }
    }
    float shade = 0.0;
    if (cov < 1.0 && u_part.z > 0.0) {
        shade = shadow_at(p, box, d);
    }
    o_color = c * cov + vec4(0.0, 0.0, 0.0, shade * (1.0 - cov));
    if (u_at.z > 0.0) o_color = vec4(o_color.rgb + texture(u_behind, (u_at.xy + px * u_at.z) / vec2(textureSize(u_behind, 0))).rgb * (1.0 - o_color.a), 1.0);
}
#endif
#endif

// --- Glass

#if (defined(GLASS) || defined(GLASS_PLAIN) || defined(GLASS_SHADOW)) && defined(FRAGMENT)
uniform vec4 u_optics[5]; // `Optics` in glass.h
#define BLACK     u_optics[0].x
#define WHITE     u_optics[0].y
#define CHROMA    u_optics[0].z
#define FILL      u_optics[0].w
#define CEILING   u_optics[1].xy
#define HAZE      u_optics[1].w
#define BEVEL     u_optics[2].x
#define BEND      u_optics[2].y
#define SPILL     u_optics[2].z
#define LINE      u_optics[2].w
#define GLOW      u_optics[3].x
#define SIDE      u_optics[3].y
#define CAST_BLUR u_optics[3].z
#define CAST      u_optics[3].w
#define FACE      u_optics[4]

// The way out to the nearest edge. It turns at once along the diagonals, but nothing bends or shines that deep.
vec2 outward(vec2 p, vec2 box, float r) {
    vec2 q = abs(p) - (box - r), n = q.x > 0.0 && q.y > 0.0 ? normalize(q) : q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    return vec2(p.x < 0.0 ? -n.x : n.x, p.y < 0.0 ? -n.y : n.y);
}

uniform vec4 u_run;       // how many pieces run together to this glass, or 0, and from where they go how far
uniform vec4 u_pieces[8]; // `Run` in gpu.c

// How far it is to the edge, and the way out to that.
float edge(vec2 p, vec2 box, float r, out vec2 n) {
    n = outward(p, box, r);
    float d = rounded(p, box, r, false);
    if (u_run.x < 1.5) return d;
    for (int i = 0; i < int(u_run.x); i++) {
        vec4 piece = u_pieces[i];
        vec2 one = vec2((piece.y - piece.x) * 0.5, box.y), at = vec2(v_pt.x - piece.x - one.x, p.y), out_of = outward(at, one, r);
        float next = rounded(at, one, r, false);
        if (i == 0) { d = next; n = out_of; continue; }
        // Between two of them the edge is drawn in, and turns from the one into the other.
        float near = piece.z > 0.0 ? max(1.0 - abs(next - d) / piece.z, 0.0) : 0.0;
        n = next < d ? mix(out_of, n, near * 0.5) : mix(n, out_of, near * 0.5);
        d = min(next, d) - near * near * piece.z * 0.25;
    }
    // None of it is higher than one of them.
    float flat_edge = abs(p.y) - box.y;
    if (flat_edge > d) { d = flat_edge; n = vec2(0.0, sign(p.y)); }
    // In the very middle of where two meet there is no way out, and so no light and nothing to bend.
    n /= max(length(n), 0.35);
    return d;
}
#endif

#if defined(GLASS_SHADOW) && defined(FRAGMENT)
// Only around the glass, as what lies under it would show through.
void main() {
    vec2 box = v_rect.zw * 0.5, p = v_pt - (v_rect.xy + box);
    vec2 n;
    float r = min(corner_radius(p, v_radii), min(box.x, box.y)), d = edge(p, box, r, n);
    float cov = clamp(0.5 - d / (2.0 * SOFT), 0.0, 1.0);
    float shade = soft_box(p - vec2(0.0, (BEND > 0.0 ? 0.5 : 0.25) * CAST_BLUR), box, r, CAST_BLUR, false) * CAST;
    // An edge that faces sideways gets no light, but a dark line around it.
    float side = pow(abs(n.x), 5.0), line = clamp(0.5 - (abs(d - 0.5) - 0.5) / (2.0 * SOFT), 0.0, 1.0);
    if (SIDE < 0.0) side = mix(0.68, 1.0, side);
    if (BEND > 0.0) shade *= mix(0.2, 1.0, clamp((2.0 * min(box.x, box.y) - 64.0) / 40.0, 0.0, 1.0));
    // In light it is there above and below as well, and lies on the shadow, which is fainter under small glass.
    if (FILL > 0.0) shade += (1.0 - shade) * SIDE * mix(0.31, 1.0, side) * line;
    shade = max(shade, abs(SIDE) * side * line);
    o_color = vec4(0.0, 0.0, 0.0, max(shade + noise(), 0.0) * (1.0 - cov) * clamp(v_border.w, 0.0, 1.0) * clip_coverage(v_clip, v_clip_radii, v_pt));
}
#endif

#if (defined(GLASS) || defined(GLASS_PLAIN)) && defined(FRAGMENT)
uniform float u_panel; // 1 for the window itself: its corners are cut at the very end.

#ifdef GLASS
uniform sampler2D u_sharp, u_soft;
uniform vec4 u_at;   // where the frame's points lie in what is behind: an offset and a scale
uniform vec4 u_part; // the size of the sharp picture, and pixels of the soft one per pixel of it; 0 without one
uniform sampler2D u_near;
uniform vec4 u_wide; // where the frame begins in that, in points, and its pixels per point; 0 without it

// A small picture drawn large again without its squares showing: a cubic B-spline out of four taps.
vec4 smoothly(sampler2D from, vec2 at) {
    vec2 size = vec2(textureSize(from, 0)), i = floor(at - 0.5) + 0.5, f = at - i;
    vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = 2.0 / 3.0 - f * f * (1.0 - 0.5 * f), w3 = f * f * f / 6.0, w2 = 1.0 - w0 - w1 - w3;
    vec2 a = w0 + w1, b = w2 + w3, lo = (i - 1.0 + w1 / a) / size, hi = (i + 1.0 + w3 / b) / size;
    return (texture(from, lo) * a.x + texture(from, vec2(hi.x, lo.y)) * b.x) * a.y + (texture(from, vec2(lo.x, hi.y)) * a.x + texture(from, hi) * b.x) * b.y;
}

vec2 pixel(vec2 pt) { return clamp(u_at.xy + pt * u_at.zw, vec2(0.5), u_part.xy - 0.5); }
vec3 as_seen(vec4 c) { return c.rgb / max(c.a, 1e-4); }
vec3 around(sampler2D from, vec2 pt, float by) { return as_seen(smoothly(from, max(u_wide.x + pt, 0.0) * by)); }
const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
#endif

void main() {
    vec2 box = v_rect.zw * 0.5, p = v_pt - (v_rect.xy + box);
    vec2 n;
    float least = min(box.x, box.y), r = min(corner_radius(p, v_radii), least), d = edge(p, box, r, n);
    float cov = (u_panel > 0.0 ? 1.0 : clamp(0.5 - d / (2.0 * SOFT), 0.0, 1.0) * clip_coverage(v_clip, v_clip_radii, v_pt)) * clamp(v_border.w, 0.0, 1.0);
    if (cov <= 0.0005) discard;
    float deep = max(-d, 0.0), high = 2.0 * least, bevel = BEVEL < 0.0 ? min(-BEVEL, least) : min(BEVEL * high, 20.0);
    vec3 c = FACE.rgb;
    float solid = FACE.a;
#ifdef GLASS
    if (SPILL >= 0.0) {
        // The edge is a dome a quarter of the height wide: at the very rim it shows what lies half the height further in.
        float in_by = deep, far = min(BEND * high, 60.0);
        vec2 way = n;
        if (BEVEL < 0.0) {
            // This one is wider than the corners are round. Further in they get rounder, or there would be a crease.
            float wide = max(r, bevel);
            in_by = mix(deep, max(-rounded(p, box, wide, false), 0.0), smoothstep(0.0, max(r, 1.0), deep));
            way = outward(p, box, wide);
            far = BEND * bevel / -BEVEL;
        }
        float t = clamp(1.0 - in_by / max(bevel, 1e-3), 0.0, 1.0);
        vec2 from = v_pt - way * far * (1.0 - sqrt(max(1.0 - t * t, 0.0)));
        // A lens shows more than what is under it, the further from its middle line, and at its rim the colours part. A round
        // one does so less, and one that is no higher than a knob not yet.
        vec2 part = vec2(0.0);
        if (BEND < 0.0) {
            vec2 off = p - vec2(clamp(p.x, min(box.y - box.x, 0.0), max(box.x - box.y, 0.0)), 0.0);
            vec2 more = off * -BEND * mix(0.35, 1.0, clamp((box.x / box.y - 1.0) / 0.55, 0.0, 1.0)) * clamp((high - 16.0) / 10.0, 0.0, 1.0);
            part = more * 0.11 * t;
            from = v_pt + more;
        }
        vec4 under = texture(u_sharp, pixel(from) / u_part.xy);
        c = as_seen(under);
        solid = under.a;
        if (BEND < 0.0) {
            c = vec3(as_seen(texture(u_sharp, pixel(from - part) / u_part.xy)).r, c.g, as_seen(texture(u_sharp, pixel(from + part) / u_part.xy)).b);
            c *= 1.0 - HAZE * (1.0 - t);
        }
        if (u_part.z > 0.0) {
            // Half of it stays sharp on small glass. Words behind are held down to their surroundings either way.
            vec3 soft = as_seen(smoothly(u_soft, pixel(from) * u_part.z));
            c = mix(c, soft, mix(HAZE, 1.0, clamp((high - 64.0) / 96.0, 0.0, 1.0)));
            if (SPILL > 0.0 && HAZE < 1.0) c = mix(c, FILL > 0.0 ? max(c, soft) : min(c, soft), 0.9);
            // Light from all around gets into it, also from beside the window, and further into large glass.
            if (u_wide.y > 0.0) c = mix(c, around(u_near, v_pt, u_wide.y), mix(0.45, 0.60, clamp((high - 64.0) / 40.0, 0.0, 1.0)));
            // The outermost point catches the colours just outside.
            if (SPILL > 0.0 && deep < 1.0 && u_panel == 0.0) {
                vec2 out_there = v_pt + n * 16.0 * (1.0 - deep);
                c = mix(c, u_wide.y > 0.0 ? around(u_near, out_there, u_wide.y) : as_seen(smoothly(u_soft, pixel(out_there) * u_part.z)), SPILL * (1.0 - deep));
            }
        }
        float l = dot(c, LUMA), top = mix(CEILING.x, CEILING.y, clamp((high - 64.0) / 40.0, 0.0, 1.0));
        float straight = BLACK + (WHITE - BLACK) * l, now = BLACK + (WHITE - BLACK) * l * mix(1.0, top, l);
        c = clamp((straight + (c - l) * CHROMA) * now / max(straight, 1e-3), 0.0, max(WHITE, 1.0));
        c = mix(c, vec3(1.0), FILL);
        // Light glass is a little darker along its edge, but not at the bottom.
        if (FILL > 0.0) c -= 0.02 * (1.0 - smoothstep(5.0, 18.0, deep)) * (1.0 - 0.6 * n.y * n.y);
    }
#endif
    // The tint, then the light on it. That of the window may thin out towards the bottom, slowly at both ends.
    float tint = v_fill.a;
    if (u_panel > 0.0 && v_ink.x > 0.0) tint = mix(tint, v_ink.y, smoothstep(0.0, v_ink.x, v_pt.y - v_rect.y - v_rect.w + v_ink.x));
    c = mix(c, encode(v_fill.rgb / max(v_fill.a, 1e-4)), tint);
    solid = mix(solid, 1.0, tint);
    float up = n.y * n.y, line = clamp(0.5 - (abs(deep - 0.5) - 0.5) / (2.0 * SOFT), 0.0, 1.0);
    float light = LINE * line * (SPILL < 0.0 ? 1.0 : up * up * up * up) + GLOW * mix(1.0, 0.65, clamp((high - 64.0) / 40.0, 0.0, 1.0)) * up * up * up * exp(-deep / (1.7 + 0.09 * bevel));
    if (BEND < 0.0 && SPILL >= 0.0) {
        // A lens has a dark line around it, stronger at its ends and on dark ground, and two points further in a lit one.
        float in_by = max(deep - 2.5, 0.0), lit = clamp(0.5 + (deep - 2.0) / (2.0 * SOFT), 0.0, 1.0) * mix(exp(-in_by / 3.0), exp(-in_by / 0.6), 0.75);
        light = GLOW * up * up * lit - LINE * (1.0 - 0.66 * dot(c, vec3(0.2126, 0.7152, 0.0722))) * mix(1.0, 1.5, pow(abs(n.x), 5.0)) * line;
    }
    // A window has a fine line all around. It is brighter where the shade is gone, `GLOW` times.
    if (u_panel > 0.0 && SPILL >= 0.0) light = LINE * mix(1.0, GLOW, smoothstep(0.5, 1.0, n.y)) * exp(-2.0 * max(deep - 0.75, 0.0));
    light = clamp(light * v_border.x + v_shadow.x, -1.0, 1.0);
    vec4 glass = mix(vec4(clamp(c + noise(), 0.0, 1.0) * solid, solid), vec4(vec3(step(0.0, light)), 1.0), abs(light));
#ifdef GLASS
    // Laid over a copy of what is there, and not blended, as what is there may let the desktop through.
    o_color = cov < 1.0 ? mix(texture(u_sharp, (u_at.xy + v_pt * u_at.zw) / u_part.xy), glass, cov) : glass;
#else
    o_color = glass * cov;
#endif
}
#endif
