// The look that the user chose in System Settings: the color, how icons are drawn and how much glass there is. All of it is
// followed while Bloodcast runs, and nothing is looked up again until macOS says that it changed.
#import "shared.h"
#import <QuartzCore/QuartzCore.h>

NSNotificationName const BloodcastLookChanged = @"BloodcastLookChanged";

// --- Icons and glass

static NSString *const GLASS = @"NSGlassTintAmount";
static unsigned g_turn;

@interface BloodcastFollower : NSObject
@end
@implementation BloodcastFollower
- (instancetype)init {
    if (!(self = [super init])) return nil;
    // What macOS tells every app once `iconForFile:` draws them in the new way: light, dark, clear or tinted. One that has never
    // been asked for icons does not hear it.
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self selector:@selector(icons:) name:@"NSWorkspaceIconAppearanceConfigurationDidChangeNotification" object:nil];
    [NSUserDefaults.standardUserDefaults addObserver:self forKeyPath:GLASS options:0 context:NULL];
    return self;
}
- (void)icons:(NSNotification *)n { (void)n; g_turn++; [self changed]; }
- (void)observeValueForKeyPath:(NSString *)path ofObject:(id)o change:(NSDictionary *)c context:(void *)x {
    (void)path, (void)o, (void)c, (void)x;
    dispatch_async(dispatch_get_main_queue(), ^{ bloodcast_sync_shade(); [self changed]; });
}
- (void)changed {
    [NSNotificationCenter.defaultCenter postNotificationName:BloodcastLookChanged object:nil];
    bloodcast_wake_loop();
}
@end
static void follow(void) {
    static BloodcastFollower *one;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ one = [BloodcastFollower new]; });
}

unsigned bloodcast_icon_turn(void) { follow(); return g_turn; }

float bloodcast_solid(void) {
    follow();
    if (bloodcast_more_contrast()) return 2;
    if (NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency) return 1;
    id is = [NSUserDefaults.standardUserDefaults objectForKey:GLASS];
    return [is respondsToSelector:@selector(floatValue)] ? fminf(1, fmaxf(0, [is floatValue])) : 0.5f;
}

// --- The color of things that are on, chosen or waiting
//
// For those who chose none, macOS takes the one that Info.plist names, which is Bloodcast's red in assets/Assets.car. Every
// control of macOS goes by it on its own. Here is what else has to know.

// The color as 0xRRGGBB, or 0 while it is Bloodcast's own.
uint64_t bloodcast_palette(uint64_t index) { return 0; }
uint64_t bloodcast_desktop_colors(void) {
    static bool known, was_dark;
    static uint64_t is;
    static id told;
    if (!told) told = [NSNotificationCenter.defaultCenter addObserverForName:NSSystemColorsDidChangeNotification object:nil queue:nil usingBlock:^(NSNotification *n) {
        (void)n;
        known = false;
        bloodcast_wake_loop();
    }];
    // Each has a shade for light and one for dark, and Bloodcast may be either in spite of macOS.
    NSAppearance *look = NSApp.effectiveAppearance ?: NSAppearance.currentDrawingAppearance;
    const bool dark = [[look bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqualToString:NSAppearanceNameDarkAqua];
    if (known && dark == was_dark) return is;
    known = true;
    was_dark = dark;
    __block NSColor *now, *own;
    [look performAsCurrentDrawingAppearance:^{
        now = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        own = [[NSColor colorNamed:@"AccentColor"] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    }];
    uint64_t rgb[2] = { 0, 0 };
    NSColor *const both[] = { now, own };
    for (int i = 0; i < 2; i++) if (both[i]) rgb[i] = (uint64_t)lround(both[i].redComponent * 255) << 16 | (uint64_t)lround(both[i].greenComponent * 255) << 8 | (uint64_t)lround(both[i].blueComponent * 255);
    // Without the app around it, as in a check, there is no color of its own to tell it from.
    return is = own && rgb[0] != rgb[1] ? rgb[0] : 0;
}

// What is written on it: white can't be read on yellow.
NSColor *bloodcast_on_accent(void) {
    NSColor *c = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    return c.redComponent * 3 + c.greenComponent * 6 + c.blueComponent > 6.27 ? [NSColor colorWithWhite:0.08 alpha:1] : NSColor.whiteColor;
}

@implementation BloodcastTile {
    NSImageView *_sign;
    CAGradientLayer *_face;
}
+ (instancetype)with:(NSString *)symbol side:(CGFloat)side corner:(CGFloat)corner {
    BloodcastTile *t = [self new];
    t.wantsLayer = YES;
    t.translatesAutoresizingMaskIntoConstraints = NO;
    t->_face = [CAGradientLayer layer];
    t->_face.frame = CGRectMake(0, 0, side, side);
    t->_face.cornerRadius = corner, t->_face.cornerCurve = kCACornerCurveContinuous;
    [t.layer addSublayer:t->_face];
    NSImageView *i = t->_sign = [NSImageView new];
    i.translatesAutoresizingMaskIntoConstraints = NO;
    i.symbolConfiguration = [NSImageSymbolConfiguration configurationWithPointSize:side / 2 weight:NSFontWeightSemibold];
    i.image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
    // The name beside it says all there is to say, and macOS would read the sign for Files as "move".
    i.accessibilityElement = i.cell.accessibilityElement = NO;
    [t addSubview:i];
    [NSLayoutConstraint activateConstraints:@[
        [t.widthAnchor constraintEqualToConstant:side], [t.heightAnchor constraintEqualToConstant:side],
        [i.centerXAnchor constraintEqualToAnchor:t.centerXAnchor], [i.centerYAnchor constraintEqualToAnchor:t.centerYAnchor],
    ]];
    return t;
}
- (void)setChosen:(BOOL)chosen { if (_chosen != chosen) { _chosen = chosen; self.needsDisplay = YES; } }
- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    [NSNotificationCenter.defaultCenter removeObserver:self];
    if (!self.window) return;
    for (NSNotificationName n in @[NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification]) [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(turned:) name:n object:self.window];
}
- (void)turned:(NSNotification *)n { (void)n; self.needsDisplay = YES; }
- (BOOL)wantsUpdateLayer { return YES; }
// macOS asks for this again when the user picks another color, or light or dark.
- (void)updateLayer {
    const BOOL dark = [[self.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqualToString:NSAppearanceNameDarkAqua], more = bloodcast_more_contrast();
    // In a window behind another one nothing has a color.
    const BOOL lit = self.chosen && self.window.isKeyWindow;
    NSColor *top, *low, *ink;
    if (lit) {
        low = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        top = [low blendedColorWithFraction:0.22 ofColor:NSColor.whiteColor];
        ink = bloodcast_on_accent();
    } else {
        const CGFloat white = dark ? 1 : 0;
        top = [NSColor colorWithWhite:white alpha:dark ? 0.17 : 0.07];
        low = [NSColor colorWithWhite:white alpha:dark ? 0.09 : 0.1];
        ink = [NSColor colorWithWhite:white alpha:more ? 1 : self.chosen ? 0.9 : dark ? 0.78 : 0.65];
    }
    [CATransaction begin];
    [CATransaction setAnimationDuration:0.2];
    [CATransaction setDisableActions:bloodcast_less_motion() || !_face.colors];
    _face.colors = @[(id)low.CGColor, (id)top.CGColor];
    _face.borderWidth = more ? 1 : 0.5;
    _face.borderColor = [NSColor colorWithWhite:dark ? 1 : 0 alpha:more ? 0.8 : lit ? 0 : dark ? 0.1 : 0.05].CGColor;
    [CATransaction commit];
    _sign.contentTintColor = ink;
}
@end
uint64_t bloodcast_terminal_screen(uint64_t run, uint8_t *out, size_t cap) { return 0; }
uint64_t bloodcast_path_commands(uint8_t *out, size_t cap) { return 0; }
uint64_t bloodcast_control_catalog(uint8_t *out, size_t cap) { return 0; }
