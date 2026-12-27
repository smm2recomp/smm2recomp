// On-screen controller for touch-only devices (iPad, iPhone): a left stick, A/B/X/Y, L/R/ZL/ZR, Plus/Minus and a
// button that opens the overlay menu, drawn over the game with Dear ImGui (runtime/ui/menu.mm calls touchpad_draw).
// A finger that lands on one of them belongs to the controller until it lifts (it may slide between buttons); every
// other finger goes on to the console's touch screen (runtime/hle/touch.c), which the Course Maker is made for. The
// small button in the top left corner hides / shows the controller (it stays hidden while a gamepad is connected).
// When the picture has bars beside it (Screen fit Fit / Zoom on a screen that isn't 16:9: the iPad's 4:3, the iPhone
// Duo's inner display, an ultrawide window) and they are big enough, the controller is laid out inside them, scaled
// to fit and never over the picture (#151); otherwise (16:9, Fill, thin bars, the setting off, the Native view setting
// on) it is drawn over the game as before. A finger that lands in a bar but on no control then does nothing (it would touch the screen's edge).
// Plain C++ (no Objective-C): the Vulkan builds compile it too; it shows there once a touch screen is touched.
#include <SDL3/SDL.h>
#include <math.h>
#include <atomic>

#include "imgui.h"

extern "C" {
#include "../settings.h"
void input_game_visible(float out[4]);  // runtime/hle/touch.c: the picture's part of the window (fractions)
}

extern "C" void menu_toggle(void);                // runtime/ui/menu.mm
extern "C" void menu_fps_flash(void);             // runtime/ui/menu.mm: a tap's frame rate
extern "C" bool menu_input_captured(void);        // runtime/ui/menu.mm: menu or name entry up (it takes the touches)
extern "C" bool input_gamepad_connected(void);    // runtime/hle/input.c
extern "C" void ui_window_pixels(SDL_Window *w, int *pw, int *ph);  // runtime/ui/tvout_ios.mm (a TV's real pixels)

enum { B_A = 0, B_B, B_X, B_Y, B_L = 6, B_R, B_ZL, B_ZR, B_PLUS, B_MINUS };  // nn::hid button bits (input.c BTN_*)
enum { C_STICK = 1, C_BUTTON, C_MENU, C_TOGGLE };

struct Control { int kind, bit; float x, y, r; const char *label; };  // x, y, r in units of the screen's height
// (x < 0: from the right edge). Landscape, laid out for 4:3 (iPad) to 19.5:9 (iPhone).
static const Control CONTROLS[] = {
    {C_STICK, -1, 0.20f, 0.74f, 0.13f, ""},
    {C_BUTTON, B_A, -0.10f, 0.72f, 0.055f, "A"},
    {C_BUTTON, B_B, -0.20f, 0.84f, 0.055f, "B"},
    {C_BUTTON, B_X, -0.20f, 0.60f, 0.055f, "X"},
    {C_BUTTON, B_Y, -0.30f, 0.72f, 0.055f, "Y"},
    {C_BUTTON, B_L, 0.08f, 0.40f, 0.05f, "L"},
    {C_BUTTON, B_ZL, 0.08f, 0.26f, 0.05f, "ZL"},
    {C_BUTTON, B_R, -0.08f, 0.40f, 0.05f, "R"},
    {C_BUTTON, B_ZR, -0.08f, 0.26f, 0.05f, "ZR"},
    {C_BUTTON, B_MINUS, 0.30f, 0.06f, 0.035f, "-"},
    {C_BUTTON, B_PLUS, -0.30f, 0.06f, 0.035f, "+"},
    {C_MENU, -1, -0.06f, 0.06f, 0.035f, "="},
    {C_TOGGLE, -1, 0.06f, 0.06f, 0.035f, ""},
};
static const int NCONTROLS = sizeof CONTROLS / sizeof *CONTROLS;

// The window's safe area (iPhone: the notch / Dynamic Island in landscape): left and right insets in pixels, kept by
// the UI thread (safe-area events, touches) for both threads. The controls keep clear of them.
static std::atomic<float> g_inset_l{0}, g_inset_r{0};
static void update_insets(SDL_Window *win) {
    SDL_Rect safe;
    int ww = 0, wh = 0, pw = 0, ph = 0;
    if (!win || !SDL_GetWindowSafeArea(win, &safe) || !SDL_GetWindowSize(win, &ww, &wh) || ww <= 0) return;
    ui_window_pixels(win, &pw, &ph);
    float k = (float)pw / (float)ww;
    g_inset_l = (float)safe.x * k, g_inset_r = (float)(ww - safe.x - safe.w) * k;
}

// The parts of the screen the device covers, when it says (iOS 27.1+: tvout_ios.mm; -1 otherwise): a control keeps
// clear of a region level with it only, not of the whole side iOS's safe area gives up for it (the iPhone Duo's outer
// screen: a corner covered, a left inset the corner's width down the whole edge, so the left controls sat well in
// from the edge while the right ones hugged it). No region reported: the safe area's insets, as before.
extern "C" int tvout_reserved(float (*out)[4], int max, float *vw, float *vh);  // runtime/ui/tvout_ios.mm
static float side_inset(bool right, float y, float r, float w, float h) {
    float occ[8][4], vw = 0, vh = 0;
    int n = tvout_reserved(occ, 8, &vw, &vh);
    if (n <= 0 || vw <= 0 || vh <= 0) return right ? g_inset_r.load() : g_inset_l.load();
    float kx = w / vw, ky = h / vh, m = 0.01f * h, reach = r * 1.25f + m, in = 0;  // (1.25: the touch radius, hit())
    for (int i = 0; i < n; i++) {
        float x0 = occ[i][0] * kx, y0 = occ[i][1] * ky, x1 = x0 + occ[i][2] * kx, y1 = y0 + occ[i][3] * ky;
        if (y1 <= y - reach || y0 >= y + reach) continue;  // (not level with the control)
        if (!right && x0 < 0.5f * w) in = fmaxf(in, x1 + m);
        if (right && x1 > 0.5f * w) in = fmaxf(in, w - x0 + m);
    }
    return in;
}
static float cx(const Control &c, float w, float h) {
    float y = c.y * h, r = c.r * h;
    return c.x < 0 ? w - side_inset(true, y, r, w, h) + c.x * h : side_inset(false, y, r, w, h) + c.x * h;
}

// Where each control is now, in window pixels (centre, radius), and whether the bar layout is in use
struct Placed { float x, y, r; };
struct Layout { Placed p[sizeof CONTROLS / sizeof *CONTROLS]; bool bars; float gx0, gy0, gx1, gy1; };

// Top and bottom bars (the picture is wider than the screen's shape): shoulders, +/-, menu and show/hide in a row
// in the top bar, the stick and A/B/X/Y in the bottom one. Side bars (a wide window): a column each side. Needs the
// bars at 8% of the height (top / bottom: the iPhone Duo's inner display has 10%, a 4:3 iPad 12.5%) or 22% (sides).
static bool bar_layout(float w, float h, float il, float ir, float g[4], Placed *p) {
    const float T = g[1], B = h - g[3], L = g[0] - il, R = w - g[2] - ir;
    if (T >= 0.08f * h && B >= 0.08f * h) {
        float rt = fminf(0.05f * h, 0.4f * T), yt = T * 0.5f, step = rt * 2.5f;
        // left of the top bar: show/hide, ZL, L, Minus; right: menu, ZR, R, Plus (from the corners in)
        const int left[] = {12, 6, 5, 9}, right[] = {11, 8, 7, 10};
        for (int k = 0; k < 4; k++) {
            p[left[k]] = {il + rt * 1.3f + k * step, yt, rt};
            p[right[k]] = {w - ir - rt * 1.3f - k * step, yt, rt};
        }
        float yb = h - B * 0.5f;
        float rs = fminf(0.13f * h, 0.46f * B);
        p[0] = {il + rs * 1.35f, yb, rs};  // the stick
        // A/B/X/Y: the Switch's diamond unrolled into the bar (a diamond that fits a bar's height has small buttons):
        // Y, X (up), B (down), A from left to right - Y and A at the sides, X above B as on the controller
        float rb = fminf(0.055f * h, 0.40f * B), off = fmaxf(0.0f, 0.5f * B - rb * 1.05f), s = rb * 2.15f;
        float x0 = w - ir - rb * 1.3f - 3 * s;
        p[4] = {x0, yb, rb};              // Y
        p[3] = {x0 + s, yb - off, rb};    // X
        p[2] = {x0 + 2 * s, yb + off, rb}; // B
        p[1] = {x0 + 3 * s, yb, rb};      // A
        return true;
    }
    if (L >= 0.22f * h && R >= 0.22f * h) {
        float xl = il + L * 0.5f, xr = w - ir - R * 0.5f;
        float rt = fminf(0.05f * h, 0.3f * fminf(L, R)), step = rt * 2.6f, y0 = rt * 1.3f;
        const int left[] = {12, 9, 6, 5}, right[] = {11, 10, 8, 7};  // (show/hide, Minus, ZL, L | menu, Plus, ZR, R)
        for (int k = 0; k < 4; k++) {
            p[left[k]] = {xl, y0 + k * step, rt};
            p[right[k]] = {xr, y0 + k * step, rt};
        }
        float rs = fminf(0.13f * h, 0.42f * L);
        p[0] = {xl, fminf(0.74f * h, h - rs * 1.4f), rs};
        float rb = fminf(0.055f * h, R / 5.0f), d = rb * 1.45f;
        float yc = fminf(0.72f * h, h - d - rb * 1.3f);
        p[1] = {xr + d, yc, rb};
        p[2] = {xr, yc + d, rb};
        p[3] = {xr, yc - d, rb};
        p[4] = {xr - d, yc, rb};
        return true;
    }
    return false;
}

static void layout(float w, float h, Layout *o) {
    float il = g_inset_l.load(), ir = g_inset_r.load(), g[4];
    input_game_visible(g);
    g[0] *= w, g[1] *= h, g[2] *= w, g[3] *= h;
    o->gx0 = g[0], o->gy0 = g[1], o->gx1 = g[2], o->gy1 = g[3];
    // (never while the Native view setting is on, SMM2's: the title and courses fill the window then and the 16:9
    // screens between them have bars, so the controls would jump between the bars and the picture from screen to
    // screen - they stay over the picture throughout, and a finger in a bar works them as anywhere else)
    o->bars = g_settings.touch_in_bars && !g_settings.native_view && bar_layout(w, h, il, ir, g, o->p);
    if (o->bars) return;
    for (int i = 0; i < NCONTROLS; i++) o->p[i] = {cx(CONTROLS[i], w, h), CONTROLS[i].y * h, CONTROLS[i].r * h};
}

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE) || defined(__ANDROID__)
static std::atomic<bool> g_touch_device{true};  // (iOS, Android: touch is the input there is)
#else
static std::atomic<bool> g_touch_device{false};  // set by the first finger
#endif
static std::atomic<bool> g_hidden{false};
static std::atomic<uint64_t> g_buttons{0};
static std::atomic<int32_t> g_lx{0}, g_ly{0};

// (LARECOMP_TOUCHPAD_SHOW=1, tests: shown with a gamepad connected too, e.g. the Simulator's, and on the desktop
// before any finger)
static bool force_shown(void) { static int f = -1; if (f < 0) f = getenv("LARECOMP_TOUCHPAD_SHOW") != NULL; return f; }
static bool shown(void) {
    return (g_touch_device.load() || force_shown()) && (force_shown() || !input_gamepad_connected()) && !menu_input_captured();
}
extern "C" bool touchpad_visible(void) {
    return (g_touch_device.load() || force_shown()) && (force_shown() || !input_gamepad_connected());
}
// How far down the window the top row of controls (show / hide, -, +, the menu) reaches, as a fraction of the window's
// height, while it is drawn over the picture and not hidden; 0 otherwise (hidden, a gamepad, the bar layout). SMM2's
// native view keeps the HUD it moves to the image's top edge below it (games/smm2/native_view.c).
extern "C" float touchpad_top_inset(void) {
    if (!touchpad_visible() || g_hidden.load()) return 0;
    float top = 0;
    for (int i = 0; i < NCONTROLS; i++)
        if (CONTROLS[i].y < 0.2f) top = fmaxf(top, CONTROLS[i].y + CONTROLS[i].r);
    return top + 0.01f;  // (a small margin)
}

// The fingers on the controller (UI thread only)
struct Finger { SDL_FingerID id; int control; };  // id 0: free
static Finger fingers[10];

static int hit(float px, float py, const Layout &l, bool hidden) {
    for (int i = 0; i < NCONTROLS; i++) {
        const Control &c = CONTROLS[i];
        if (hidden && c.kind != C_TOGGLE) continue;
        float dx = px - l.p[i].x, dy = py - l.p[i].y, r = l.p[i].r * (c.kind == C_STICK ? 1.3f : 1.25f);
        if (dx * dx + dy * dy <= r * r) return i;
    }
    return -1;
}

static void recompute(const Layout &l, const float (*pos)[2]) {
    uint64_t b = 0;
    int32_t lx = 0, ly = 0;
    for (int i = 0; i < 10; i++) {
        if (!fingers[i].id || fingers[i].control < 0) continue;
        const Control &c = CONTROLS[fingers[i].control];
        if (c.kind == C_BUTTON) b |= 1ull << c.bit;
        if (c.kind == C_STICK) {
            const Placed &q = l.p[fingers[i].control];
            float dx = (pos[i][0] - q.x) / q.r, dy = (pos[i][1] - q.y) / q.r;
            float m = sqrtf(dx * dx + dy * dy);
            if (m > 1) dx /= m, dy /= m;
            lx = (int32_t)(dx * 32767), ly = (int32_t)(-dy * 32767);
        }
    }
    g_buttons = b, g_lx = lx, g_ly = ly;
}

// UI thread: true when the event was the controller's (the touch screen and the game's other input don't see it)
extern "C" bool touchpad_handle_event(const SDL_Event *e) {
    if (e->type == SDL_EVENT_WINDOW_SAFE_AREA_CHANGED || e->type == SDL_EVENT_WINDOW_RESIZED) {
        update_insets(SDL_GetWindowFromID(e->window.windowID));
        return false;
    }
    if (e->type != SDL_EVENT_FINGER_DOWN && e->type != SDL_EVENT_FINGER_MOTION && e->type != SDL_EVENT_FINGER_UP &&
        e->type != SDL_EVENT_FINGER_CANCELED)
        return false;
    g_touch_device = true;
    static float pos[10][2];
    int w = 1, h = 1;
    SDL_Window *win = SDL_GetWindowFromID(e->tfinger.windowID);
    if (win) ui_window_pixels(win, &w, &h);
    if (e->type == SDL_EVENT_FINGER_DOWN) update_insets(win);
    float px = e->tfinger.x * w, py = e->tfinger.y * h;
    Layout l;
    layout((float)w, (float)h, &l);
    {   // a quick tap away from the touch controls flashes the frame rate (menu.mm menu_fps_flash); the touch itself
        // goes on to the game as before. Short (under 0.3 s) and still (under 3% of the height): drags, holds and the
        // Course Maker's painting strokes don't
        static SDL_FingerID tap_id;
        static Uint64 tap_t;
        static float tap_x, tap_y;
        if (e->type == SDL_EVENT_FINGER_DOWN) {
            bool on_control = shown() && !(l.bars && !(px < l.gx0 || px >= l.gx1 || py < l.gy0 || py >= l.gy1)) &&
                              hit(px, py, l, g_hidden.load()) >= 0;
            if (!on_control && !menu_input_captured()) tap_id = e->tfinger.fingerID + 1, tap_t = SDL_GetTicks(), tap_x = px, tap_y = py;
            else if (tap_id) tap_id = 0;  // (a second finger on a control: not a tap)
        } else if (tap_id == e->tfinger.fingerID + 1) {
            float d = 0.03f * h;
            if (fabsf(px - tap_x) > d || fabsf(py - tap_y) > d || SDL_GetTicks() - tap_t > 300 || e->type == SDL_EVENT_FINGER_CANCELED)
                tap_id = 0;
            else if (e->type == SDL_EVENT_FINGER_UP) {
                menu_fps_flash();
                tap_id = 0;
            }
        }
    }
    int slot = -1;
    for (int i = 0; i < 10; i++)
        if (fingers[i].id == e->tfinger.fingerID + 1) slot = i;
    if (e->type == SDL_EVENT_FINGER_DOWN) {
        if (slot >= 0 || !shown()) return false;
        // (in the bar layout only fingers in the bars are the controller's: the picture's are always the touch screen's)
        bool in_bar = px < l.gx0 || px >= l.gx1 || py < l.gy0 || py >= l.gy1;
        int c = l.bars && !in_bar ? -1 : hit(px, py, l, g_hidden.load());
        if (c < 0) return l.bars && !g_hidden.load() && in_bar;  // (the touch screen's; a miss in the bars: nobody's)
        for (int i = 0; i < 10 && slot < 0; i++)
            if (!fingers[i].id) slot = i;
        if (slot < 0) return true;
        if (CONTROLS[c].kind == C_MENU) { menu_toggle(); return true; }
        if (CONTROLS[c].kind == C_TOGGLE) { g_hidden = !g_hidden.load(); return true; }
        fingers[slot] = {e->tfinger.fingerID + 1, c};
    } else {
        if (slot < 0) return false;
        int ctl = fingers[slot].control;
        if (e->type == SDL_EVENT_FINGER_MOTION && !(ctl >= 0 && CONTROLS[ctl].kind == C_STICK)) {
            int c = hit(px, py, l, false);  // (slides between buttons; off them: released)
            fingers[slot].control = c >= 0 && CONTROLS[c].kind == C_BUTTON ? c : -1;
        }
        if (e->type != SDL_EVENT_FINGER_MOTION) fingers[slot] = {0, -1};
    }
    if (slot >= 0) pos[slot][0] = px, pos[slot][1] = py;
    recompute(l, pos);
    return true;
}

// The game's input (runtime/hle/input.c): what the controller holds now
extern "C" void touchpad_state(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    if (!shown()) { *buttons = 0, *lx = *ly = 0; return; }
    *buttons = g_buttons.load(), *lx = g_lx.load(), *ly = g_ly.load();
}

// Render thread, inside the overlay's ImGui frame: the controller over the game (w, h: the drawable in pixels)
extern "C" void touchpad_draw(float w, float h) {
    if (!shown()) return;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    ImFont *font = ImGui::GetFont();
    const ImU32 ring = IM_COL32(255, 255, 255, 120), fill = IM_COL32(20, 20, 20, 70), held = IM_COL32(255, 255, 255, 110),
                text = IM_COL32(255, 255, 255, 200);
    uint64_t b = g_buttons.load();
    bool hidden = g_hidden.load();
    Layout l;
    layout(w, h, &l);
    for (int i = 0; i < NCONTROLS; i++) {
        const Control &c = CONTROLS[i];
        if (hidden && c.kind != C_TOGGLE) continue;
        ImVec2 p(l.p[i].x, l.p[i].y);
        float r = l.p[i].r, t = fmaxf(2.0f, h * 0.003f);
        if (c.kind == C_STICK) {
            dl->AddCircleFilled(p, r, fill, 48);
            dl->AddCircle(p, r, ring, 48, t);
            ImVec2 k(p.x + g_lx.load() / 32767.0f * r * 0.6f, p.y - g_ly.load() / 32767.0f * r * 0.6f);
            dl->AddCircleFilled(k, r * 0.45f, g_lx.load() || g_ly.load() ? held : IM_COL32(255, 255, 255, 60), 32);
            continue;
        }
        bool on = c.kind == C_BUTTON && (b >> c.bit & 1);
        dl->AddCircleFilled(p, r, on ? held : fill, 32);
        dl->AddCircle(p, r, ring, 32, t);
        if (c.kind == C_TOGGLE) {  // (a little controller outline: show / hide)
            float s = r * 0.5f;
            dl->AddRect(ImVec2(p.x - s, p.y - s * 0.55f), ImVec2(p.x + s, p.y + s * 0.55f), text, s * 0.4f, 0, t);
            if (hidden) dl->AddLine(ImVec2(p.x - s, p.y + s), ImVec2(p.x + s, p.y - s), text, t);
            continue;
        }
        if (c.kind == C_MENU) {  // (three lines)
            for (int k = -1; k <= 1; k++)
                dl->AddLine(ImVec2(p.x - r * 0.45f, p.y + k * r * 0.3f), ImVec2(p.x + r * 0.45f, p.y + k * r * 0.3f), text, t);
            continue;
        }
        float size = r * (c.label[1] ? 0.8f : 1.0f);
        ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0, c.label);
        dl->AddText(font, size, ImVec2(p.x - ts.x * 0.5f, p.y - ts.y * 0.5f), text, c.label);
    }
}

#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#import <objc/message.h>
#import <objc/runtime.h>
// iPadOS's own Command shortcuts, Command-W (close the window) above all: SDL's view reads the keyboard through
// GameController and passes key presses on to UIKit only while typing, so the system never saw them. Presses made with
// Command held now go on up the responder chain as well (the game still gets the keys), and a closed window ends the
// app, as closing does other iPadOS apps.
static NSMutableSet<UIPress *> *g_cmd_presses;  // passed on at their start: their end goes too (UI thread)

static void pass_cmd_presses(id view, SEL sel, NSSet<UIPress *> *presses, UIPressesEvent *event, bool began) {
    NSMutableSet<UIPress *> *pass = [NSMutableSet set];
    for (UIPress *p in presses) {
        if (began) {
            if (p.key && (p.key.modifierFlags & UIKeyModifierCommand)) { [g_cmd_presses addObject:p]; [pass addObject:p]; }
        } else if ([g_cmd_presses containsObject:p]) {
            [g_cmd_presses removeObject:p];
            [pass addObject:p];
        }
    }
    if (!pass.count || SDL_TextInputActive(SDL_GetKeyboardFocus())) return;  // (typing: SDL passes them on itself)
    struct objc_super up = {view, [UIView class]};
    ((void (*)(struct objc_super *, SEL, id, id))objc_msgSendSuper)(&up, sel, pass, event);
}

__attribute__((constructor)) static void ios_system_shortcuts(void) {
    Class c = NSClassFromString(@"SDL_uikitview");
    if (!c) return;
    g_cmd_presses = [NSMutableSet set];
    const SEL sels[] = {@selector(pressesBegan:withEvent:), @selector(pressesEnded:withEvent:),
                        @selector(pressesCancelled:withEvent:)};
    for (int i = 0; i < 3; i++) {
        Method m = class_getInstanceMethod(c, sels[i]);
        if (!m) continue;
        SEL sel = sels[i];
        bool began = i == 0;
        IMP orig = method_getImplementation(m);
        method_setImplementation(m, imp_implementationWithBlock(^(id view, NSSet<UIPress *> *presses, UIPressesEvent *event) {
            ((void (*)(id, SEL, id, id))orig)(view, sel, presses, event);
            pass_cmd_presses(view, sel, presses, event, began);
        }));
    }
    [NSNotificationCenter.defaultCenter addObserverForName:UISceneDidDisconnectNotification object:nil queue:nil
                                                usingBlock:^(NSNotification *n) {
        if (![n.object isKindOfClass:UIWindowScene.class]) return;
        // (only the app's own window: a TV's scene goes when the TV is unplugged, runtime/ui/tvout_ios.mm)
        if (![((UIScene *)n.object).session.role isEqualToString:UIWindowSceneSessionRoleApplication]) return;
        fprintf(stderr, "[ios] the window was closed: quitting\n");
        exit(0);
    }];
}
#endif
