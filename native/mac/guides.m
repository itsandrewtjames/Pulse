// The guides: lines over what is drawn, for whoever works on Bloodcast. What stands in one line is joined by a quiet line. What
// only nearly does is loud and says by how many points. Only `scripts/guides.sh` builds this file. It is in no download.
//
// It measures what is drawn and not what was meant: letters by their font, pictures by their pixels. The search hands over every
// finished frame, see guides.blood, and the windows of AppKit are read view by view.
#import "shared.h"
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#include "guides.inc"

// The frame that the search showed last, and what AppKit shows.
static Guides g_search, g_window;
static CGFloat g_scale = 2;

// Pictures by their number: what can be seen of each, in parts of its size, and its name.
static NSMutableDictionary<NSNumber *, NSArray *> *g_pictures;

static CGRect ink_of(const uint8_t *px, size_t wide, size_t tall, size_t row, uint8_t least) {
    size_t l = wide, t = tall, r = 0, b = 0;
    for (size_t y = 0; y < tall; y++) for (size_t x = 0; x < wide; x++) {
        if (px[y * row + x * 4 + 3] < least) continue;
        if (x < l) l = x;
        if (x >= r) r = x + 1;
        if (y < t) t = y;
        b = y + 1;
    }
    return r > l ? CGRectMake((CGFloat)l / wide, (CGFloat)t / tall, (CGFloat)(r - l) / wide, (CGFloat)(b - t) / tall) : CGRectNull;
}

void bloodcast_guide_picture(uint64_t image, uint64_t wide, uint64_t tall, uint64_t least, const uint8_t *name, size_t len, const uint8_t *px, size_t size) {
    if (!g_pictures) g_pictures = [NSMutableDictionary dictionary];
    if (!wide || !tall || size < wide * tall * 4) return;
    g_pictures[@(image)] = @[[NSValue valueWithRect:ink_of(px, wide, tall, wide * 4, (uint8_t)least)], bloodcast_text_of(name, len).lastPathComponent ?: @""];
}

// MARK: Letters

static NSFont *font_for(int face, CGFloat pt) {
    static NSCache *kept;
    if (!kept) kept = [NSCache new];
    NSNumber *key = @(face * 100000 + (int)(pt * 64));
    NSFont *f = [kept objectForKey:key];
    if (!f) {
        const CGFloat weight = (const CGFloat[]){ NSFontWeightRegular, NSFontWeightMedium, NSFontWeightSemibold, NSFontWeightBold }[face & 3];
        f = face >= 16 ? bloodcast_font(pt, face - 16) : face == 4 || face == 6 ? [NSFont monospacedSystemFontOfSize:pt weight:NSFontWeightRegular] : [NSFont systemFontOfSize:pt weight:face == 5 ? NSFontWeightLight : weight];
        [kept setObject:f forKey:key];
    }
    return f;
}

// How far an upright letter stands from where it begins. Every letter has another distance, and nobody would line up words by that
// of their first one, so this one counts for all.
static CGFloat bearing_of(NSFont *f) {
    UniChar h = 'H';
    CGGlyph glyph;
    CTFontRef font = (__bridge CTFontRef)f;
    if (!CTFontGetGlyphsForCharacters(font, &h, &glyph, 1)) return 0;
    return CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &glyph, NULL, 1).origin.x;
}

// `align` is 0 for left, 1 for the middle and 2 for right. `base` is NAN where the middle of the box decides.
static void letters_in(Thing *t, NSString *text, NSFont *f, CGRect box, int align, CGFloat base, bool lines) {
    const CGFloat side = bearing_of(f), up = f.ascender, down = -f.descender, cap = f.capHeight;
    t->kind = THING_TEXT;
    t->x = (float)box.origin.x, t->y = (float)box.origin.y, t->w = (float)box.size.width, t->h = (float)box.size.height;
    snprintf(t->text, sizeof t->text, "%s", [text substringToIndex:[text rangeOfComposedCharacterSequencesForRange:NSMakeRange(0, MIN(text.length, 18u))].length].UTF8String ?: "");
    for (char *c = t->text; *c; c++) if (*c == '\n' || *c == '\t') *c = ' ';
    NSAttributedString *said = [[NSAttributedString alloc] initWithString:text attributes:@{NSFontAttributeName: f}];
    CGRect ink = CGRectNull;
    CGFloat from = 1e9, to = -1e9;
    if (lines) {
        CTFramesetterRef fs = CTFramesetterCreateWithAttributedString((__bridge CFAttributedStringRef)said);
        CGPathRef path = CGPathCreateWithRect(CGRectMake(0, 0, box.size.width, box.size.height + up), NULL);
        CTFrameRef frame = CTFramesetterCreateFrame(fs, CFRangeMake(0, 0), path, NULL);
        NSArray *all = (__bridge NSArray *)CTFrameGetLines(frame);
        t->lines = all.count > 1;
        for (id one in all) {
            CTLineRef l = (__bridge CTLineRef)one;
            const CGFloat w = CTLineGetTypographicBounds(l, NULL, NULL, NULL) - CTLineGetTrailingWhitespaceWidth(l);
            const CGFloat x = box.origin.x + (align == 1 ? (box.size.width - w) / 2 : align == 2 ? box.size.width - w : 0);
            from = MIN(from, x), to = MAX(to, x + w);
        }
        t->base = (float)(box.origin.y + up);
        ink = CGRectMake(from + side, box.origin.y + up - cap, to - from - 2 * side, MAX(cap, box.size.height - up - down + cap));
        CFRelease(frame);
        CGPathRelease(path);
        CFRelease(fs);
    } else {
        CTLineRef l = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)said);
        const CGFloat w = MIN(CTLineGetTypographicBounds(l, NULL, NULL, NULL), MAX(box.size.width, 1));
        from = box.origin.x + (align == 1 ? (box.size.width - w) / 2 : align == 2 ? box.size.width - w : 0), to = from + w;
        if (isnan(base)) base = box.origin.y + (box.size.height + up - down) / 2;
        base = round(base * g_scale) / g_scale;
        CGRect in = CTLineGetBoundsWithOptions(l, kCTLineBoundsUseGlyphPathBounds);
        // Emoji have no outline.
        if (!(in.size.width > 0)) in = CGRectMake(side, 0, w - 2 * side, cap);
        ink = CGRectMake(from + in.origin.x, base - CGRectGetMaxY(in), MIN(in.size.width, w), in.size.height);
        t->base = (float)base;
        CFRelease(l);
    }
    t->start = (float)(from + side), t->end = (float)(to - side), t->side = (float)side;
    t->middle = (float)(t->base - cap / 2);
    t->l = (float)ink.origin.x, t->t = (float)ink.origin.y, t->r = (float)CGRectGetMaxX(ink), t->b = (float)CGRectGetMaxY(ink);
}

static void box_in(Thing *t, int kind, CGRect box, CGRect ink, CGFloat radius) {
    t->kind = kind;
    t->x = (float)box.origin.x, t->y = (float)box.origin.y, t->w = (float)box.size.width, t->h = (float)box.size.height;
    t->l = t->start = (float)CGRectGetMinX(ink), t->r = t->end = (float)CGRectGetMaxX(ink);
    t->t = (float)CGRectGetMinY(ink), t->b = (float)CGRectGetMaxY(ink);
    t->middle = (t->t + t->b) / 2;
    t->base = NAN;
    t->radius = (float)radius;
}

// Whether it stands in the middle of what is around it.
static bool in_middle(const Guides *g, const Thing *t) {
    float l = t->start, r = t->end;
    for (int i = t->room, first = 1; i >= 0; i = g->rooms[i].parent, first = 0) {
        const Room *in = &g->rooms[i];
        if (in->w <= r - l + 2) continue;
        const float left = l - in->x, right = in->x + in->w - r;
        const bool middle = fabsf(left - right) < 1.2f && left > 1;
        // A picture stands in its own square and words in their own box, and that somewhere.
        if (middle && first && t->kind != THING_BOX) { l = in->x, r = in->x + in->w; continue; }
        return middle && r - l < in->w * 0.85f;
    }
    return false;
}

// MARK: The search

// The room that something was drawn for has its size. `rect` is where that is.
static int room_for(const Guides *g, const bool *button, CGRect rect, bool tall_differs) {
    int best = -1, around = -1;
    float least = 1e9f;
    const float x = (float)CGRectGetMidX(rect), y = (float)CGRectGetMidY(rect);
    for (int i = 0; i < g->room_count; i++) {
        const Room *r = &g->rooms[i];
        if (r->w <= 0 || button[i]) continue;
        if (fabsf(r->x - (float)rect.origin.x) < 0.6f && fabsf(r->w - (float)rect.size.width) < 0.6f && fabsf(r->y + r->h / 2 - y) < 0.6f && (tall_differs || fabsf(r->h - (float)rect.size.height) < 0.6f)) best = i;
        if (x < r->x || x > r->x + r->w || y < r->y || y > r->y + r->h || r->w * r->h > least) continue;
        least = r->w * r->h;
        around = i;
    }
    return best >= 0 ? best : around;
}

static void finish_thing(Guides *g, Thing t, const CGRect *clips) {
    // Nothing at all means no clip.
    if (t.room >= 0 && !CGRectIsEmpty(clips[t.room])) {
        const CGRect in = CGRectIntersection(CGRectMake(t.l, t.t, t.r - t.l, t.b - t.t), clips[t.room]);
        if (CGRectIsNull(in) || in.size.height < (t.b - t.t) * 0.6 || in.size.width < (t.r - t.l) * 0.6) return;
    }
    t.centered = t.centered || in_middle(g, &t);
    guides_name(g, &t);
    g->things[g->count++] = t;
}

static void show_live(void);
static const char *const k_glass[] = { "skin", "update", "hints", "say", "filter", NULL };

// `rects` has eight numbers for each room: its box, and what of the window it can be seen in. `names` has a line for each, with a
// `!` before the name of a button. The rest is what Blood hands to its shell, already turned round, see native/turn.inc.
void bloodcast_guide_frame(uint64_t window, float width, const float *rects, size_t numbers, const uint32_t *parents, size_t rooms, const uint8_t *names, size_t names_len, const uint8_t *text, size_t text_len,
        const uint8_t *quads, size_t quad_count, const uint8_t *runs, size_t run_count, const uint8_t *images, size_t image_count) {
    if (window != 0 || numbers < rooms * 8) return;
    @autoreleasepool {
        Guides *g = &g_search;
        guides_free(g);
        g->rooms = calloc(rooms + 1, sizeof *g->rooms);
        g->room_count = (int)rooms;
        g->things = calloc(quad_count + run_count + image_count + rooms + 1, sizeof *g->things);
        bool *button = calloc(rooms + 1, sizeof *button);
        CGRect *clips = calloc(rooms + 1, sizeof *clips);
        NSArray<NSString *> *called = [bloodcast_text_of(names, names_len) componentsSeparatedByString:@"\n"];
        for (size_t i = 0; i < rooms; i++) {
            const float *f = rects + i * 8;
            Room *r = &g->rooms[i];
            *r = (Room){ width > 0 ? width - f[0] - f[2] : f[0], f[1], f[2], f[3], parents[i] < i ? (int)parents[i] : -1, "" };
            clips[i] = CGRectMake(width > 0 ? width - f[4] - f[6] : f[4], f[5], f[6], f[7]);
            NSString *name = i < called.count ? called[i] : @"";
            button[i] = [name hasPrefix:@"!"];
            snprintf(r->name, sizeof r->name, "%s", (button[i] ? [name substringFromIndex:1] : name).UTF8String);
        }
        for (size_t i = 0; i < quad_count; i++) {
            const uint8_t *p = quads + i * 80;
            float f[4];
            uint32_t kind;
            _Float16 radii[4], border[4], fill[4], ink[4];
            memcpy(f, p, 16), memcpy(&kind, p + 32, 4), memcpy(radii, p + 40, 8), memcpy(border, p + 48, 8), memcpy(fill, p + 56, 8), memcpy(ink, p + 64, 8);
            const CGRect box = CGRectMake(f[0], f[1], f[2], f[3]);
            if (!(f[2] > 0 && f[3] > 0) || (kind == 0 && fill[3] < 0.002 && !(border[0] > 0 && ink[3] > 0.002)) || f[2] * f[3] > 760 * 440) continue;
            Thing t = { .room = room_for(g, button, box, false) };
            box_in(&t, THING_BOX, box, box, MIN((CGFloat)radii[0], MIN(f[2], f[3]) / 2));
            finish_thing(g, t, clips);
        }
        // The glass of macOS is no part of the frame, only the room for it is.
        for (int i = 0; i < g->room_count; i++) {
            const Room *r = &g->rooms[i];
            bool glass = false, there = false;
            for (const char *const *n = k_glass; *n; n++) glass |= !strcmp(r->name, *n);
            for (int k = 0; k < g->count; k++) there |= g->things[k].room == i && g->things[k].kind == THING_BOX;
            if (!glass || there || r->w < 8 || r->h < 8) continue;
            Thing t = { .room = i };
            const CGRect box = CGRectMake(r->x, r->y, r->w, r->h);
            box_in(&t, THING_BOX, box, box, MIN(16, r->h / 2));
            finish_thing(g, t, clips);
        }
        for (size_t i = 0; i < image_count; i++) {
            const uint8_t *p = images + i * 64;
            float f[4];
            uint32_t image;
            _Float16 tint[4];
            memcpy(f, p, 16), memcpy(tint, p + 48, 8), memcpy(&image, p + 56, 4);
            NSArray *known = g_pictures[@(image)];
            const CGRect box = CGRectMake(f[0], f[1], f[2], f[3]), part = known ? [known[0] rectValue] : CGRectMake(0, 0, 1, 1);
            if (tint[3] < 0.05 || CGRectIsNull(part)) continue;
            Thing t = { .room = room_for(g, button, box, false) };
            box_in(&t, THING_ICON, box, CGRectMake(f[0] + part.origin.x * f[2], f[1] + part.origin.y * f[3], part.size.width * f[2], part.size.height * f[3]), 0);
            snprintf(t.text, sizeof t.text, "%s", known ? [known[1] UTF8String] : "");
            finish_thing(g, t, clips);
        }
        for (size_t i = 0; i < run_count; i++) {
            const uint8_t *p = runs + i * 64;
            float f[4], shift[2];
            uint32_t from, len;
            uint16_t size;
            memcpy(f, p, 16), memcpy(&from, p + 32, 4), memcpy(&len, p + 36, 4), memcpy(&size, p + 40, 2), memcpy(shift, p + 48, 8);
            if (p[47] < 8 || !len || (size_t)from + len > text_len) continue;
            NSString *said = [[NSString alloc] initWithBytes:text + from length:len encoding:NSUTF8StringEncoding];
            if (![said stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length) continue;
            const CGFloat pt = size / 64.0;
            const CGRect box = CGRectMake(f[0] + shift[0], f[1] + shift[1], f[2], f[3]);
            Thing t = { .room = room_for(g, button, box, true), .centered = (p[43] & 3) == 1 };
            letters_in(&t, said, font_for(p[42], pt), box, p[43] & 3, (p[43] & 4) ? f[1] + (f[3] + font_for(p[42], pt).capHeight) / 2 : NAN, f[3] > pt * 2.2);
            finish_thing(g, t, clips);
        }
        free(button);
        free(clips);
        guides_find(g);
        show_live();
    }
}

// MARK: Drawing

static NSColor *color_of(int layer) {
    switch (layer) {
        case LAYER_STARTS: return [NSColor colorWithSRGBRed:0.20 green:0.75 blue:1.00 alpha:1];
        case LAYER_ENDS: return [NSColor colorWithSRGBRed:0.55 green:0.55 blue:1.00 alpha:1];
        case LAYER_MIDDLES: return [NSColor colorWithSRGBRed:0.95 green:0.80 blue:0.20 alpha:1];
        case LAYER_BASELINES: return [NSColor colorWithSRGBRed:0.30 green:0.85 blue:0.45 alpha:1];
        case LAYER_GAPS: return [NSColor colorWithSRGBRed:1.00 green:0.60 blue:0.20 alpha:1];
        default: return [NSColor colorWithSRGBRed:0.60 green:0.60 blue:0.66 alpha:1];
    }
}

static void line_from(CGFloat x, CGFloat y, CGFloat to_x, CGFloat to_y, CGFloat wide, NSColor *c) {
    [c setFill];
    NSRectFillUsingOperation(x == to_x ? NSMakeRect(x - wide / 2, MIN(y, to_y), wide, fabs(to_y - y)) : NSMakeRect(MIN(x, to_x), y - wide / 2, fabs(to_x - x), wide), NSCompositingOperationSourceOver);
}

// A few words on a ground of their own, moved down until they cover no others.
static void tag(NSString *text, CGFloat x, CGFloat y, NSColor *ground, NSMutableArray<NSValue *> *taken, NSSize in) {
    NSDictionary *look = @{NSFontAttributeName: [NSFont monospacedDigitSystemFontOfSize:9 weight:NSFontWeightSemibold], NSForegroundColorAttributeName: NSColor.whiteColor};
    const NSSize s = [text sizeWithAttributes:look];
    NSRect r = NSMakeRect(MAX(1, MIN(x, in.width - s.width - 9)), MAX(1, MIN(y, in.height - 14)), s.width + 8, 13);
    for (NSUInteger tries = 0, i = 0; i < taken.count && tries < 60; i++) if (NSIntersectsRect(taken[i].rectValue, r)) { r.origin.y += 13.5; i = (NSUInteger)-1; tries++; }
    [taken addObject:[NSValue valueWithRect:r]];
    [ground setFill];
    [[NSBezierPath bezierPathWithRoundedRect:r xRadius:4 yRadius:4] fill];
    [text drawAtPoint:NSMakePoint(r.origin.x + 4, r.origin.y + 1) withAttributes:look];
}

static BOOL is_across(const Miss *m) { return m->layer == LAYER_STARTS || m->layer == LAYER_ENDS; }

// Into a flipped view or picture. `lit` is the thing to name, or -1, and `only` the one near miss to show, or -1 for all.
static void draw_guides(const Guides *g, NSSize in, unsigned layers, int lit, int only) {
    NSMutableArray *taken = [NSMutableArray array];
    if (layers & 1 << LAYER_ROOMS) {
        [[color_of(LAYER_ROOMS) colorWithAlphaComponent:0.28] setFill];
        for (int i = 0; i < g->room_count; i++) {
            const Room *r = &g->rooms[i];
            if (r->w > 1 && r->h > 1) NSFrameRectWithWidthUsingOperation(NSMakeRect(r->x, r->y, r->w, r->h), 0.5, NSCompositingOperationSourceOver);
        }
    }
    for (int i = 0; i < g->count; i++) {
        const Thing *t = &g->things[i];
        [[NSColor colorWithSRGBRed:0.35 green:0.65 blue:1 alpha:t->kind == THING_BOX ? 0.22 : 0.45] setFill];
        NSFrameRectWithWidthUsingOperation(NSMakeRect(t->l, t->t, t->r - t->l, t->b - t->t), 0.5, NSCompositingOperationSourceOver);
    }
    for (int i = 0; i < g->shared_count; i++) {
        const Shared *s = &g->shared[i];
        if (!(layers & 1u << s->layer)) continue;
        NSColor *c = [color_of(s->layer) colorWithAlphaComponent:0.42];
        if (s->layer <= LAYER_ENDS) line_from(s->at, s->from - 6, s->at, s->to + 6, 0.5, c);
        else line_from(s->from, s->at, s->to, s->at, 0.5, c);
    }
    NSColor *loud = [NSColor colorWithSRGBRed:1 green:0.16 blue:0.36 alpha:1], *meant = [NSColor colorWithSRGBRed:0.62 green:0.55 blue:0.35 alpha:0.8];
    for (int i = g->miss_count - 1; i >= 0; i--) {
        const Miss *m = &g->misses[i];
        if (!(layers & 1u << m->layer) || (only >= 0 && only != i)) continue;
        const Thing *a = &g->things[m->a], *b = &g->things[m->b];
        NSColor *c = m->why ? meant : loud;
        CGFloat x = MAX(a->r, b->r) + 4, y = MIN(a->t, b->t);
        if (is_across(m)) {
            const CGFloat top = MIN(a->t, b->t) - 5, low = MAX(a->b, b->b) + 5;
            const bool swap = strcmp(m->what, "centers") && fabsf(edge_at(a, m->layer) - m->at) > fabsf(edge_at(b, m->layer) - m->at);
            const Thing *p = swap ? b : a, *q = swap ? a : b;
            [[c colorWithAlphaComponent:0.16] setFill];
            NSRectFillUsingOperation(NSMakeRect(MIN(m->at, m->to), top, fabsf(m->to - m->at), low - top), NSCompositingOperationSourceOver);
            line_from(m->at, top, m->at, low, 0.5, c), line_from(m->to, top, m->to, low, 0.5, c);
            line_from(m->at, p->t, m->at, p->b, 1.5, c), line_from(m->to, q->t, m->to, q->b, 1.5, c);
            x = MAX(m->at, m->to) + 3, y = (MAX(a->t, b->t) + MIN(a->b, b->b)) / 2 - 6;
        } else if (m->layer == LAYER_MIDDLES || m->layer == LAYER_BASELINES) {
            line_from(a->l, m->at, a->r, m->at, 1, c), line_from(b->l, m->to, b->r, m->to, 1, c);
            y = MIN(m->at, m->to) - 14;
        } else {
            [c setFill];
            NSFrameRectWithWidthUsingOperation(NSMakeRect(b->l, b->t, b->r - b->l, b->b - b->t), 1, NSCompositingOperationSourceOver);
            line_from(a->l, a->b + 1, a->r, a->b + 1, 1, c);
        }
        if (!m->why || only >= 0) tag([NSString stringWithFormat:@"%.1f%@", m->off, only >= 0 ? [NSString stringWithFormat:@" %s", m->what] : @""], x, y, [c colorWithAlphaComponent:0.95], taken, in);
    }
    if (only >= 0 && only < g->miss_count) {
        char line[512];
        guides_line(g, &g->misses[only], line, sizeof line);
        tag(@(line), 6, in.height - 32, [NSColor colorWithWhite:0.1 alpha:0.95], taken, in);
        if (g->misses[only].why) tag([NSString stringWithFormat:@"meant: %s", g->misses[only].why], 6, in.height - 18, meant, taken, in);
    }
    if (lit >= 0 && lit < g->count) {
        const Thing *t = &g->things[lit];
        NSColor *c = [NSColor colorWithSRGBRed:0.05 green:0.45 blue:0.95 alpha:1];
        [c setFill];
        NSFrameRectWithWidthUsingOperation(NSMakeRect(t->l, t->t, t->r - t->l, t->b - t->t), 1, NSCompositingOperationSourceOver);
        NSString *base = isnan(t->base) ? @"" : [NSString stringWithFormat:@", baseline %.1f", t->base], *round = t->radius > 0 ? [NSString stringWithFormat:@", corner %.1f", t->radius] : @"";
        tag([NSString stringWithFormat:@"%@  %@", @(t->path), @(t->text)], t->l, t->b + 4, c, taken, in);
        tag([NSString stringWithFormat:@"%.1f, %.1f   %.1f x %.1f%@%@", t->start, t->t, t->end - t->start, t->b - t->t, base, round], t->l, t->b + 4, c, taken, in);
    }
}

// MARK: Pictures and the list

// The same finding in all pictures.
@interface BloodcastFinding : NSObject
@property NSString *line, *why;
@property NSMutableArray<NSString *> *names;
@property double score;
@end
@implementation BloodcastFinding
@end
static NSMutableDictionary<NSString *, BloodcastFinding *> *g_found;
static NSMutableString *g_list;
static NSString *g_folder;
static int g_seen[3];

// Every line that something stands at, over all pictures: what, and in which. The same part of two views is only seen here.
@interface BloodcastStand : NSObject
@property double at;
@property NSMutableOrderedSet<NSString *> *names, *parts;
@end
@implementation BloodcastStand
@end
static NSMutableDictionary<NSString *, NSMutableDictionary<NSNumber *, BloodcastStand *> *> *g_lines;

static void note_line(NSString *kind, double at, NSString *part, NSString *name) {
    if (!g_lines) g_lines = [NSMutableDictionary dictionary];
    if (!g_lines[kind]) g_lines[kind] = [NSMutableDictionary dictionary];
    NSNumber *key = @(round(at * 2) / 2);
    BloodcastStand *l = g_lines[kind][key];
    if (!l) {
        l = g_lines[kind][key] = [BloodcastStand new];
        l.at = key.doubleValue, l.names = [NSMutableOrderedSet orderedSet], l.parts = [NSMutableOrderedSet orderedSet];
    }
    [l.names addObject:name];
    [l.parts addObject:part];
}

static void note_lines(const Guides *g, NSString *name) {
    NSMutableDictionary<NSString *, NSNumber *> *first = [NSMutableDictionary dictionary];
    for (int i = 0; i < g->count; i++) {
        const Thing *t = &g->things[i];
        g_seen[t->kind]++;
        if (is_line(t) || is_face(g, t)) continue;
        NSString *part = [NSString stringWithFormat:@"%@ %@", @[@"words", @"picture", @"box"][(NSUInteger)t->kind], @(t->path)];
        if (!t->centered && is_free(g, t, LAYER_STARTS) && !hangs(g, t, LAYER_STARTS)) note_line(@"starts", t->start, part, name);
        if (!t->centered && is_free(g, t, LAYER_ENDS) && !hangs(g, t, LAYER_ENDS)) note_line(@"ends", t->end, part, name);
        // The first of its sort says where that begins.
        const double at = t->kind == THING_TEXT ? t->base : t->t;
        if (!first[part] || first[part].doubleValue > at) first[part] = @(at);
    }
    for (NSString *part in first) note_line([part hasPrefix:@"words"] ? @"first baselines" : @"first tops", first[part].doubleValue, part, name);
}

static NSString *told_lines(void) {
    NSMutableString *out = [NSMutableString string];
    for (NSString *kind in @[@"starts", @"ends", @"first baselines", @"first tops"]) {
        [out appendFormat:@"\n%@\n", kind];
        for (NSNumber *key in [g_lines[kind].allKeys sortedArrayUsingSelector:@selector(compare:)]) {
            BloodcastStand *l = g_lines[kind][key];
            NSArray *names = l.names.array, *parts = l.parts.array;
            [out appendFormat:@"%6.1f  %3lu  %@%@  in %@%@\n", l.at, names.count, [[parts subarrayWithRange:NSMakeRange(0, MIN(4u, parts.count))] componentsJoinedByString:@", "], parts.count > 4 ? @", ..." : @"",
                [[names subarrayWithRange:NSMakeRange(0, MIN(3u, names.count))] componentsJoinedByString:@", "], names.count > 3 ? @", ..." : @""];
        }
    }
    return out;
}

static void tell_all(void) {
    @autoreleasepool {
        NSArray<BloodcastFinding *> *all = [g_found.allValues sortedArrayUsingComparator:^NSComparisonResult(BloodcastFinding *a, BloodcastFinding *b) { return a.score == b.score ? [a.line compare:b.line] : a.score > b.score ? NSOrderedAscending : NSOrderedDescending; }];
        NSMutableString *top = [NSMutableString string], *meant = [NSMutableString string];
        NSUInteger open = 0;
        for (BloodcastFinding *f in all) {
            NSString *where = [NSString stringWithFormat:@"%lu in %@%@", f.names.count, [[f.names subarrayWithRange:NSMakeRange(0, MIN(3u, f.names.count))] componentsJoinedByString:@", "], f.names.count > 3 ? @", ..." : @""];
            if (f.why) { [meant appendFormat:@"%@\n        %@. %@\n", f.line, f.why, where]; continue; }
            open++;
            [top appendFormat:@"%@\n        %@\n", f.line, where];
        }
        NSString *head = [NSString stringWithFormat:@"%lu near misses, and %lu that are meant to be so, among %d words, %d pictures and %d boxes\n", open, all.count - open, g_seen[THING_TEXT], g_seen[THING_ICON], g_seen[THING_BOX]];
        NSString *whole = [NSString stringWithFormat:@"%@\n%@\nMeant to be so\n\n%@\nIn each picture\n%@\nWhere things stand in all pictures: the place, in how many, what, and where\n%@", head, top, meant, g_list, told_lines()];
        [whole writeToFile:[g_folder stringByAppendingPathComponent:@"list.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
        fputs(head.UTF8String, stderr);
    }
}

static void note_guides(const Guides *g, NSString *name) {
    if (!g_found) {
        g_found = [NSMutableDictionary dictionary];
        g_list = [NSMutableString string];
        atexit(tell_all);
    }
    note_lines(g, name);
    [g_list appendFormat:@"\n%@\n", name];
    for (int i = 0; i < g->miss_count; i++) {
        const Miss *m = &g->misses[i];
        char line[512];
        guides_line(g, m, line, sizeof line);
        if (!m->why) [g_list appendFormat:@"%@\n", @(line)];
        NSString *key = [NSString stringWithFormat:@"%s|%s|%s|%.0f", m->what, g->things[m->a].path, g->things[m->b].path, m->off];
        BloodcastFinding *f = g_found[key];
        if (!f) {
            f = g_found[key] = [BloodcastFinding new];
            f.names = [NSMutableArray array];
            f.line = @(line);
            f.why = m->why ? @(m->why) : nil;
        }
        [f.names addObject:name];
        f.score += m->score;
    }
}

// Lays the guides over the picture at `path`, which shows `g`, and keeps that in the folder of the guides.
static void save_guides(const Guides *g, NSString *path, NSSize size) {
    if (!g_folder) g_folder = NSProcessInfo.processInfo.environment[@"BLOODCAST_GUIDES"];
    if (!g_folder.length) return;
    [NSFileManager.defaultManager createDirectoryAtPath:g_folder withIntermediateDirectories:YES attributes:nil error:nil];
    note_guides(g, path.lastPathComponent.stringByDeletingPathExtension);
    NSBitmapImageRep *was = (NSBitmapImageRep *)[NSBitmapImageRep imageRepWithContentsOfFile:path];
    if (!was) return;
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:was.pixelsWide pixelsHigh:was.pixelsHigh bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    CGContextRef c = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep].CGContext;
    CGContextSetGrayFillColor(c, 0.5, 1);
    CGContextFillRect(c, CGRectMake(0, 0, was.pixelsWide, was.pixelsHigh));
    CGContextDrawImage(c, CGRectMake(0, 0, was.pixelsWide, was.pixelsHigh), was.CGImage);
    CGContextTranslateCTM(c, 0, was.pixelsHigh);
    CGContextScaleCTM(c, was.pixelsWide / size.width, -(was.pixelsHigh / size.height));
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:c flipped:YES];
    draw_guides(g, size, ~0u, -1, -1);
    [NSGraphicsContext restoreGraphicsState];
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[g_folder stringByAppendingPathComponent:path.lastPathComponent] atomically:YES];
}

void bloodcast_guide_save(const uint8_t *path, size_t len) {
    @autoreleasepool { save_guides(&g_search, bloodcast_text_of(path, len), NSMakeSize(760, 500)); }
}

// A page of Settings in the words that settings_mac.m takes, for scripts/guides.sh to draw.
void bloodcast_guide_form(const uint8_t *name, size_t name_len, const uint8_t *text, size_t len) {
    @autoreleasepool {
        NSString *folder = [NSProcessInfo.processInfo.environment[@"BLOODCAST_GUIDES"] stringByAppendingPathComponent:@"forms"];
        if (!folder) return;
        [NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
        [[NSData dataWithBytes:text length:len] writeToFile:[folder stringByAppendingPathComponent:bloodcast_text_of(name, name_len)] atomically:YES];
    }
}

// MARK: AppKit

static CGRect seen_in(NSView *v, NSRect r, NSView *top) {
    r = [v convertRect:r toView:top];
    if (!top.flipped) r.origin.y = top.bounds.size.height - NSMaxY(r);
    return r;
}

static CGRect ink_of_view(NSView *v, NSRect r) {
    NSBitmapImageRep *i = NSWidth(r) >= 1 && NSHeight(r) >= 1 ? [v bitmapImageRepForCachingDisplayInRect:r] : nil;
    if (!i) return r;
    [v cacheDisplayInRect:r toBitmapImageRep:i];
    if (i.samplesPerPixel != 4 || i.bitsPerPixel != 32 || (i.bitmapFormat & NSBitmapFormatAlphaFirst)) return r;
    const CGRect p = ink_of(i.bitmapData, (size_t)i.pixelsWide, (size_t)i.pixelsHigh, (size_t)i.bytesPerRow, 64);
    if (CGRectIsNull(p)) return CGRectNull;
    const CGFloat y = v.flipped ? p.origin.y : 1 - CGRectGetMaxY(p);
    return CGRectMake(r.origin.x + p.origin.x * r.size.width, r.origin.y + y * r.size.height, p.size.width * r.size.width, p.size.height * r.size.height);
}

static Thing *more_things(Guides *g, NSMutableData *all) {
    all.length = sizeof(Thing) * (NSUInteger)(g->count + 1);
    g->things = all.mutableBytes;
    return &g->things[g->count];
}

static void words_of(Thing *t, NSView *v, NSCell *cell, NSString *text, NSRect in, NSView *top) {
    NSFont *f = cell.font ?: [NSFont systemFontOfSize:13];
    const NSTextAlignment a = cell.alignment;
    const bool right = v.userInterfaceLayoutDirection == NSUserInterfaceLayoutDirectionRightToLeft;
    const int align = a == NSTextAlignmentCenter ? 1 : a == NSTextAlignmentRight || (a == NSTextAlignmentNatural && right) ? 2 : 0;
    CGRect box = seen_in(v, in, top);
    const bool lines = box.size.height > f.pointSize * 2.2;
    CGFloat base = NAN;
    if ([v isKindOfClass:NSTextField.class]) {
        // AppKit begins its words two points into their box.
        box = CGRectInset(box, 2, 0);
        base = CGRectGetMinY(seen_in(v, v.bounds, top)) + v.firstBaselineOffsetFromTop;
    }
    letters_in(t, text, f, box, align, base, lines);
    t->centered = align == 1;
}

static void read_view(Guides *g, NSMutableData *rooms, NSMutableData *things, NSMutableData *clips, NSView *v, NSView *top, int parent) {
    if (v.hidden || v.alphaValue < 0.05 || NSIsEmptyRect(v.bounds) || [v.className hasPrefix:@"BloodcastGuides"]) return;
    const int me = g->room_count++;
    rooms.length = sizeof(Room) * (NSUInteger)g->room_count;
    clips.length = sizeof(CGRect) * (NSUInteger)g->room_count;
    g->rooms = rooms.mutableBytes;
    const CGRect all = seen_in(v, v.bounds, top);
    ((CGRect *)clips.mutableBytes)[me] = seen_in(v, v.visibleRect, top);
    Room *r = &g->rooms[me];
    *r = (Room){ (float)all.origin.x, (float)all.origin.y, (float)all.size.width, (float)all.size.height, parent, "" };
    NSString *name = v.identifier.length && ![v.identifier hasPrefix:@"_"] ? v.identifier : [v.className stringByReplacingOccurrencesOfString:@"Bloodcast" withString:@""];
    snprintf(r->name, sizeof r->name, "%s", name.UTF8String);
    Thing t = { .room = me };
    bool more = true;
    // A tile with a sign and the glass of a field to search in are drawn below these views.
    const CGFloat radius = v.layer.cornerRadius > 0 ? v.layer.cornerRadius : [v.className isEqualToString:@"BloodcastTile"] ? 0.26 * all.size.width : [v.className isEqualToString:@"BloodcastWell"] ? all.size.height / 2 : 0;
    if (radius > 0 && all.size.width * all.size.height < 0.8 * top.bounds.size.width * top.bounds.size.height && (v.layer.backgroundColor || v.layer.borderWidth > 0 || v.layer.cornerRadius <= 0)) {
        box_in(&t, THING_BOX, all, all, radius);
        more_things(g, things);
        finish_thing(g, t, clips.bytes);
        t = (Thing){ .room = me };
    }
    if ([v isKindOfClass:NSTextField.class] && !((NSTextField *)v).editable) {
        NSTextField *f = (NSTextField *)v;
        if (f.stringValue.length) { words_of(&t, v, f.cell, f.stringValue, [f.cell titleRectForBounds:v.bounds], top); more_things(g, things); finish_thing(g, t, clips.bytes); }
        more = false;
    } else if ([v isKindOfClass:NSButton.class] && ![v isKindOfClass:NSPopUpButton.class] && !((NSButton *)v).bordered) {
        NSButton *b = (NSButton *)v;
        if (b.title.length && b.imagePosition != NSImageOnly) { words_of(&t, v, b.cell, b.title, [b.cell titleRectForBounds:v.bounds], top); more_things(g, things); finish_thing(g, t, clips.bytes); }
        if (b.image && b.imagePosition != NSNoImage) {
            t = (Thing){ .room = me };
            const NSRect in = [b.cell imageRectForBounds:v.bounds];
            const CGRect ink = ink_of_view(v, in);
            if (!CGRectIsNull(ink)) { box_in(&t, THING_ICON, seen_in(v, in, top), seen_in(v, ink, top), 0); more_things(g, things); finish_thing(g, t, clips.bytes); }
        }
        more = b.subviews.count > 0 && !b.title.length;
    } else if ([v isKindOfClass:NSControl.class] && ![v isKindOfClass:NSTableView.class] && ![v isKindOfClass:NSImageView.class]) {
        const CGRect box = seen_in(v.superview, [v alignmentRectForFrame:v.frame], top);
        box_in(&t, THING_BOX, box, box, 0);
        more_things(g, things);
        finish_thing(g, t, clips.bytes);
        more = false;
    } else if ([v isKindOfClass:NSImageView.class]) {
        const CGRect ink = ink_of_view(v, v.bounds);
        if (!CGRectIsNull(ink)) { box_in(&t, THING_ICON, all, seen_in(v, ink, top), 0); more_things(g, things); finish_thing(g, t, clips.bytes); }
        more = false;
    }
    if (more) for (NSView *s in v.subviews) read_view(g, rooms, things, clips, s, top, me);
}

static void read_window(Guides *g, NSView *top) {
    static NSMutableData *rooms, *things, *clips;
    rooms = [NSMutableData data], things = [NSMutableData data], clips = [NSMutableData data];
    free(g->misses), free(g->shared);
    memset(g, 0, sizeof *g);
    more_things(g, things);
    read_view(g, rooms, things, clips, top, top, -1);
    guides_find(g);
}

// For tests/native/settings.m: the guides over the picture of a view that was just saved at `path`.
void bloodcast_guide_view(NSView *v, NSString *path) {
    if (!NSProcessInfo.processInfo.environment[@"BLOODCAST_GUIDES"].length) return;
    read_window(&g_window, v);
    save_guides(&g_window, path, v.bounds.size);
}

// MARK: Live

@interface BloodcastGuides : NSView
@property(nonatomic) const Guides *shows;
@property(nonatomic) NSPoint pointer;
@end

static unsigned g_layers = ~0u;
static bool g_on;
static int g_only = -1;
static BloodcastGuides *g_over[2];

@implementation BloodcastGuides
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return NO; }
- (NSView *)hitTest:(NSPoint)p { (void)p; return nil; }
- (BOOL)accessibilityIsIgnored { return YES; }
- (void)drawRect:(NSRect)r {
    (void)r;
    const Guides *g = self.shows;
    // The smallest thing under the pointer.
    int lit = -1;
    float least = 1e9f;
    for (int i = 0; i < g->count; i++) {
        const Thing *t = &g->things[i];
        const float x = (float)self.pointer.x, y = (float)self.pointer.y, size = (t->r - t->l) * (t->b - t->t);
        if (x < t->l - 2 || x > t->r + 2 || y < t->t - 2 || y > t->b + 2 || size >= least) continue;
        least = size, lit = i;
    }
    draw_guides(g, self.bounds.size, g_layers, lit, g->miss_count ? (g_only < 0 ? -1 : g_only % g->miss_count) : -1);
}
@end

static void lay_over(int which, NSWindow *w, const Guides *g) {
    BloodcastGuides *v = g_over[which];
    if (!g_on || !w.visible) { [v removeFromSuperview]; return; }
    if (!v) {
        v = g_over[which] = [BloodcastGuides new];
        v.wantsLayer = YES;
        v.layer.zPosition = 1000;
        v.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    }
    NSView *in = w.contentView;
    // What Blood draws keeps its size when the window is only as tall as a bar, and hangs from the top.
    const CGFloat tall = which == 0 ? bloodcast_words_view().bounds.size.height : in.bounds.size.height;
    const NSRect f = NSMakeRect(0, in.flipped ? 0 : in.bounds.size.height - tall, in.bounds.size.width, tall);
    if (v.superview != in || in.subviews.lastObject != v) [in addSubview:v];
    if (!NSEqualRects(v.frame, f)) v.frame = f;
    v.shows = g;
    v.pointer = [v convertPoint:w.mouseLocationOutsideOfEventStream fromView:nil];
    v.needsDisplay = YES;
}

static void show_window(void) {
    NSWindow *w = bloodcast_settings_window();
    if (g_on && w.visible) read_window(&g_window, w.contentView);
    lay_over(1, w, &g_window);
}

static void show_live(void) {
    static bool started;
    if (!NSProcessInfo.processInfo.environment[@"BLOODCAST_VERIFY_DIR"].length && !started) {
        started = true;
        g_on = NSProcessInfo.processInfo.environment[@"BLOODCAST_GUIDES"].length > 0;
        [NSTimer scheduledTimerWithTimeInterval:0.2 repeats:YES block:^(NSTimer *t) { (void)t; if (g_on) { lay_over(0, bloodcast_palette_window(), &g_search); show_window(); } }];
        // Control and Option: G for on and off, 1 to 6 for the layers, N for one near miss after the other, and A for all again.
        [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *e) {
            const NSEventModifierFlags held = e.modifierFlags & (NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagCommand);
            if (held != (NSEventModifierFlagControl | NSEventModifierFlagOption)) return e;
            const unichar c = e.charactersIgnoringModifiers.length ? [e.charactersIgnoringModifiers.lowercaseString characterAtIndex:0] : 0;
            if (c == 'g') g_on = !g_on;
            else if (c == 'n') g_only++;
            else if (c == 'a') { g_only = -1; g_layers = ~0u; }
            else if (c >= '1' && c < '1' + LAYERS) g_layers ^= 1u << (c - '1');
            else return e;
            lay_over(0, bloodcast_palette_window(), &g_search);
            show_window();
            return nil;
        }];
    }
    if (g_on) { g_scale = bloodcast_palette_window().backingScaleFactor ?: 2; lay_over(0, bloodcast_palette_window(), &g_search); }
}
