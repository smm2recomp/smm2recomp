// TV out (iPad / iPhone with a TV or monitor on USB-C / HDMI, or AirPlay): the game renders to the TV at the TV's own
// resolution (not a mirror of the device) and the device shows "Outputting to TV", then goes black. Touches, the
// trackpad / mouse and keys still work: the device's screen maps onto the TV's picture (a touch in the middle of the
// iPad is a touch in the middle of the TV, so the on-screen controls the TV shows can be played by position). A
// Menu button on the device (it shows again with any touch) opens the overlay menu. Connecting or disconnecting
// mid-game moves the game; quitting gives the TV back to iOS. The approach, for other ports: docs/tv-out-ios.md.
//
// How: iPadOS 27 hands an app the TV only when a view controller registers an external-display scene accessory
// (UISceneAccessory.externalNonInteractive; without it the TV stays the extended desktop and the app never sees it).
// The registration lives on a black "pad" window that always sits behind SDL's window on the device, so it stays on the
// device whatever happens. When the TV's scene connects, SDL's own UIWindow (the game's Metal view) moves onto it: SDL,
// the start screen, the overlay menu and the game all see a TV-shaped window. The pad window is then the device's
// screen and passes its touches / pointer / key presses on to SDL for that window.
//
// The TV's size: iPadOS 27 reports a 4K TV as 3840x2160 pt at 2x (bounds x scale = 7680x4320, which rendered at
// 5760x3240 and ran out of memory in another app). The picture uses the TV's display mode pixels, at most
// RECOMP_TV_MAX_LINES lines (default 2160). Frame generation's pacing follows the TV's refresh rate (usually 60 Hz).
// RECOMP_TV_OUT=0 (recomp-test.env): off, the TV stays iPadOS's. Log lines start with [tv].
//
// Every other platform: ui_window_pixels / ui_window_density are SDL's own values and the rest does nothing.
#include <SDL3/SDL.h>
#include <atomic>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

extern "C" void rt_log(const char *fmt, ...);

#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
#import <GameController/GameController.h>
#import <UIKit/UIKit.h>
#import <objc/runtime.h>

// SDL internals (SDL 3.4, src/events/SDL_touch_c.h, SDL_mouse_c.h), in the static libSDL3.a: what SDL's own view
// calls for its touches and pointer, called here for the pad window's
extern "C" {
int SDL_AddTouch(SDL_TouchID id, SDL_TouchDeviceType type, const char *name);
void SDL_SendTouch(Uint64 timestamp, SDL_TouchID id, SDL_FingerID fingerid, SDL_Window *window, SDL_EventType type,
                   float x, float y, float pressure);
void SDL_SendTouchMotion(Uint64 timestamp, SDL_TouchID id, SDL_FingerID fingerid, SDL_Window *window, float x, float y,
                         float pressure);
void SDL_SendMouseMotion(Uint64 timestamp, SDL_Window *window, SDL_MouseID mouseID, bool relative, float x, float y);
void SDL_SendMouseButton(Uint64 timestamp, SDL_Window *window, SDL_MouseID mouseID, Uint8 button, bool down);
}
static const SDL_TouchID DIRECT_TOUCH = 1;  // (SDL_uikitview's directTouchId)

static SDL_Window *g_win;             // the game's SDL window
static UIWindow *g_game_win;          // its UIWindow
static UIView *g_game_view;           // its Metal view (the root view controller's view)
static CGFloat g_dev_scale = 2;       // the Metal view's scale on the device
static UIWindowScene *g_app_scene;    // the device's scene
static UIWindowScene *g_tv_scene;     // the TV's (from the scene accessory)
static UIWindow *g_pad_win;           // the device's screen while the game is on the TV
static UIViewController *g_pad_vc;
static UIView *g_note;                // "Outputting to TV" and the Menu button (fade out, back with a touch)
static void note_show(double secs);
extern "C" void menu_toggle(void);    // runtime/ui/menu.mm
static id g_reg;                      // UISceneAccessoryRegistration (iOS 27)
// The iOS 27 calls build only with an iOS 27 SDK (27.1 for the reserved regions); with an earlier one (the release
// CI's Xcode) they are left out and the app behaves as on an earlier iOS: the TV still comes, the Duo's outer screen
// keeps the system's black area.
#define SDK_27 (__IPHONE_OS_VERSION_MAX_ALLOWED >= 270000)
#define SDK_27_1 (__IPHONE_OS_VERSION_MAX_ALLOWED >= 270100)
static bool g_off;
static std::atomic<bool> g_on_tv{false};
static std::atomic<int> g_px_w{0}, g_px_h{0};
static std::atomic<float> g_tv_hz{0};
static std::atomic<bool> g_is_phone{false};  // an iPhone (set in tvout_init, on the main thread)

static void tv_route(const char *why);
static void log_screens(const char *why) {
    NSMutableString *s = [NSMutableString string];
    for (UIScreen *x in UIScreen.screens)
        [s appendFormat:@" [%@%.0fx%.0f pt @%.2f native %.2f mode %.0fx%.0f %ld Hz]", x == UIScreen.mainScreen ? @"main " : @"",
                        x.bounds.size.width, x.bounds.size.height, x.scale, x.nativeScale, x.currentMode.size.width,
                        x.currentMode.size.height, (long)x.maximumFramesPerSecond];
    NSMutableString *sc = [NSMutableString string];
    for (UIScene *x in UIApplication.sharedApplication.connectedScenes)
        [sc appendFormat:@" [%@ state %ld]", x.session.role, (long)x.activationState];
    rt_log("[tv] %s: screens%s; scenes%s\n", why, s.UTF8String, sc.UTF8String);
}

// The TV's pixels: its display mode (not bounds x scale, see the top), at most RECOMP_TV_MAX_LINES lines
static CGSize tv_pixels(UIWindowScene *sc, CGSize b) {
    UIScreen *s = sc.screen;
    CGFloat k = s.nativeScale > 0 ? s.nativeScale : s.scale > 0 ? s.scale : 1;
    CGSize px = CGSizeMake(b.width * k, b.height * k), m = s.currentMode.size;
    if (m.width > 0 && m.height > 0) px = (b.width >= b.height) == (m.width >= m.height) ? m : CGSizeMake(m.height, m.width);
    else if (k > 1 && fmax(px.width, px.height) > 3840) px = CGSizeMake(px.width / k, px.height / k);
    double max_lines = getenv("RECOMP_TV_MAX_LINES") ? atof(getenv("RECOMP_TV_MAX_LINES")) : 2160;
    if (max_lines < 360) max_lines = 2160;
    double lines = fmin(px.width, px.height);
    if (lines > max_lines) px = CGSizeMake(px.width * max_lines / lines, px.height * max_lines / lines);
    // one scale for both axes (the view's contentScaleFactor): the bounds' shape
    double scale = b.width > 0 ? px.width / b.width : 1;
    return CGSizeMake(floor(b.width * scale + 0.5), floor(b.height * scale + 0.5));
}

// ------------------------------------------------------------------ the device's screen while the game is on the TV
@interface RecompTVPadView : UIView
@end
@implementation RecompTVPadView
static void pad_touches(UIView *v, NSSet<UITouch *> *touches, UIEvent *event, int phase) {  // 0 down 1 move 2 up 3 cancel
    if (!g_win || !g_on_tv) return;
    CGSize b = v.bounds.size;
    int ww = 1, wh = 1;
    SDL_GetWindowSize(g_win, &ww, &wh);
    if (phase == 0) note_show(4);
    for (UITouch *t in touches) {
        CGPoint p = [t locationInView:v];
        float nx = b.width > 0 ? (float)fmin(fmax(p.x / b.width, 0), 1) : 0;
        float ny = b.height > 0 ? (float)fmin(fmax(p.y / b.height, 0), 1) : 0;
        if (@available(iOS 13.4, *)) {
            if (t.type == UITouchTypeIndirectPointer) {  // trackpad / mouse: SDL_uikitview's indirectPointer* (clicks
                                                         // come from GCMouse when there is one)
                SDL_SendMouseMotion(0, g_win, 0, false, nx * ww, ny * wh);
                if (SDL_HasMouse()) continue;
                if (phase == 0) {
                    for (int i = 1; i <= 5; i++)
                        if (event.buttonMask & SDL_BUTTON_MASK(i))
                            SDL_SendMouseButton(0, g_win, 0, i == 2 ? SDL_BUTTON_RIGHT : i == 3 ? SDL_BUTTON_MIDDLE : (Uint8)i, true);
                } else if (phase >= 2) {
                    SDL_MouseButtonFlags held = SDL_GetMouseState(NULL, NULL);
                    for (int i = 1; i <= 5; i++)
                        if (held & SDL_BUTTON_MASK(i)) SDL_SendMouseButton(0, g_win, 0, (Uint8)i, false);
                }
                continue;
            }
        }
        if (SDL_AddTouch(DIRECT_TOUCH, SDL_TOUCH_DEVICE_DIRECT, "") < 0) continue;
        SDL_FingerID id = (SDL_FingerID)(uintptr_t)t;
        float force = (float)t.force;
        if (phase == 1) SDL_SendTouchMotion(0, DIRECT_TOUCH, id, g_win, nx, ny, force);
        else
            SDL_SendTouch(0, DIRECT_TOUCH, id, g_win,
                          phase == 0 ? SDL_EVENT_FINGER_DOWN : phase == 2 ? SDL_EVENT_FINGER_UP : SDL_EVENT_FINGER_CANCELED, nx, ny,
                          force);
    }
}
- (void)touchesBegan:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { pad_touches(self, t, e, 0); }
- (void)touchesMoved:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { pad_touches(self, t, e, 1); }
- (void)touchesEnded:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { pad_touches(self, t, e, 2); }
- (void)touchesCancelled:(NSSet<UITouch *> *)t withEvent:(UIEvent *)e { pad_touches(self, t, e, 3); }
- (void)hover:(UIHoverGestureRecognizer *)r API_AVAILABLE(ios(13.0)) {
    if (!g_win || !g_on_tv) return;
    if (r.state != UIGestureRecognizerStateBegan && r.state != UIGestureRecognizerStateChanged) return;
    CGPoint p = [r locationInView:self];
    CGSize b = self.bounds.size;
    int ww = 1, wh = 1;
    SDL_GetWindowSize(g_win, &ww, &wh);
    if (b.width > 0 && b.height > 0) SDL_SendMouseMotion(0, g_win, 0, false, p.x / b.width * ww, p.y / b.height * wh);
}
@end

// the note's view: only its button takes touches; the rest go to the pad view behind it (and on to the TV's picture)
@interface RecompTVNoteView : UIView
@end
@implementation RecompTVNoteView
- (UIView *)hitTest:(CGPoint)p withEvent:(UIEvent *)e {
    UIView *h = [super hitTest:p withEvent:e];
    return h == self ? nil : h;
}
@end

// "Outputting to TV" then black: shown when the game moves to the TV and for a few seconds after any touch
static void note_show(double secs) {
    UIView *n = g_note;
    if (!n || !g_on_tv) return;
    static unsigned gen;
    unsigned mine = ++gen;
    if (n.alpha < 1) [UIView animateWithDuration:0.2 animations:^{ n.alpha = 1; }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(secs * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if (mine == gen) [UIView animateWithDuration:0.8 animations:^{ n.alpha = 0; }];
    });
}

@interface RecompTVPadVC : UIViewController
@end
@implementation RecompTVPadVC
- (void)loadView {
    RecompTVPadView *v = [[RecompTVPadView alloc] initWithFrame:UIScreen.mainScreen.bounds];
    v.backgroundColor = UIColor.blackColor;
    v.multipleTouchEnabled = YES;
    if (@available(iOS 13.4, *)) {
        UIHoverGestureRecognizer *h = [[UIHoverGestureRecognizer alloc] initWithTarget:v action:@selector(hover:)];
        h.allowedTouchTypes = @[ @(UITouchTypeIndirectPointer) ];
        [v addGestureRecognizer:h];
    }
    UIView *note = [RecompTVNoteView new];  // (the whole screen, passing touches through except on the button)
    note.translatesAutoresizingMaskIntoConstraints = NO;
    note.alpha = 0;
    [v addSubview:note];
    [note.leadingAnchor constraintEqualToAnchor:v.leadingAnchor].active = YES;
    [note.trailingAnchor constraintEqualToAnchor:v.trailingAnchor].active = YES;
    [note.topAnchor constraintEqualToAnchor:v.topAnchor].active = YES;
    [note.bottomAnchor constraintEqualToAnchor:v.bottomAnchor].active = YES;
    note.userInteractionEnabled = YES;
    UILabel *t = [UILabel new];
    t.text = @"Outputting to TV";
    t.textColor = [UIColor colorWithWhite:1 alpha:0.85];
    t.font = [UIFont systemFontOfSize:28 weight:UIFontWeightSemibold];
    UILabel *l = [UILabel new];
    l.numberOfLines = 0;
    l.text = @"This screen goes black. Touches here work on the TV's picture.";
    l.textColor = [UIColor colorWithWhite:1 alpha:0.5];
    l.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    for (UILabel *x in @[ t, l ]) {
        x.textAlignment = NSTextAlignmentCenter;
        x.userInteractionEnabled = NO;
        x.translatesAutoresizingMaskIntoConstraints = NO;
        [note addSubview:x];
        [x.centerXAnchor constraintEqualToAnchor:note.centerXAnchor].active = YES;
        [x.widthAnchor constraintLessThanOrEqualToAnchor:note.widthAnchor multiplier:0.8].active = YES;
    }
    [t.bottomAnchor constraintEqualToAnchor:note.centerYAnchor constant:-6].active = YES;
    [l.topAnchor constraintEqualToAnchor:note.centerYAnchor constant:6].active = YES;
    UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
    [b setTitle:@"Menu" forState:UIControlStateNormal];
    b.titleLabel.font = [UIFont systemFontOfSize:17 weight:UIFontWeightSemibold];
    b.tintColor = [UIColor colorWithWhite:1 alpha:0.8];
    b.backgroundColor = [UIColor colorWithWhite:1 alpha:0.12];
    b.layer.cornerRadius = 10;
    b.contentEdgeInsets = UIEdgeInsetsMake(8, 18, 8, 18);
    b.translatesAutoresizingMaskIntoConstraints = NO;
    [b addTarget:self action:@selector(menuTapped) forControlEvents:UIControlEventTouchUpInside];
    [note addSubview:b];
    [b.trailingAnchor constraintEqualToAnchor:note.safeAreaLayoutGuide.trailingAnchor constant:-16].active = YES;
    [b.topAnchor constraintEqualToAnchor:note.safeAreaLayoutGuide.topAnchor constant:16].active = YES;
    g_note = note;
    self.view = v;
}
- (void)menuTapped {
    rt_log("[tv] Menu tapped on the device\n");
    menu_toggle();
    note_show(4);
}
- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeAll; }
- (UIInterfaceOrientationMask)supportedInterfaceOrientations { return UIInterfaceOrientationMaskLandscape; }
- (BOOL)canBecomeFirstResponder { return YES; }
// keys (when SDL reads them from UIKit rather than GameController): SDL's view on the TV can't be first responder
- (void)pressesBegan:(NSSet<UIPress *> *)p withEvent:(UIPressesEvent *)e {
    if (g_on_tv && g_game_view) [g_game_view pressesBegan:p withEvent:e]; else [super pressesBegan:p withEvent:e];
}
- (void)pressesEnded:(NSSet<UIPress *> *)p withEvent:(UIPressesEvent *)e {
    if (g_on_tv && g_game_view) [g_game_view pressesEnded:p withEvent:e]; else [super pressesEnded:p withEvent:e];
}
- (void)pressesCancelled:(NSSet<UIPress *> *)p withEvent:(UIPressesEvent *)e {
    if (g_on_tv && g_game_view) [g_game_view pressesCancelled:p withEvent:e]; else [super pressesCancelled:p withEvent:e];
}
- (void)pressesChanged:(NSSet<UIPress *> *)p withEvent:(UIPressesEvent *)e {
    if (g_on_tv && g_game_view) [g_game_view pressesChanged:p withEvent:e]; else [super pressesChanged:p withEvent:e];
}
@end

// ------------------------------------------------------------------ the TV's scene
@interface RecompTVSceneDelegate : UIResponder <UIWindowSceneDelegate>
@end
@implementation RecompTVSceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)o {
    if (![scene isKindOfClass:UIWindowScene.class]) { rt_log("[tv] a scene connected that isn't a window scene (%s)\n", session.role.UTF8String); return; }
    UIWindowScene *ws = (UIWindowScene *)scene;
    UIScreen *s = ws.screen;
    rt_log("[tv] TV scene connected: role %s, %.0fx%.0f pt, scale %.2f native %.2f, mode %.0fx%.0f, %ld Hz, state %ld\n",
           session.role.UTF8String, ws.coordinateSpace.bounds.size.width, ws.coordinateSpace.bounds.size.height, s.scale,
           s.nativeScale, s.currentMode.size.width, s.currentMode.size.height, (long)s.maximumFramesPerSecond,
           (long)ws.activationState);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    s.overscanCompensation = UIScreenOverscanCompensationNone;
#pragma clang diagnostic pop
    g_tv_scene = ws;
    tv_route("TV scene connected");
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ tv_route("TV scene connected (+0.5 s)"); });
}
- (void)sceneDidDisconnect:(UIScene *)scene {
    rt_log("[tv] TV scene disconnected\n");
    if (scene == g_tv_scene) {
        g_tv_scene = nil;
        tv_route("TV scene disconnected");  // (the game window goes back while the scene is still there)
    }
}
- (void)sceneDidBecomeActive:(UIScene *)s { rt_log("[tv] TV scene active\n"); tv_route("TV scene active"); }
- (void)sceneWillResignActive:(UIScene *)s { rt_log("[tv] TV scene resigns active\n"); }
- (void)sceneWillEnterForeground:(UIScene *)s { rt_log("[tv] TV scene to the foreground\n"); }
- (void)sceneDidEnterBackground:(UIScene *)s { rt_log("[tv] TV scene to the background\n"); }
@end

// SDL answers every scene session with its own delegate, which (re)starts the app's main; a TV's session (iPadOS < 27
// offers them without the accessory) gets the TV delegate instead. Before main: SDL's class is linked in.
__attribute__((constructor)) static void tv_scene_config_hook(void) {
    Class c = NSClassFromString(@"SDLUIKitSceneDelegate");
    SEL sel = @selector(application:configurationForConnectingSceneSession:options:);
    Method m = c ? class_getInstanceMethod(c, sel) : NULL;
    if (!m) return;
    IMP orig = method_getImplementation(m);
    method_setImplementation(m, imp_implementationWithBlock(^UISceneConfiguration *(id self_, UIApplication *app, UISceneSession *ss, UISceneConnectionOptions *o) {
        if ([ss.role isEqualToString:UIWindowSceneSessionRoleApplication])
            return ((UISceneConfiguration * (*)(id, SEL, id, id, id)) orig)(self_, sel, app, ss, o);
        UISceneConfiguration *cfg = [[UISceneConfiguration alloc] initWithName:@"TV" sessionRole:ss.role];
        cfg.delegateClass = RecompTVSceneDelegate.class;
        return cfg;
    }));
}

// ------------------------------------------------------------------ moving the game window
static void set_game_scale(CGFloat k) {
    if (g_game_view.contentScaleFactor != k) g_game_view.contentScaleFactor = k;
    if (g_game_view.layer.contentsScale != k) g_game_view.layer.contentsScale = k;
}

static void tv_route(const char *why) {  // main thread
    if (!g_win || !g_game_win || g_off) return;
    UIWindowScene *tv = g_tv_scene;
    bool want = tv && tv.activationState != UISceneActivationStateUnattached && g_app_scene;
    if (want) {
        CGSize b = tv.coordinateSpace.bounds.size;
        if (b.width < 1 || b.height < 1) return;
        CGSize px = tv_pixels(tv, b);
        CGFloat k = px.width / b.width;
        bool moved = !g_on_tv;
        bool resized = g_px_w != (int)px.width || g_px_h != (int)px.height;
        // the size first: the Metal view never draws a frame at the TV's (doubled) own scale
        g_px_w = (int)px.width, g_px_h = (int)px.height;
        g_on_tv = true;
        set_game_scale(k);
        if (g_game_win.windowScene != tv) g_game_win.windowScene = tv;
        if (!CGRectEqualToRect(g_game_win.frame, tv.coordinateSpace.bounds)) g_game_win.frame = tv.coordinateSpace.bounds;
        g_game_win.hidden = NO;
        set_game_scale(k);  // (UIKit may set the new screen's scale on the move)
        [g_game_win layoutIfNeeded];
        ((CAMetalLayer *)g_game_view.layer).drawableSize = px;
        g_tv_hz = (float)tv.screen.maximumFramesPerSecond;
        if (moved) {
            g_pad_win.hidden = NO;
            [g_pad_win makeKeyAndVisible];
            [g_pad_vc becomeFirstResponder];
            note_show(6);
        }
        if (moved || resized)
            rt_log("[tv] (%s) game on the TV: %.0fx%.0f pt -> %.0fx%.0f px (scale %.3f), pacing to the TV's %.0f Hz; "
                   "the device's screen is black and passes its touches on\n",
                   why, b.width, b.height, px.width, px.height, k, (double)g_tv_hz.load());
    } else if (g_on_tv) {
        g_on_tv = false;
        g_tv_hz = 0;
        set_game_scale(g_dev_scale);
        if (g_app_scene && g_game_win.windowScene != g_app_scene) g_game_win.windowScene = g_app_scene;
        if (g_app_scene) g_game_win.frame = g_app_scene.coordinateSpace.bounds;
        set_game_scale(g_dev_scale);
        [g_game_win makeKeyAndVisible];
        [g_game_win layoutIfNeeded];
        g_note.alpha = 0;
        rt_log("[tv] (%s) game back on the device's screen (%.0fx%.0f pt)\n", why, g_game_win.bounds.size.width,
               g_game_win.bounds.size.height);
    }
}

static void tv_register(void) {
#if SDK_27
    if (@available(iOS 27.0, *)) {
        UISceneConfiguration *c = [[UISceneConfiguration alloc] initWithName:@"TV"
                                                                 sessionRole:UIWindowSceneSessionRoleExternalDisplayNonInteractive];
        c.delegateClass = RecompTVSceneDelegate.class;
        UISceneAccessoryRegistration *r =
            [g_pad_vc registerSceneAccessory:[UISceneAccessory externalNonInteractiveSceneAccessoryWithConfiguration:c]];
        g_reg = r;
        rt_log("[tv] external display accessory registered (available now: %s, enabled %s)\n", r.available ? "yes" : "no",
               r.enabled ? "yes" : "no");
    } else {
        rt_log("[tv] before iOS 27: a TV's scene comes without registering\n");
    }
#else
    rt_log("[tv] built without the iOS 27 SDK: a TV's scene comes without registering\n");
#endif
}

extern "C" void tvout_init(SDL_Window *win) {
    if (g_win || !win) return;
    const char *off = getenv("RECOMP_TV_OUT");
    if ((off && atoi(off) == 0) || (SDL_GetWindowFlags(win) & SDL_WINDOW_HIDDEN)) {
        g_off = true;
        rt_log("[tv] TV out off%s\n", off ? " (RECOMP_TV_OUT=0)" : " (hidden window)");
        return;
    }
    UIWindow *uw = (__bridge UIWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, NULL);
    if (!uw || !uw.windowScene) { rt_log("[tv] no UIWindow / scene for the game window: TV out off\n"); return; }
    g_win = win;
    g_game_win = uw;
    g_is_phone = UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPhone;
    g_game_view = uw.rootViewController.view;
    g_dev_scale = g_game_view.layer.contentsScale > 0 ? g_game_view.layer.contentsScale : uw.screen.nativeScale;
    g_app_scene = uw.windowScene;
    // the pad window: behind SDL's on the device (it owns the accessory, so that never leaves the device)
    g_pad_vc = [RecompTVPadVC new];
    g_pad_win = [[UIWindow alloc] initWithWindowScene:g_app_scene];
    g_pad_win.windowLevel = UIWindowLevelNormal - 1;
    g_pad_win.backgroundColor = UIColor.blackColor;
    g_pad_win.rootViewController = g_pad_vc;
    g_pad_win.hidden = NO;
    // controllers: as on SDL's windows (SDL_uikitvideo.m), GameController and not UIKit gets their input while this
    // window is the key one (GCSupportsControllerUserInteraction is set)
    if (@available(iOS 18.0, *)) {
        GCEventInteraction *gi = [[GCEventInteraction alloc] init];
        gi.handledEventTypes = GCUIEventTypeGamepad;
        [g_pad_win addInteraction:gi];
    }
    [g_game_win makeKeyAndVisible];  // (SDL's stays the key window, in front)
    for (NSString *n in @[ UIScreenDidConnectNotification, UIScreenDidDisconnectNotification, UIScreenModeDidChangeNotification ])
        [NSNotificationCenter.defaultCenter addObserverForName:n object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *x) {
            log_screens(n.UTF8String);
            tv_route(n.UTF8String);
        }];
    [NSNotificationCenter.defaultCenter addObserverForName:UISceneWillConnectNotification object:nil queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification *x) { log_screens("scene will connect"); }];
    log_screens("start");
    tv_register();
    // a TV scene that connected before the game window existed
    for (UIScene *s in UIApplication.sharedApplication.connectedScenes)
        if ([s isKindOfClass:UIWindowScene.class] && s != g_app_scene &&
            ![s.session.role isEqualToString:UIWindowSceneSessionRoleApplication] && [s.delegate isKindOfClass:RecompTVSceneDelegate.class])
            g_tv_scene = (UIWindowScene *)s;
    tv_route("start");
}

// The parts of the window the device covers (iOS 27.1+, an app built with its SDK: the window is the whole screen, the
// iPhone Duo's outer screen with its button section too; linked against an earlier SDK the system kept the app out of
// it, the black area). The picture draws under them; the touch controls, the menu and the game's own safe area keep
// clear: each occlusion region goes into the safe area (the root view controller's additional insets, the edge it is
// nearest), which SDL's safe area and so touchpad.mm and menu.mm follow. The division (the fold) is only logged.
// The occlusion regions as last seen (view points; -1: none known: before iOS 27.1, an earlier SDK, on the TV), for the
// touch controls (touchpad.mm), which keep clear only of a region level with them: iOS's own left inset on the Duo's
// outer screen is the corner's width down the whole edge, but only the corner is covered [obs 2026-12-27: safe area
// left 84, occlusion 0,0 84x82 (167x84 at times) and 29,29 37x37; touches at the edge lower down reach the game].
static pthread_mutex_t g_occ_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_occ_n = -1;
static float g_occ[8][4], g_occ_vw, g_occ_vh;
extern "C" int tvout_reserved(float (*out)[4], int max, float *vw, float *vh) {
    pthread_mutex_lock(&g_occ_lock);
    int n = g_occ_n;
    for (int i = 0; i < n && i < max; i++) memcpy(out[i], g_occ[i], sizeof g_occ[i]);
    *vw = g_occ_vw, *vh = g_occ_vh;
    pthread_mutex_unlock(&g_occ_lock);
    return n < max ? n : max;
}
__attribute__((unused)) static void occlusion_forget(void) { pthread_mutex_lock(&g_occ_lock); g_occ_n = -1; pthread_mutex_unlock(&g_occ_lock); }
#if SDK_27_1
static void occlusion_keep_clear(void) API_AVAILABLE(ios(27.1)) {
    UIViewController *vc = g_game_win.rootViewController;
    if (!vc) return;
    CGRect b = g_game_view.bounds;
    CGFloat W = b.size.width, H = b.size.height;
    UIEdgeInsets need = UIEdgeInsetsZero;
    NSMutableString *desc = [NSMutableString string];
    float occ[8][4];
    int nocc = 0;
    for (UIViewReservedRegion *r in [g_game_view reservedRegionsOfKind:UIViewReservedRegionKind.occlusionRegionKind]) {
        if (!r.active) continue;
        CGRect f = CGRectIntersection(r.frame, b);
        [desc appendFormat:@" occlusion %.0f,%.0f %.0fx%.0f", r.frame.origin.x, r.frame.origin.y, r.frame.size.width, r.frame.size.height];
        if (CGRectIsNull(f) || CGRectIsEmpty(f)) continue;
        if (nocc < 8) occ[nocc][0] = f.origin.x, occ[nocc][1] = f.origin.y, occ[nocc][2] = f.size.width, occ[nocc][3] = f.size.height, nocc++;
        CGFloat l = CGRectGetMaxX(f), rt = W - CGRectGetMinX(f), t = CGRectGetMaxY(f), bt = H - CGRectGetMinY(f);
        CGFloat m = fmin(fmin(l, rt), fmin(t, bt));
        if (m == l) need.left = fmax(need.left, l);
        else if (m == rt) need.right = fmax(need.right, rt);
        else if (m == t) need.top = fmax(need.top, t);
        else need.bottom = fmax(need.bottom, bt);
    }
    for (UIViewReservedRegion *r in [g_game_view reservedRegionsOfKind:UIViewReservedRegionKind.divisionRegionKind])
        if (r.active) [desc appendFormat:@" division %.0f,%.0f %.0fx%.0f", r.frame.origin.x, r.frame.origin.y, r.frame.size.width, r.frame.size.height];
    pthread_mutex_lock(&g_occ_lock);
    memcpy(g_occ, occ, sizeof occ);
    g_occ_n = nocc, g_occ_vw = (float)W, g_occ_vh = (float)H;
    pthread_mutex_unlock(&g_occ_lock);
    UIEdgeInsets add = vc.additionalSafeAreaInsets, now = g_game_view.safeAreaInsets;
    UIEdgeInsets base = UIEdgeInsetsMake(now.top - add.top, now.left - add.left, now.bottom - add.bottom, now.right - add.right);
    UIEdgeInsets want = UIEdgeInsetsMake(fmax(0, need.top - base.top), fmax(0, need.left - base.left),
                                         fmax(0, need.bottom - base.bottom), fmax(0, need.right - base.right));
    static NSString *was_desc;
    if (!UIEdgeInsetsEqualToEdgeInsets(want, add) || ![desc isEqualToString:was_desc ?: @"-"]) {
        rt_log("[screen] reserved regions:%s; touch controls and menu kept clear by top %.0f left %.0f bottom %.0f right %.0f\n",
               desc.length ? desc.UTF8String : " none", want.top, want.left, want.bottom, want.right);
        was_desc = [desc copy];
        if (!UIEdgeInsetsEqualToEdgeInsets(want, add)) vc.additionalSafeAreaInsets = want;
    }
}
#endif

// The UI thread's loops (game and start screen), a few times a second: puts things right if UIKit or SDL moved them
// (SDL's fullscreen toggle resizes its window), and logs the accessory's availability as it changes
extern "C" void tvout_tick(void) {
    if (!g_win || g_off) return;
    static Uint64 last;
    Uint64 now = SDL_GetTicks();
    if (now - last < 250) return;
    last = now;
    {  // the device's window and its safe area, logged as they change (iPhone Duo: outer / inner screen, folding)
        static CGRect was_b;
        static UIEdgeInsets was_i;
        if (!g_on_tv && g_game_view) {
            CGRect b = g_game_win.bounds;
            UIEdgeInsets i = g_game_view.safeAreaInsets;
            if (!CGRectEqualToRect(b, was_b) || !UIEdgeInsetsEqualToEdgeInsets(i, was_i)) {
                was_b = b, was_i = i;
                UIScreen *sc = g_game_win.screen;
                rt_log("[screen] window %.0fx%.0f pt @%.2f (screen %.0fx%.0f pt, mode %.0fx%.0f), safe area insets "
                       "top %.0f left %.0f bottom %.0f right %.0f\n",
                       b.size.width, b.size.height, g_game_view.contentScaleFactor, sc.bounds.size.width,
                       sc.bounds.size.height, sc.currentMode.size.width, sc.currentMode.size.height, i.top, i.left,
                       i.bottom, i.right);
            }
        }
    }
#if SDK_27_1
    if (@available(iOS 27.1, *)) {
        if (!g_on_tv && g_game_view) occlusion_keep_clear();
        else if (g_on_tv) {
            occlusion_forget();
            if (!UIEdgeInsetsEqualToEdgeInsets(g_game_win.rootViewController.additionalSafeAreaInsets, UIEdgeInsetsZero))
                g_game_win.rootViewController.additionalSafeAreaInsets = UIEdgeInsetsZero;  // (the TV: nothing covers it)
        }
    }
#endif
#if SDK_27
    if (@available(iOS 27.0, *)) {
        static int was = -1;
        UISceneAccessoryRegistration *r = g_reg;
        int av = r ? (r.available ? 1 : 0) : -1;
        if (av != was) { rt_log("[tv] external display accessory available: %s\n", av == 1 ? "yes" : av == 0 ? "no" : "-"); was = av; }
    }
#endif
    if (g_on_tv) {
        UIWindowScene *tv = g_tv_scene;
        CGFloat k = g_dev_scale;
        if (tv && tv.coordinateSpace.bounds.size.width > 0) k = g_px_w / tv.coordinateSpace.bounds.size.width;
        if (!tv || g_game_win.windowScene != tv || !CGRectEqualToRect(g_game_win.frame, tv.coordinateSpace.bounds) ||
            fabs(g_game_view.layer.contentsScale - k) > 0.001) {
            static int n;
            if (n++ < 20) rt_log("[tv] the game window drifted (scene %s, frame %.0fx%.0f, scale %.3f): put back\n",
                                 g_game_win.windowScene == tv ? "TV" : "other", g_game_win.frame.size.width,
                                 g_game_win.frame.size.height, g_game_view.layer.contentsScale);
            if (tv) {
                set_game_scale(k);
                if (g_game_win.windowScene != tv) g_game_win.windowScene = tv;
                g_game_win.frame = tv.coordinateSpace.bounds;
            }
            tv_route("check");
        }
    } else if (g_tv_scene) {
        tv_route("check");
    }
}

extern "C" float tvout_display_hz(void) { return g_on_tv ? g_tv_hz.load() : 0; }
extern "C" bool tvout_on(void) { return g_on_tv; }
// The render height cap on a TV, in units of 1080 lines (runtime/nvn/output_scale.c): an iPhone's GPU renders the
// TV's picture at most at 1080p and MetalFX scales it up; an iPad's renders at the TV's size (up to 4K). 0: no cap.
// RECOMP_TV_RENDER_LINES=<lines> overrides it (any device).
extern "C" float tvout_render_cap(void) {
    if (!g_on_tv) return 0;
    static float env = -1;
    if (env < 0) env = getenv("RECOMP_TV_RENDER_LINES") ? (float)atof(getenv("RECOMP_TV_RENDER_LINES")) / 1080.0f : 0;
    if (env > 0) return env;
    return g_is_phone ? 1.0f : 0;
}

extern "C" void ui_window_pixels(SDL_Window *w, int *pw, int *ph) {
    if (w && w == g_win && g_on_tv && g_px_w > 0) { *pw = g_px_w, *ph = g_px_h; return; }
    SDL_GetWindowSizeInPixels(w, pw, ph);
}

#else  // ------------------------------------------------------------------ other platforms

extern "C" void tvout_init(SDL_Window *) {}
extern "C" void tvout_tick(void) {}
extern "C" float tvout_display_hz(void) { return 0; }
extern "C" bool tvout_on(void) { return false; }
extern "C" float tvout_render_cap(void) { return 0; }
extern "C" int tvout_reserved(float (*)[4], int, float *, float *) { return -1; }
extern "C" void ui_window_pixels(SDL_Window *w, int *pw, int *ph) { SDL_GetWindowSizeInPixels(w, pw, ph); }

#endif

// pixels per window point (SDL_GetWindowPixelDensity, but the TV's real pixels when the game is on one)
extern "C" float ui_window_density(SDL_Window *w) {
    int ww = 0, wh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(w, &ww, &wh);
    ui_window_pixels(w, &pw, &ph);
    return ww > 0 && pw > 0 ? (float)pw / (float)ww : SDL_GetWindowPixelDensity(w);
}
