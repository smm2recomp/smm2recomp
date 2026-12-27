// In-game overlay menu built with Dear ImGui (Metal renderer on macOS, Vulkan elsewhere; input fed from SDL events).
//
// Threads: SDL events arrive on the main thread and are queued; the menu is laid out and drawn on the
// render thread inside backend_present, after the game image, into the same drawable.
#ifdef __APPLE__
#import <Metal/Metal.h>
#endif
#include <SDL3/SDL.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#include "../game.h"
#include <math.h>
#include <pthread.h>
#include <atomic>
#include <vector>

#include "imgui.h"
#include "option_rows.h"
#include "theme_draw.h"
#include "imgui_internal.h"  // (NavCursorVisible)
#include "osk.h"
#include "scroll_bounce.h"
#ifdef __APPLE__
#include "imgui_impl_metal.h"
#else
#include "imgui_impl_vulkan.h"
extern "C" bool vk_imgui_backend_init(void);  // runtime/nvn/vulkan/imgui_glue.cpp
extern "C" void vk_queue_lock(void);          // runtime/nvn/vulkan/device.c
extern "C" void vk_queue_unlock(void);
#endif

extern "C" {
#include "../game_rows.h"
#include "../hle.h"
#include "../settings.h"
#include "menu.h"
void input_reset(void);
void controls_bindings_draw(float scale);  // controls_ui.mm
int controls_player(void);  // (the player whose bindings it shows, 1-4)
void controls_order_draw(ImFont *big);  // (its Controller order page; big: the font of its boxes' numbers)
#include "../input_bind.h"
extern "C" {
#include "../nvn/shader_ahead.h"
#include "../hle/rumble.h"
}
extern "C" const char *menu_clipboard(void);  // (below: the system clipboard's text)
#include "../paths.h"
#include "../platform.h"
#include "../nvn/framegen.h"
#include "system_font.h"
#include "glyph_set.h"
}

// ------------------------------------------------------------------ state shared with the main thread
static std::atomic<bool> g_open{false};
static std::atomic<bool> g_text_busy{false};  // a text field / the on-screen keyboard has the keys (render thread: ui_text_busy)
static std::atomic<bool> g_want_fullscreen_apply{false};

struct QEvent {
    enum { KEY, ANALOG, MOUSE_POS, MOUSE_BUTTON, WHEEL, TEXT } kind;
    ImGuiKey key;
    bool down;
    float value, x, y;
    int button;
    bool touch;  // (mouse events SDL made up from a finger: SDL_TOUCH_MOUSEID)
    char text[32];
};
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
static std::vector<QEvent> q_events;
static float g_pixel_density = 1;
// pixels per point (the screen's density: 2 on a Retina Mac / iPad, about 2.5 on a Surface Duo) and the part of the
// window clear of a notch / the home indicator (pixels), from the main thread for the render thread
static std::atomic<float> g_display_scale{1};
static std::atomic<int> g_safe_x{0}, g_safe_y{0}, g_safe_w{0}, g_safe_h{0};
extern "C" float ui_window_density(SDL_Window *w);  // runtime/ui/tvout_ios.mm
extern "C" bool tvout_on(void);                     // runtime/ui/tvout_ios.mm: the game is on a TV

static void push(const QEvent &e) {
    pthread_mutex_lock(&q_lock);
    q_events.push_back(e);
    pthread_mutex_unlock(&q_lock);
}

bool menu_is_open(void) { return g_open.load(); }
static void set_open(bool open);
// The Online service page (runtime/ui/online_setup.mm) in place of the tabs: at a start while the game says the choice
// is still to make (menu_render, a couple of seconds in), and from the Online tab's first row
static std::atomic<bool> g_setup{false};
static bool g_setup_at_start;
static int g_setup_frames;  // (its first frames: the controller's cursor goes to its first row)
void online_setup_begin(bool at_start);
void online_setup_closed(void);
bool online_setup_page(float scale);
extern "C" void menu_online_setup_open(bool at_start) {
    online_setup_begin(at_start);
    g_setup_at_start = at_start, g_setup_frames = 0;
    g_setup = true;
    set_open(true);
}
extern "C" void menu_test_open(void) {
    set_open(true);
    if (getenv("LARECOMP_MENU_TAB")) { extern int g_tab_request_ext; g_tab_request_ext = atoi(getenv("LARECOMP_MENU_TAB")); }
}

void menu_tabs_focus(bool first_tab);
static void set_open(bool open) {
    if (open == g_open.load()) return;
    g_open.store(open);
    input_reset();  // nothing held while the menu had focus leaks into the game
    bind_capture_cancel();
    if (open) {
        menu_tabs_focus(false);  // the controller's cursor: on the open tab (the gold bar under the green tab)
    }
    // (game_mod_rows_hide: a game's secret settings rows go back to "set" / "not set")
    else {
        settings_save(), osk_cancel(), game_mod_rows_hide();
        g_text_busy = false;
        if (g_setup.exchange(false)) online_setup_closed();  // (closed with the Online service page up: "Later")
    }
}

static ImGuiKey key_from_scancode(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_UP: return ImGuiKey_UpArrow;
    case SDL_SCANCODE_DOWN: return ImGuiKey_DownArrow;
    case SDL_SCANCODE_LEFT: return ImGuiKey_LeftArrow;
    case SDL_SCANCODE_RIGHT: return ImGuiKey_RightArrow;
    case SDL_SCANCODE_RETURN: return ImGuiKey_Enter;
    case SDL_SCANCODE_KP_ENTER: return ImGuiKey_KeypadEnter;
    case SDL_SCANCODE_SPACE: return ImGuiKey_Space;
    case SDL_SCANCODE_TAB: return ImGuiKey_Tab;
    case SDL_SCANCODE_BACKSPACE: return ImGuiKey_Backspace;
    case SDL_SCANCODE_DELETE: return ImGuiKey_Delete;
    case SDL_SCANCODE_HOME: return ImGuiKey_Home;
    case SDL_SCANCODE_END: return ImGuiKey_End;
    case SDL_SCANCODE_PAGEUP: return ImGuiKey_PageUp;
    case SDL_SCANCODE_PAGEDOWN: return ImGuiKey_PageDown;
    case SDL_SCANCODE_LSHIFT: return ImGuiKey_LeftShift;
    case SDL_SCANCODE_RSHIFT: return ImGuiKey_RightShift;
    case SDL_SCANCODE_LCTRL: return ImGuiKey_LeftCtrl;
    case SDL_SCANCODE_RCTRL: return ImGuiKey_RightCtrl;
    case SDL_SCANCODE_LGUI: return ImGuiKey_LeftSuper;
    case SDL_SCANCODE_RGUI: return ImGuiKey_RightSuper;
    case SDL_SCANCODE_A: return ImGuiKey_A;
    case SDL_SCANCODE_C: return ImGuiKey_C;
    case SDL_SCANCODE_V: return ImGuiKey_V;
    case SDL_SCANCODE_X: return ImGuiKey_X;
    case SDL_SCANCODE_Z: return ImGuiKey_Z;
    case SDL_SCANCODE_Q: return ImGuiKey_Q;  // previous tab
    case SDL_SCANCODE_E: return ImGuiKey_E;  // next tab
    default: return ImGuiKey_None;
    }
}

// Nintendo layout: the right face button (A) confirms, the bottom one (B) goes back. Bindings don't reach the menus
// (input_bind.h: none can lock the player out), with one exception: A and B swapped onto the bottom and right buttons
// (bind_pad_a = south, bind_pad_b = east, the Xbox habit) swaps them here too, as the game does (issue #40). The
// bindings read are the first controller's player's: player 1's, or player 2's with "Controllers start at player 2"
// (bind_first_pad_player, as the button prompts). "A and B swapped in menus" (#84) then trades them again, as in the
// game's menus, so both confirm with the same button (bind_menu_ab_swapped).
extern "C" bool menu_ab_swapped(void) {  // (runtime/hle/input.c too: the Controller order page's confirm and back)
    const int16_t *t = bind_pad_table(bind_first_pad_player());
    return bind_menu_ab_swapped(t[BIND_A] == SDL_GAMEPAD_BUTTON_SOUTH && t[BIND_B] == SDL_GAMEPAD_BUTTON_EAST,
                                g_settings.menu_ab_swap, g_settings.pads_from_p2);
}
static ImGuiKey key_from_pad(Uint8 b) {
    bool sw = menu_ab_swapped();
    switch (b) {
    case SDL_GAMEPAD_BUTTON_EAST: return sw ? ImGuiKey_GamepadFaceRight : ImGuiKey_GamepadFaceDown;   // activate
    case SDL_GAMEPAD_BUTTON_SOUTH: return sw ? ImGuiKey_GamepadFaceDown : ImGuiKey_GamepadFaceRight;  // cancel / back
    case SDL_GAMEPAD_BUTTON_NORTH: return ImGuiKey_GamepadFaceUp;
    case SDL_GAMEPAD_BUTTON_WEST: return ImGuiKey_GamepadFaceLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return ImGuiKey_GamepadDpadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return ImGuiKey_GamepadL1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return ImGuiKey_GamepadR1;
    case SDL_GAMEPAD_BUTTON_START: return ImGuiKey_GamepadStart;
    case SDL_GAMEPAD_BUTTON_BACK: return ImGuiKey_GamepadBack;
    default: return ImGuiKey_None;
    }
}

// ---- software keyboard (runtime/hle/swkbd.c: the game's name entry etc.) --------------------------------------
// The game thread waits in menu_keyboard_run (re-presenting the last frame); this dialog takes the text: typed
// directly when the player last used a keyboard, an on-screen keyboard (d-pad + A, B deletes, Start / + OK) when
// they last used a controller.
static std::atomic<int> g_kbd{0};  // 1 open, 2 confirmed, 3 cancelled
static std::atomic<unsigned> g_kbd_seq{0};  // one more for each dialog (the name entry's characters start again)
static std::atomic<bool> g_last_pad{false};
static char g_kbd_text[400];  // (a comment: 75 characters of up to 4 bytes)
static char g_kbd_title[200];  // the game's header or guide text, if it gives one
static int g_kbd_max = 8;
static bool capturing() { return g_open.load() || g_kbd.load() == 1; }
// The on-screen controller's menu button (runtime/ui/touchpad.mm)
// A tap on the screen shows the frame rate for a few seconds (Settings > On screen > Tap for FPS; on by default on
// iPhone / iPad): touchpad.mm reports a short touch that wasn't on a touch control (it still goes to the game too);
// shown 2.5 s, then it fades over 1 s. Light: a counter per frame, and a small window only while it shows.
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#define TAP_FPS_DEFAULT true
#else
#define TAP_FPS_DEFAULT false
#endif
extern "C" float touchpad_top_inset(void);  // runtime/ui/touchpad.mm
extern "C" char g_window_shot_request[256];  // runtime/game_hooks.c (saved by the renderer)
static std::atomic<double> g_flash_at{-100};
static double g_flash_fps = 60;
extern "C" void menu_fps_flash(void) {
    if (g_settings.tap_fps) g_flash_at = SDL_GetTicksNS() / 1e9;
}
static float fps_flash_alpha(double now) {
    double t = now - g_flash_at.load();
    return t < 0 || t > 3.5 ? 0.0f : t < 2.5 ? 1.0f : (float)(3.5 - t);
}

extern "C" void menu_toggle(void) { set_open(!g_open.load()); }

// A notice over the game for a few seconds (bottom centre), from any thread: menu_notice(text, seconds)
static pthread_mutex_t notice_lock = PTHREAD_MUTEX_INITIALIZER;
static char notice_text[512];
static double notice_until;  // SDL_GetTicks seconds
extern "C" void menu_notice(const char *text, double seconds) {
    pthread_mutex_lock(&notice_lock);
    snprintf(notice_text, sizeof notice_text, "%s", text);
    notice_until = SDL_GetTicks() / 1000.0 + seconds;
    pthread_mutex_unlock(&notice_lock);
}
static bool notice_active(void) { return SDL_GetTicks() / 1000.0 < notice_until; }
extern "C" bool touchpad_visible(void);
extern "C" void touchpad_draw(float w, float h);
// The game gets no input while this is true (runtime/hle/input.c): menu or name entry up.
extern "C" bool menu_input_captured(void) { return capturing(); }

bool menu_handle_event(const SDL_Event *e) {
    static bool back_down, start_down;
    if (g_open.load() && bind_capture_event(e)) return true;  // Controls tab waiting for a new binding: it takes the press
    // its Controller order page: the controllers are its own (but Guide and Back + Start, the menu's open / close)
    if (g_open.load() && input_pad_order_event(e)) return true;
    if (e->type == SDL_EVENT_KEY_DOWN) g_last_pad = false;
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) g_last_pad = true;
    if (g_kbd.load() == 1 && e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) {  // Enter confirms, Esc cancels
        if (e->key.scancode == SDL_SCANCODE_RETURN || e->key.scancode == SDL_SCANCODE_KP_ENTER) { g_kbd = 2; return true; }
        if (e->key.scancode == SDL_SCANCODE_ESCAPE) { g_kbd = 3; return true; }
    }
    if (g_kbd.load() == 1 && e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e->gbutton.button == SDL_GAMEPAD_BUTTON_START) {
        g_kbd = 2;
        return true;
    }
    // typing (a text field, the on-screen keyboard, the name entry): keys are text, not menu shortcuts
    bool typing = g_kbd.load() == 1 || (g_open.load() && g_text_busy.load());
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (!e->key.repeat && (e->key.scancode == SDL_SCANCODE_F1 ||
                               ((e->key.scancode == SDL_SCANCODE_ESCAPE || e->key.scancode == SDL_SCANCODE_AC_BACK) &&
                                !g_open.load()))) {  // (AC_BACK: Android's Back)
            if (!typing) set_open(!g_open.load());  // (Esc with the menu open goes to ImGui below: it cancels a field)
            return true;
        }
        if (!e->key.repeat && (e->key.scancode == SDL_SCANCODE_F11 ||
                               (e->key.scancode == SDL_SCANCODE_RETURN && (e->key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI))) ||
                               (e->key.scancode == SDL_SCANCODE_F && (e->key.mod & SDL_KMOD_GUI) && (e->key.mod & SDL_KMOD_CTRL)))) {
            g_settings.fullscreen = !g_settings.fullscreen;
            g_want_fullscreen_apply.store(true);
            settings_save();
            return true;
        }
        /* fallthrough */
    case SDL_EVENT_KEY_UP: {
        if (!capturing()) return false;
        bool down = e->type == SDL_EVENT_KEY_DOWN;
        if (down && (e->key.scancode == SDL_SCANCODE_ESCAPE || e->key.scancode == SDL_SCANCODE_AC_BACK)) {  // Esc: back out of popups, else close
            QEvent q = {};
            q.kind = QEvent::KEY; q.key = ImGuiKey_Escape; q.down = true; push(q);
            q.down = false; push(q);
            return true;
        }
        {   // the modifiers as ImGui wants them (its shortcuts: Ctrl / Cmd+V paste, +C copy, +A select all, +Z undo)
            const SDL_Keymod m = e->key.mod;
            const struct { ImGuiKey k; bool on; } mods[] = {{ImGuiMod_Ctrl, (m & SDL_KMOD_CTRL) != 0},
                {ImGuiMod_Shift, (m & SDL_KMOD_SHIFT) != 0}, {ImGuiMod_Alt, (m & SDL_KMOD_ALT) != 0},
                {ImGuiMod_Super, (m & SDL_KMOD_GUI) != 0}};
            for (auto &md : mods) { QEvent q = {}; q.kind = QEvent::KEY; q.key = md.k; q.down = md.on; push(q); }
        }
        ImGuiKey k = key_from_scancode(e->key.scancode);
        if (k != ImGuiKey_None) { QEvent q = {}; q.kind = QEvent::KEY; q.key = k; q.down = down; push(q); }
        return true;
    }
    case SDL_EVENT_TEXT_INPUT:
        if (!capturing()) return false;
        { QEvent q = {}; q.kind = QEvent::TEXT; strlcpy(q.text, e->text.text, sizeof q.text); push(q); }
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        bool down = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        if (e->gbutton.button == SDL_GAMEPAD_BUTTON_BACK) back_down = down;
        if (e->gbutton.button == SDL_GAMEPAD_BUTTON_START) start_down = down;
        if (down && !typing && ((back_down && start_down) || e->gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE)) {
            set_open(!g_open.load());
            return true;
        }
        if (!capturing()) return false;
        ImGuiKey k = key_from_pad(e->gbutton.button);
        if (k != ImGuiKey_None) { QEvent q = {}; q.kind = QEvent::KEY; q.key = k; q.down = down; push(q); }
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (!capturing()) return false;
        float v = e->gaxis.value / 32767.0f;
        QEvent q = {};
        q.kind = QEvent::ANALOG;
        switch (e->gaxis.axis) {
        case SDL_GAMEPAD_AXIS_LEFTX:
            q.key = ImGuiKey_GamepadLStickLeft; q.value = v < -0.3f ? -v : 0; push(q);
            q.key = ImGuiKey_GamepadLStickRight; q.value = v > 0.3f ? v : 0; push(q);
            break;
        case SDL_GAMEPAD_AXIS_LEFTY:
            q.key = ImGuiKey_GamepadLStickUp; q.value = v < -0.3f ? -v : 0; push(q);
            q.key = ImGuiKey_GamepadLStickDown; q.value = v > 0.3f ? v : 0; push(q);
            break;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: q.key = ImGuiKey_GamepadL2; q.value = v; push(q); break;
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: q.key = ImGuiKey_GamepadR2; q.value = v; push(q); break;
        default: break;
        }
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION:
        if (!capturing()) return false;
        {
            QEvent q = {};
            q.kind = QEvent::MOUSE_POS; q.x = e->motion.x * g_pixel_density; q.y = e->motion.y * g_pixel_density;
            q.touch = e->motion.which == SDL_TOUCH_MOUSEID;
            push(q);
        }
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        if (!capturing()) return false;
        {
            QEvent q = {};
            q.kind = QEvent::MOUSE_BUTTON;
            q.button = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_RIGHT ? 1 : 2;
            q.down = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            q.touch = e->button.which == SDL_TOUCH_MOUSEID;
            push(q);
        }
        return true;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!capturing()) return false;
        { QEvent q = {}; q.kind = QEvent::WHEEL; q.x = e->wheel.x; q.y = e->wheel.y; q.touch = e->wheel.which == SDL_TOUCH_MOUSEID; push(q); }
        return true;
    default:
        return false;
    }
}

void menu_apply_window_requests(void *win) {
    SDL_Window *w = (SDL_Window *)win;
    g_pixel_density = ui_window_density(w);  // (runtime/ui/tvout_ios.mm: the TV's real pixels when on one)
    {
        float ds = SDL_GetWindowDisplayScale(w);
        g_display_scale = ds > 0 ? ds : g_pixel_density;
        SDL_Rect r;
        if (SDL_GetWindowSafeArea(w, &r)) {  // (points: in pixels for the render thread)
            g_safe_x = (int)(r.x * g_pixel_density), g_safe_y = (int)(r.y * g_pixel_density);
            g_safe_w = (int)(r.w * g_pixel_density), g_safe_h = (int)(r.h * g_pixel_density);
        }
    }
    // (Controls > Controller order: the controllers change players on this thread)
    input_pad_order_tick(g_open.load());
    rumble_tick();  // (the game's vibration to the controllers: runtime/hle/rumble.c)
    static bool text_input;
#if (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE) || defined(__ANDROID__)
    // (iOS, Android: text input brings up the system keyboard - only for a text field or the name entry, not the whole
    // menu)
    bool want_text = (g_open.load() && g_text_busy.load()) || (g_kbd.load() == 1 && !g_last_pad.load());
#else
    bool want_text = capturing();
#endif
    if (want_text != text_input) {
        if (want_text) SDL_StartTextInput(w);
        else SDL_StopTextInput(w);
        text_input = want_text;
    }
    static bool first = true;
    if (first || g_want_fullscreen_apply.exchange(false)) {
        first = false;
#if !(defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE) && !defined(__ANDROID__)  // (iOS, Android: always the whole screen)
        SDL_SetWindowFullscreen(w, g_settings.fullscreen);
#endif
    }
}

// ------------------------------------------------------------------ render thread
static bool g_inited;
static ImGuiContext *g_ctx;  // ours: the start screen (back to it after a reboot) has its own context
static ImFont *g_font, *g_font_big;
static ImFont *g_menu_font, *g_menu_font_big;  // the menu window (Baloo 2); everything else keeps g_font
static ImFont *g_nes_font, *g_nes_font_big;    // the NES theme's menu window: Press Start 2P (runtime/nes_font.c)
extern "C" const unsigned char g_nes_font_ttf[];
extern "C" const unsigned int g_nes_font_ttf_len;
// The name entry's Chinese, Japanese and Korean text (#99): g_font_big has the dialog's characters (glyph_set.h) merged
// in from the console's fonts, the ones the game draws the name with afterwards. keyboard_draw notes new characters,
// menu_render builds the atlas again before the next frame; without the fonts they stay '?', as before. A font is
// read only when the characters need it, in the order for the game's language (settings_language()), one per frame.
extern "C" uint8_t *pl_dump_font_ttf(unsigned type, size_t *len);  // runtime/hle/pl.c
static struct { uint8_t *ttf; size_t len; } g_cjk_font[CJK_FONTS];  // read when first needed, then kept
static bool g_cjk_tried[CJK_FONTS];
static int g_cjk_order[CJK_FONTS] = {0, 1, 2, 3, 4};  // (glyph_set.h: taken when a dialog opens)
static int g_cjk_built[CJK_FONTS] = {0, 1, 2, 3, 4};  // the order the atlas was last built in
static GlyphSet g_cjk;
static ImWchar g_cjk_ranges[2 * GLYPHS_MAX + 1];  // (the atlas reads them when it's built, not when the font is added)
static bool g_cjk_stale;  // characters were added since the atlas was built
static bool g_cjk_more;   // the last build lacks characters that a font not read yet may have
static int g_tab, g_tab_request = -2;  // (-2: no request; -1 is the Prelaunch tab)
static int g_focus_tab = -99;  // put the nav cursor on this tab next frame (-100: the selected one; -99: none)
static int g_focus_frames;
// The fonts are rasterised at the output's size (up to twice the 1080 p sizes), so text on an iPad or a 4K screen is
// as sharp as at 1080 p rather than a scaled-up 1080 p atlas
static float g_atlas_scale = 1;

// The start screen's Settings opening: the controller's cursor starts on the first tab the first time in a session,
// later on the tab that's selected
void menu_tabs_focus(bool first_tab) { g_focus_tab = first_tab ? -1 : -100, g_focus_frames = 0; }
int g_tab_request_ext = -1;

// ---- themes (Video tab > Theme; g_settings.theme). One palette per THEME_* in settings.h; to make another theme, add a
// row here and a name in settings.c g_theme_names (and bump N_THEMES).
typedef struct {
    ImVec4 window, child, popup;      // backgrounds: the menu window, its panes, drop-downs
    ImVec4 text, text_dim;            // text, and descriptions / disabled text
    ImVec4 frame, button, tab;        // resting fills of fields, buttons, tabs
    ImVec4 hover, active, pressed;    // hovered / selected-in-list / pressed
    ImVec4 tab_selected, tab_alt;     // the open tab; the tab under the controller's cursor
    ImVec4 line, muted;               // separators; the small section captions
    ImVec4 accent, accent_dim;        // titles, check marks, the cursor border; slider grab
    // shape (px at 1080 p, scaled with the window)
    float window_round, child_round, frame_round, tab_round;  // corner radii
    float window_border, frame_border;                        // outline widths of the menu window / fields (0: none)
    float row_round, row_border;                              // the option rows' corners; their outline width
    float row_notch;                                          // > 0: the rows' corners are steps of this size (NES.css)
    bool border_text;                                         // the window / field outline in the text colour, not the accent
} ThemePalette;

static const ThemePalette kThemes[N_THEMES] = {
    {   // Default: forest green with gold (the original look)
        /*window*/ {0.06f, 0.09f, 0.08f, 0.94f}, /*child*/ {0.09f, 0.13f, 0.11f, 0.85f}, /*popup*/ {0.07f, 0.10f, 0.09f, 0.98f},
        /*text*/ {0.96f, 0.94f, 0.88f, 1}, /*text_dim*/ {0.62f, 0.64f, 0.58f, 1},
        /*frame*/ {0.13f, 0.19f, 0.16f, 1}, /*button*/ {0.14f, 0.22f, 0.18f, 1}, /*tab*/ {0.12f, 0.18f, 0.15f, 1},
        /*hover*/ {0.15f, 0.36f, 0.25f, 1}, /*active*/ {0.19f, 0.45f, 0.31f, 1}, /*pressed*/ {0.21f, 0.50f, 0.34f, 1},
        /*tab_selected*/ {0.21f, 0.44f, 0.31f, 1}, /*tab_alt*/ {0.19f, 0.27f, 0.22f, 1},
        /*line*/ {0.30f, 0.36f, 0.30f, 1}, /*muted*/ {0.55f, 0.58f, 0.52f, 1},
        /*accent*/ {0.93f, 0.76f, 0.33f, 1}, /*accent_dim*/ {0.62f, 0.49f, 0.20f, 1},
        /*window_round*/ 14, /*child_round*/ 10, /*frame_round*/ 8, /*tab_round*/ 8,
        /*window_border*/ 0, /*frame_border*/ 0, /*row_round*/ 9, /*row_border*/ 1, /*row_notch*/ 0, /*border_text*/ false,
    },
    {   // NES: NES.css's dark container - #212529 panels with thick white 4 px borders, square edges, stepped corners on
        // the rows, and its palette: primary #209cee, success #4aa52e, warning #f7d51d / #e59400, disabled #adafbc
        /*window*/ {0.129f, 0.145f, 0.161f, 1}, /*child*/ {0.078f, 0.090f, 0.102f, 1}, /*popup*/ {0.129f, 0.145f, 0.161f, 1},
        /*text*/ {1, 1, 1, 1}, /*text_dim*/ {0.678f, 0.686f, 0.737f, 1},
        /*frame*/ {0.078f, 0.090f, 0.102f, 1}, /*button*/ {0.231f, 0.251f, 0.271f, 1}, /*tab*/ {0.231f, 0.251f, 0.271f, 1},
        /*hover*/ {0.125f, 0.612f, 0.933f, 1}, /*active*/ {0.063f, 0.553f, 0.878f, 1}, /*pressed*/ {0, 0.420f, 0.702f, 1},
        /*tab_selected*/ {0.290f, 0.647f, 0.180f, 1}, /*tab_alt*/ {0.125f, 0.612f, 0.933f, 1},
        /*line*/ {0.678f, 0.686f, 0.737f, 1}, /*muted*/ {0.678f, 0.686f, 0.737f, 1},
        /*accent*/ {1, 1, 1, 1}, /*accent_dim*/ {0.678f, 0.686f, 0.737f, 1},  // (white: no gold in this theme)
        /*window_round*/ 0, /*child_round*/ 0, /*frame_round*/ 0, /*tab_round*/ 0,
        /*window_border*/ 4, /*frame_border*/ 4, /*row_round*/ 0, /*row_border*/ 3, /*row_notch*/ 4, /*border_text*/ true,
    },
};

static const ThemePalette &theme_palette(void) {
    int t = g_settings.theme;
    return kThemes[t >= 0 && t < N_THEMES ? t : THEME_DEFAULT];
}

// The current theme's accent as packed colour (a = 0..255), for the option rows and the other files' hand-drawn bits
extern "C" uint32_t menu_accent(int a) { return ImGui::ColorConvertFloat4ToU32(ImVec4(theme_palette().accent.x, theme_palette().accent.y, theme_palette().accent.z, a / 255.0f)); }
extern "C" uint32_t menu_on_colour(void) { return ImGui::ColorConvertFloat4ToU32(theme_palette().tab_selected); }
extern "C" uint32_t menu_muted(void) { return ImGui::ColorConvertFloat4ToU32(theme_palette().muted); }
extern "C" float menu_row_round(void) { return theme_palette().row_round; }
extern "C" float menu_row_border(void) { return theme_palette().row_border; }
extern "C" float menu_row_notch(void) { return theme_palette().row_notch; }
static bool nes_theme(void) { return theme_palette().row_notch > 0; }   // (the pixel-art look: its own font, frame, icons)
static ImFont *menu_font(void) { return nes_theme() && g_nes_font ? g_nes_font : g_menu_font; }
static ImFont *menu_font_big(void) { return nes_theme() && g_nes_font_big ? g_nes_font_big : g_menu_font_big; }
extern "C" bool menu_theme_nes(void) { return nes_theme(); }
static ImVec4 accent_vec(void) { return theme_palette().accent; }

// The current theme (colours and shape, unscaled) into a style
static void theme_apply(ImGuiStyle &s) {
    const ThemePalette &p = theme_palette();
    s.WindowRounding = p.window_round; s.ChildRounding = p.child_round; s.FrameRounding = p.frame_round;
    s.GrabRounding = p.frame_round; s.TabRounding = p.tab_round; s.PopupRounding = p.frame_round;
    s.ScrollbarRounding = p.frame_round;
    s.WindowBorderSize = p.window_border; s.FrameBorderSize = p.frame_border; s.TabBarBorderSize = p.frame_border;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_Border] = p.border_text ? p.text : p.accent;
    c[ImGuiCol_WindowBg] = p.window;
    c[ImGuiCol_ChildBg] = p.child;
    c[ImGuiCol_PopupBg] = p.popup;
    c[ImGuiCol_Text] = p.text;
    c[ImGuiCol_TextDisabled] = p.text_dim;
    c[ImGuiCol_FrameBg] = p.frame;
    c[ImGuiCol_FrameBgHovered] = p.hover;
    c[ImGuiCol_FrameBgActive] = p.active;
    c[ImGuiCol_Button] = p.button;
    c[ImGuiCol_ButtonHovered] = p.hover;
    c[ImGuiCol_ButtonActive] = p.pressed;
    c[ImGuiCol_Header] = p.hover;
    c[ImGuiCol_HeaderHovered] = p.active;
    c[ImGuiCol_HeaderActive] = p.pressed;
    c[ImGuiCol_Tab] = p.tab;
    c[ImGuiCol_TabHovered] = p.hover;
    c[ImGuiCol_TabSelected] = p.tab_selected;
    c[ImGuiCol_TabSelectedOverline] = p.accent;
    c[ImGuiCol_CheckMark] = p.accent;
    c[ImGuiCol_SliderGrab] = p.accent_dim;
    c[ImGuiCol_SliderGrabActive] = p.accent;
    c[ImGuiCol_NavCursor] = p.accent;
    c[ImGuiCol_Separator] = p.line;
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_WindowBg];
}

static void style_init(void) {
    ImGuiStyle &s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowPadding = ImVec2(28, 24); s.FramePadding = ImVec2(14, 8); s.ItemSpacing = ImVec2(14, 12);
    s.ScrollbarSize = 18;
    theme_apply(s);
}


// The atlas's fonts, from nothing: init, and fonts_rebuild when the name entry needs more characters. cjk: with the
// console's fonts, for g_cjk's characters, merged into g_font_big. true: they were (there is a font to merge into)
static bool fonts_build(bool cjk) {
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->Clear();
    g_font = g_font_big = g_menu_font = g_menu_font_big = g_nes_font = g_nes_font_big = NULL;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    char sys[1024];
    int face = 0;
    if (ui_system_font(sys, sizeof sys, &face)) {  // (system_font.mm: an existing file; a missing one asserts in ImGui)
        cfg.FontNo = face;
        g_font = io.Fonts->AddFontFromFileTTF(sys, 34 * g_atlas_scale, &cfg);
        if (g_font) g_font_big = io.Fonts->AddFontFromFileTTF(sys, 56 * g_atlas_scale, &cfg);
        LOG("[menu] font %s\n", sys);
    }
    bool merged = cjk && g_font_big;
    if (merged) {  // (right after the font they merge into; the first font that has a character draws it)
        ImFontConfig mc;
        mc.MergeMode = true;
        mc.FontDataOwnedByAtlas = false;
        mc.OversampleH = 1;
        mc.GlyphRanges = g_cjk_ranges;
        for (int k = 0; k < CJK_FONTS; k++) {
            int i = g_cjk_order[k];
            if (g_cjk_font[i].ttf)
                io.Fonts->AddFontFromMemoryTTF(g_cjk_font[i].ttf, (int)g_cjk_font[i].len, 56 * g_atlas_scale, &mc);
        }
    }
    // the menu window itself: Baloo 2 SemiBold, as on the start screen (shipped, OFL), at its Settings window's sizes; the
    // FPS counter, overlays and on-screen keyboard keep the fonts above
    char baloo[1024];
    if (const char *f = getenv("LARECOMP_MENU_FONT")) strlcpy(baloo, f, sizeof baloo);  // (test) another weight / face
    if (getenv("LARECOMP_MENU_FONT") || rt_resource("Baloo2-SemiBold.ttf", "third_party/fonts/Baloo2/Baloo2-SemiBold.ttf", baloo, sizeof baloo)) {
        g_menu_font = io.Fonts->AddFontFromFileTTF(baloo, 39 * g_atlas_scale, &cfg);
        g_menu_font_big = io.Fonts->AddFontFromFileTTF(baloo, 72 * g_atlas_scale, &cfg);
    }
    {   // the NES theme's pixel font (compiled in; crisp: no oversampling, pixel-snapped)
        ImFontConfig nc;
        nc.FontDataOwnedByAtlas = false;
        nc.OversampleH = nc.OversampleV = 1;
        nc.PixelSnapH = true;
        g_nes_font = io.Fonts->AddFontFromMemoryTTF((void *)g_nes_font_ttf, (int)g_nes_font_ttf_len, 20 * g_atlas_scale, &nc);
        g_nes_font_big = io.Fonts->AddFontFromMemoryTTF((void *)g_nes_font_ttf, (int)g_nes_font_ttf_len, 32 * g_atlas_scale, &nc);
    }
    if (!g_font) {  // (no font file: ImGui's own, at the menu's size rather than its 13 px)
        LOG("[menu] no system font: the built-in one\n");
        ImFontConfig d;
        d.SizePixels = 34 * g_atlas_scale;
        g_font = io.Fonts->AddFontDefault(&d);
    }
    if (!g_font_big) g_font_big = g_font;
    if (!g_menu_font || !g_menu_font_big) g_menu_font = g_font, g_menu_font_big = g_font_big;
    return merged;
}

// The next console font for the characters g_font_big lacks, each read once (the Korean one only for Hangul). false:
// none was left to read
static bool cjk_font_read(void) {
    bool hangul = false;
    for (int i = 0; i < g_cjk.n; i++)
        if (glyphs_hangul(g_cjk.cp[i]) && !g_font_big->FindGlyphNoFallback(g_cjk.cp[i])) hangul = true;
    for (int f; (f = glyphs_next_font(g_cjk_order, g_cjk_tried, hangul)) >= 0;) {
        g_cjk_tried[f] = true;
        if ((g_cjk_font[f].ttf = pl_dump_font_ttf((unsigned)f, &g_cjk_font[f].len))) return true;
    }
    return false;
}

// The characters g_font_big still lacks: a font not read yet may have them (g_cjk_more), or none can add them and
// they are never built for again (merged: false, the atlas was built without the console's fonts). The count
static int cjk_lacking(bool merged) {
    int missing = 0;
    for (int i = g_cjk.n - 1; i >= 0; i--) {
        uint16_t c = g_cjk.cp[i];
        if (g_font_big->FindGlyphNoFallback(c)) continue;
        missing++;
        if (merged && !glyphs_all_tried(g_cjk_tried, c)) g_cjk_more = true;
        else glyphs_fail(&g_cjk, c);
    }
    return missing;
}

// The name entry has characters the atlas lacks (keyboard_draw): the atlas and its texture again, with them. Only in
// menu_render before the backend's NewFrame, between two frames: every ImFont of the old atlas is gone after this.
#ifdef __APPLE__
static void fonts_rebuild(id<MTLDevice> dev) {
#else
static void fonts_rebuild(void) {
#endif
    g_cjk_stale = false;
    uint64_t t0 = SDL_GetTicks();
    bool any = false;
    for (int i = 0; i < CJK_FONTS; i++) any |= g_cjk_font[i].ttf != NULL;
    if (!any || g_cjk_more) {
        any |= cjk_font_read();  // (the first characters, or ones the last build lacked)
    } else if (!glyphs_same_order(g_cjk_order, g_cjk_built)) {  // (the language changed: its first font, if not read)
        bool hangul = false;
        for (int i = 0; i < g_cjk.n; i++) hangul |= glyphs_hangul(g_cjk.cp[i]);
        int f = glyphs_reorder_font(g_cjk_order, g_cjk_tried, hangul);
        if (f >= 0) g_cjk_tried[f] = true, g_cjk_font[f].ttf = pl_dump_font_ttf((unsigned)f, &g_cjk_font[f].len);
    }
    memcpy(g_cjk_built, g_cjk_order, sizeof g_cjk_built);
    g_cjk_more = false;
    if (!any) {  // (a source checkout started without the dump: the atlas stays as it is)
        static bool said;
        if (!said) said = true, LOG("[menu] no console font in fonts/: the name entry's other scripts stay ?\n");
        cjk_lacking(false);
        return;
    }
    ImGuiIO &io = ImGui::GetIO();
    glyphs_ranges(&g_cjk, g_cjk_ranges);
    bool merged = fonts_build(true);
    io.Fonts->Build();
    if (io.Fonts->TexHeight > 8192) {  // (more than every GPU takes: the atlas as it was at the start)
        LOG("[menu] fonts: %dx%d with %d cjk is too tall, built without them\n", io.Fonts->TexWidth,
            io.Fonts->TexHeight, g_cjk.n);
        merged = fonts_build(false);
        io.Fonts->Build();
    }
#ifdef __APPLE__
    ImGui_ImplMetal_DestroyFontsTexture();
    bool uploaded = ImGui_ImplMetal_CreateFontsTexture(dev);
#else
    vk_queue_lock();  // (it waits for the queue, then submits the upload: the present thread uses the queue too)
    bool uploaded = ImGui_ImplVulkan_CreateFontsTexture();
    vk_queue_unlock();
#endif
    if (!uploaded) LOG("[menu] fonts: uploading the %dx%d atlas failed\n", io.Fonts->TexWidth, io.Fonts->TexHeight);
    int n = g_cjk.n, missing = cjk_lacking(merged);
    if (g_cjk_more) g_cjk_stale = true;  // (the next font and the atlas again next frame: one read per frame)
    LOG("[menu] fonts rebuilt: %d cjk, %d missing, atlas %dx%d, %d ms\n", n, missing, io.Fonts->TexWidth,
        io.Fonts->TexHeight, (int)(SDL_GetTicks() - t0));
}

#ifdef __APPLE__
static void init(id<MTLDevice> dev) {
#else
static void init(void) {
#endif
    IMGUI_CHECKVERSION();
    g_ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_ctx);
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.IniFilename = NULL;
    // the system clipboard for the text fields (Ctrl / Cmd+V, and their Paste button: option_rows.mm)
    ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext *) -> const char * {
        return menu_clipboard();
    };
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext *, const char *t) { SDL_SetClipboardText(t); };
    fonts_build(false);
    style_init();
#ifdef __APPLE__
    ImGui_ImplMetal_Init(dev);
#else
    vk_imgui_backend_init();
#endif
    g_inited = true;
}

// Touch: the last pointer input was a finger (SDL's mice made up from touches; the iPhone / iPad from the start). The
// menu then has bigger rows, tabs and scrollbars, and a drag scrolls the page.
static bool g_touch_ui =
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    true;
#else
    false;
#endif
static float g_min_touch_px;  // a fingertip's row: 44 pt in pixels (menu_render, from the screen's density)
// What a pointer event says: on the iPhone / iPad always touch - iPadOS hands a pointer event over when the app comes
// back from another one, which turned the rows compact (the text fields lost their margins: owner, 2026-10-30)
static bool touch_layout(bool touch) {
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    (void)touch;
    return true;
#else
    return touch;
#endif
}

// The clipboard's text (kept until the next call: SDL's copy is freed), "" when there is none
extern "C" const char *menu_clipboard(void) {
    static char *last;
    SDL_free(last);
    last = SDL_HasClipboardText() ? SDL_GetClipboardText() : NULL;
    return last ? last : "";
}

static void drain_events(ImGuiIO &io) {
    pthread_mutex_lock(&q_lock);
    std::vector<QEvent> ev;
    ev.swap(q_events);
    pthread_mutex_unlock(&q_lock);
    for (const QEvent &q : ev) {
        switch (q.kind) {
        case QEvent::KEY: io.AddKeyEvent(q.key, q.down); break;
        case QEvent::ANALOG: io.AddKeyAnalogEvent(q.key, q.value > 0.1f, q.value); break;
        // A finger is a touch screen to ImGui: its press comes a frame after the move (there is no hover before a
        // tap), so a single tap selects a tab or a row (as a mouse's press, it came in the same frame as the jump to
        // the new spot, and the first tap often only moved there: tabs needed a double tap on the iPad)
        case QEvent::MOUSE_POS:
            io.AddMouseSourceEvent(q.touch ? ImGuiMouseSource_TouchScreen : ImGuiMouseSource_Mouse);
            io.AddMousePosEvent(q.x, q.y);
            g_touch_ui = touch_layout(q.touch);
            break;
        case QEvent::MOUSE_BUTTON:
            io.AddMouseSourceEvent(q.touch ? ImGuiMouseSource_TouchScreen : ImGuiMouseSource_Mouse);
            io.AddMouseButtonEvent(q.button, q.down);
            g_touch_ui = touch_layout(q.touch);
            break;
        case QEvent::WHEEL:
            io.AddMouseSourceEvent(q.touch ? ImGuiMouseSource_TouchScreen : ImGuiMouseSource_Mouse);
            io.AddMouseWheelEvent(q.x, q.y);
            break;
        case QEvent::TEXT: io.AddInputCharactersUTF8(q.text); break;
        }
    }
}

// Section header in the big font.
static void header(const char *t) {
    ImGui::PushFont(g_font_big);
    ImGui::TextColored(accent_vec(), "%s", t);
    ImGui::PopFont();
    ImGui::Separator();
    ImGui::Spacing();
}

static void hint(const char *t) {
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", t);
    ImGui::PopTextWrapPos();
}

// A row with a label on the left and a choice of options on the right (dpad left/right cycles).
// reserve: room kept free right of the combo (a button on the same line)
static bool choice(const char *label, int *value, const char *const *names, int n, float reserve = 0) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.45f);
    bool changed = false;
    ImGui::SetNextItemWidth(reserve > 0 ? -reserve : -1);
    if (ImGui::BeginCombo("##c", names[*value])) {
        for (int i = 0; i < n; i++) {
            if (ImGui::Selectable(names[i], i == *value)) { *value = i; changed = true; }
            if (i == *value) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemFocused() && !ImGui::IsPopupOpen("##c")) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
            *value = (*value + 1) % n; changed = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
            *value = (*value + n - 1) % n; changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

extern "C" void input_pads_reassign(void);  // runtime/hle/input.c

static bool toggle(const char *label, bool *v) {
    const char *names[] = {"Off", "On"};
    int i = *v;
    bool ch = choice(label, &i, names, 2);
    *v = i;
    return ch;
}

extern "C" void renderer_get_scale(float *sx, float *sy);
extern "C" bool game_native_view_supported(void);  // runtime/game_hooks.c: the game has a native view (SMM2)
extern "C" int input_pad_family(void);  // runtime/hle/input.c
extern "C" double output_scale_dynamic_factor(void);

// ---- the tabs' pages (owner, 2026-12-17, ~/.switchboard/share/menu-review/proposal.md): Game, Screen & Sound,
// Controls, Online, Mods, Advanced, and the bar under them (Resume, Restart game, Quit on the desktop). Every row has
// a plain name and a one-line hint; a tag says what a change needs ("Restart": the game restarted).
#if (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE) || defined(__ANDROID__)
#define MENU_MOBILE 1  // (iOS, Android: always the whole screen, no window, no keyboard shortcuts to tell)
#endif
static bool desktop(void) {
#ifdef MENU_MOBILE
    return false;
#else
    return true;
#endif
}

static void tab_game(void) {
    opt_begin("##game", ImGui::GetFontSize() / 34);
    opt_section("Game");
    {   // what the game is told the console's language is: its text follows this (runtime/settings.c)
        char autol[64];
        snprintf(autol, sizeof autol, "Auto (%s)", settings_language_name());
        const char *names[N_LANGUAGES];
        names[0] = autol;
        for (int i = 1; i < N_LANGUAGES; i++) names[i] = g_language_names[i];
        opt_tag("Restart");
        opt_hint("The game's text language.");
        if (opt_choice("Language", &g_settings.language, names, N_LANGUAGES, LANG_AUTO,
                       "The game's text language, as its own system setting. Auto: this device's language where the "
                       "game has it, else English. Applies when the game restarts (Restart game, below)."))
            settings_save();
    }
    opt_hint("Straight to the title screen when the game starts.");
    if (opt_toggle("Skip logos at start", &g_settings.skip_intro, false,
                   "Skips the opening logos and goes straight to the title screen when the game starts."))
        settings_save();
    opt_section("Where are the other settings?");
    opt_hint("100 Mario, quick retry, SMM1 features and co-op: the Mods tab.");
    if (opt_button("Mods", "100 Mario Challenge, quick retry, SMM1's features, co-op and the mods you add are on the "
                   "Mods tab."))
        g_tab_request = 2;
    opt_hint("The online service, its domain and token, the offline course pack.");
    if (opt_button("Online", "The online service (OpenCourse World or your own server), its domain and token, and the "
                   "offline course pack are on the Online tab."))
        g_tab_request = 3;
    opt_hint("Graphics, shaders, preload, word filter, version.");
    if (opt_button("Advanced", "Graphics, shader preparation, the FPS counter, reverb, course preloading, the word "
                   "filter, broken courses and the version are on the Advanced tab."))
        g_tab_request = 6;
    opt_end();
}

static void tab_screen(void) {
    opt_begin("##screen", ImGui::GetFontSize() / 34);
    opt_section("Picture");
#ifdef GAME_LA_SETTINGS  // (Link's Awakening's widened camera; nothing reads it in SMM2, which stays 16:9 with bars: #123)
    const char *aspects[] = {"Unlocked", "Original 16:9"};
    opt_choice("Aspect ratio", &g_settings.aspect, aspects, 2, ASPECT_UNLOCKED,
               "Unlocked: the view fills the window, so wider (or taller) windows show more of the island - up to "
               "ultrawide; houses and dungeons keep their framing. Original 16:9: the game's own framing, with bars.");
#endif
    {   // (#151: the iPhone Duo's inner display, an iPad, a 16:10 Mac: runtime/nvn/output_scale.c; ini screen_fit)
        const char *fits[] = {"Whole", "Zoom", "Fill"};
        opt_hint("For screens that aren't 16:9: bars, halfway, or cropped.");
        opt_choice("Picture fit", &g_settings.screen_fit, fits, N_FITS, FIT_FIT,
                   "For screens that aren't 16:9 (iPad, the Surface Duo's inner display, 16:10 Macs). Whole: the whole "
                   "picture, with black bars. Fill: no bars - the picture is enlarged to cover the screen (never "
                   "stretched) and its edges are cut off, so the HUD's corners and the Course Maker's side menus can "
                   "be cut. Zoom: halfway between the two.");
    }
    if (game_native_view_supported()) {  // (SMM2: games/smm2/native_view.c; ini native_view, as before)
        opt_hint("Courses in your screen's own shape instead of 16:9 with bars.");
        opt_toggle("Wide view (experimental)", &g_settings.native_view, false,
                   "For screens that aren't 16:9: the course is shown in your screen's own shape instead of a 16:9 "
                   "picture with bars - more of the course, nothing stretched (the Switch's view is always inside it). "
                   "All course play (any course, Endless and 100 Mario, local co-op) and the title screen; menus "
                   "and the Course Maker stay 16:9. Areas smaller than the view get bars on that side only. Picture "
                   "fit (Zoom / Fill) doesn't apply while it's showing. Always 16:9 in online multiplayer (every "
                   "player must see the same course) and in recordings, replays and the benchmark.");
        if (g_settings.native_view) {  // (games/smm2/native_view.c widescreen_bg_fill; ini bg_fill; hidden while off)
            const char *fills[] = {"Repeat", "Zoomed", "Mirrored"};
            opt_hint("Wide view: what fills the rows past a flat background's art.");
            opt_choice("Background fill", &g_settings.bg_fill, fills, N_BGFILL, BGFILL_ZOOM,
                       "Super Mario Bros., Super Mario Bros. 3 and Super Mario World backgrounds are drawn for the "
                       "Switch's 16:9 view, so the extra rows Wide view shows above or below them repeat the art. "
                       "Zoomed (the default): the background enlarged to the picture's height, its pixels kept even (its "
                       "sides cut off a little; it scrolls as fast as on the Switch). Repeat: as the game "
                       "draws it. Mirrored: the art "
                       "mirrored at its edge. Areas that stop low: see Top of low areas. New Super Mario Bros. U and "
                       "Super Mario 3D World backgrounds aren't changed.");
            const char *lows[] = {"Fade to black", "Show background"};
            opt_hint("Wide view: the rows above an area that stops low.");
            opt_choice("Top of low areas", &g_settings.low_area, lows, N_LOWAREA, LOWAREA_SHOW,
                       "Some areas (and title screens) stop low: on the Switch the view never goes above a line 14 "
                       "blocks up. Wide view shows the rows above that line. Show background (the default): they show the background, "
                       "filled as Background fill says (in New Super Mario Bros. "
                       "U and Super Mario 3D World: as the game draws it). Fade to black: they fade to black, as before.");
        }
    }
    opt_hint("The on-screen controller goes into the bars when they're big enough.");
    opt_toggle("Touch controls in the bars", &g_settings.touch_in_bars, true,
               "When the picture has black bars beside it (Picture fit Whole or Zoom on an iPad, the Surface Duo's "
               "inner display, an ultrawide screen) and they're big enough, the on-screen controller goes into them "
               "instead of over the game (while Wide view is on it's always over the game). Off: always over the game.");
    if (desktop()) {
        bool fs = g_settings.fullscreen;
        opt_hint("Also F11, Alt+Enter or Cmd+Ctrl+F.");
        if (opt_toggle("Full screen", &fs, false, "Fills the screen. Also: F11, Alt+Enter or Cmd+Ctrl+F.")) {
            g_settings.fullscreen = fs;
            g_want_fullscreen_apply.store(true);
        }
    }
    opt_section("Sound");
    float pct = roundf(g_settings.volume * 100);
    opt_hint("100% is the game's own level.");
    if (opt_slider("Volume", &pct, 0, 200, 5, 100, "%g%%",
                   "The game's volume. 100% is the game's own level; above it, louder."))
        g_settings.volume = pct / 100.0f;
    if (desktop()) {
        opt_hint("Silent while another window is in front.");
        opt_toggle("Mute in background", &g_settings.mute_in_background, false,
                   "Silences the game while its window is not in front (another app has focus, or it is minimized) or "
                   "the app is in the background. The game keeps running; the sound fades back when you return.");
    }
    opt_section("Menu");
    opt_hint("The look of this menu.");
    opt_choice("Menu style", &g_settings.theme, g_theme_names, N_THEMES, THEME_DEFAULT,
               "The colours of this menu. Default: forest green and gold. NES: the 8-bit look of NES.css - dark panels, thick white borders, square edges and stepped corners.\n\n"
               "Styled after https://nostalgic-css.github.io/NES.css/");
    opt_end();
}


// Mods: the game's own mods (runtime/game_rows.h game_mod_items: grouped, plain names, a hint each; or the switches as
// they come, game_mod_toggles), the mods the player added and GameBanana (runtime/ui/mods_page.mm). The tab shows only
// when a game has some.
typedef struct { const char *label, *desc; bool *value; bool def; } GameModToggle;
extern "C" int game_mod_toggles(const GameModToggle **out);
extern "C" void game_mod_toggles_changed(void);
typedef struct {
    const char *label, *desc;
    bool (*available)(void);
    void (*trigger)(int choice);
    const char *choice_label;
    const char *const *choices;
    int nchoices;
    const char *(*why)(void);  // greyed out: a few words on why (shown on the row; NULL or "": none)
} GameModTrigger;  // (runtime/game_hooks.c)
extern "C" int game_mod_triggers(const GameModTrigger **out);
extern "C" bool launcher_has_settings(void);   // runtime/ui/launcher.mm: the app's rows (desktop)
extern "C" bool online_rows_available(void);   // runtime/ui/online_rows.mm: the Online section (backend)
extern "C" void online_rows(void);
void mods_page(void);          // runtime/ui/mods_page.mm: the tab's pages (built-in, my mods, get mods)
bool mods_page_used_back(void);  // (B left a mod's page there: the menu stays open)
void mods_advanced_rows(void);   // ... the game's rows on the Advanced tab
void menu_close(void) { set_open(false); }
static void tab_mods(void) {
    opt_begin("##mods", ImGui::GetFontSize() / 34);
    mods_page();
    opt_end();
}

void online_page(void);  // runtime/ui/mods_page.mm: the online service, its fields, the course pack, app updates
static void tab_online(void) {
    opt_begin("##online", ImGui::GetFontSize() / 34);
    online_page();
    opt_end();
}

extern "C" void rt_request_reboot(int kind);  // runtime/main.c (RT_REBOOT_TITLE = 2: the start screen)
// "v0.5.3" and, in an app bundle (iOS, the macOS app), its build number: "v0.5.3 (330)"
#ifndef RECOMP_VERSION
#define RECOMP_VERSION "dev"  // (the Makefile passes the tag or git's description)
#endif
static const char *app_version(void) {
    static char v[64];
    if (!v[0]) {
        snprintf(v, sizeof v, "%s", RECOMP_VERSION);
#ifdef __APPLE__
        NSString *b = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleVersion"];
        if (b.length && ![b isEqualToString:@"1"]) snprintf(v + strlen(v), sizeof v - strlen(v), " (%s)", b.UTF8String);
#endif
    }
    return v;
}

static void tab_advanced(void) {
    opt_begin("##advanced", ImGui::GetFontSize() / 34);
    opt_section("Graphics");
    // display order -> RES_* (the ini / enum order predates the menu order)
    // (up to 4x: 7680 x 4320, 8K - more only ran out of GPU memory, and sat next to 75% in the list)
    // (Match display in the middle: left from it 75% / 50% / 25%, right Dynamic then 1x-4x; user 2026-10-11)
    static const char *res[] = {"25%", "50%", "75%", "Match display", "Dynamic", "1x", "2x", "3x", "4x"};
    static const int res_mode[] = {RES_Q25, RES_Q50, RES_Q75, RES_MATCH, RES_DYNAMIC, 1, 2, 3, 4};
    enum { RES_MATCH_AT = 3 };
    enum { NRES = sizeof res_mode / sizeof res_mode[0] };
    {
        int ri = RES_MATCH_AT;
        for (int i = 0; i < NRES; i++) if (res_mode[i] == g_settings.res_mode) ri = i;
        float sx, sy;
        renderer_get_scale(&sx, &sy);
        char d[400];
        int n = snprintf(d, sizeof d, "How sharp the 3D image is. Match display: your screen's own resolution. Dynamic: "
                                      "as sharp as your GPU keeps at full speed. 1x-4x: the Switch's 1080p times that. "
                                      "75%% / 50%% / 25%%: a share of the display, for slower machines.\n\nRendering at "
                                      "%.0f x %.0f.", 1920.0 * sx, 1080.0 * sy);
        if (g_settings.res_mode == RES_DYNAMIC)
            snprintf(d + n, sizeof d - n, " Dynamic: %.0f%% of the display right now.", output_scale_dynamic_factor() * 100);
        opt_hint("How sharp the game renders.");
        if (opt_choice("Internal resolution", &ri, res, NRES, RES_MATCH_AT, d, false)) g_settings.res_mode = res_mode[ri];
    }
    {   // each OS's own upscaler next to bilinear (UPSCALE_SHARP: MetalFX on macOS, AMD FSR 1 on Windows)
#ifdef __APPLE__
        static const char *ups[] = {"Bilinear", "MetalFX"};
        const char *ud = "How the image is scaled up to the window when it renders at a lower resolution. MetalFX: Apple's "
                         "upscaler, sharper. Bilinear: plain and soft.";
#else
        static const char *ups[] = {"Bilinear", "AMD FSR 1"};
        const char *ud = "How the image is scaled up to the window when it renders at a lower resolution. AMD FSR 1: "
                         "edge-aware upscaling and sharpening, sharper. Bilinear: plain and soft.";
#endif
        int ui = g_settings.upscaler == UPSCALE_BILINEAR ? 0 : 1;
        char udm[512];
        if (g_settings.res_mode == RES_MATCH) {  // (renders at the window's size: nothing to scale up)
            snprintf(udm, sizeof udm, "%s\n\nNot used at Match display: the game already renders at your display's resolution.", ud);
            ud = udm;
            opt_disable_next();
            opt_hint("Not used at Match display.");
        } else {
            opt_hint("How a lower resolution is scaled up.");
        }
        if (opt_choice("Upscaler", &ui, ups, 2, 1, ud)) g_settings.upscaler = ui ? UPSCALE_SHARP : UPSCALE_BILINEAR;
    }
    static const char *aa[] = {"Off", "SMAA"};
    opt_hint("Smooths jagged edges.");
    opt_choice("Anti-aliasing", &g_settings.antialias, aa, 2, AA_OFF,
               "Smooths jagged edges of the game image before it is scaled to the window. SMAA: finds the edges and "
               "blends only along them, so textures stay sharp. Most useful at a lower internal resolution.");
#if defined(__APPLE__)
    static const char *fg[] = {"Off", "120 fps", "120 fps (replay)"};
    int nfg = 3;
#else
    static const char *fg[] = {"Off", "120 fps"};
    int nfg = 2;
#endif
    opt_hint("A made-up frame between real ones, for 120 Hz screens.");
    opt_choice("Frame generation", &g_settings.frame_gen, fg, nfg, FRAMEGEN_OFF,
               "Adds a generated frame between each pair of real frames for 120 fps on 120 Hz displays (ProMotion, "
               "high-refresh monitors). The game itself still runs at 60. Adds a little input lag; fast motion may show "
               "small artifacts. Replay (experimental): the game draws the in-between frame itself, with everything "
               "where it was half a frame earlier - no artifacts from guessing, but more work for the GPU. Does "
               "nothing on a 60 Hz display.");
#ifndef __APPLE__  // (Vulkan's present mode, runtime/nvn/vulkan/device.c: Metal has no such choice)
    static const char *pacing[] = {"Low latency", "V-Sync"};
    opt_hint("Try Low latency if a busy desktop slows the game.");
    opt_choice("Frame pacing", &g_settings.present, pacing, 2, PRESENT_DEFAULT,
               "How finished frames reach the display. V-Sync: each frame waits for the display's next refresh, in "
               "order - the smoothest motion, and the default on Windows, where scrolling stuttered without it. Low "
               "latency: the newest frame is shown at each refresh, also without tearing, about a frame sooner; on "
               "some systems V-Sync lets a busy desktop slow the whole game down, so try this if it does.");
#endif
    {   // the shader compile-ahead (GitHub #37): how far it is, and the switch to let it run at full speed
        opt_section("Shaders");
        AheadStatus a = shader_ahead_status();
        char v[64];
        if (a.state == 2) snprintf(v, sizeof v, "Prepared");
        else if (a.state == 1) snprintf(v, sizeof v, "Preparing: %d so far", a.items);
        else snprintf(v, sizeof v, "Starts with the game");
        opt_hint("Prepared in the background, so effects don't hitch.");
        opt_action("Shader preparation", v,
                   "The game's shaders are prepared in the background while you play, so effects don't hitch the first "
                   "time they appear. It takes a few minutes the first time, and again after an update; until it's "
                   "done, the first time something appears it may hitch briefly. Once prepared, they're kept.");
        opt_tag("Next start");
        opt_hint("Every CPU core: sooner, but the game may stutter meanwhile.");
        opt_toggle("Prepare at full speed", &g_settings.ahead_fast, false,
                   "Prepares the shaders with every CPU core and without pausing for the game. It finishes much sooner "
                   "but can make the game stutter meanwhile: turn it on, wait at the title screen until Shader "
                   "preparation says Prepared, then turn it off if you like. From the next start.");
    }
    opt_section("On screen");
    opt_hint("The frame rate in the top right corner.");
    opt_toggle("Show FPS", &g_settings.show_fps, false, "Shows the frame rate in the top right corner.");
    opt_hint("A tap on the screen shows the frame rate for a few seconds.");
    opt_toggle("Tap for FPS", &g_settings.tap_fps, TAP_FPS_DEFAULT,
               "A quick tap on the screen, away from the touch controls, shows the frame rate in the top right corner "
               "for a few seconds. The tap still reaches the game as usual.");
    opt_hint("The app's memory use in the top right corner.");
    opt_toggle("Show memory use", &g_settings.show_memory, false,
               "Shows how much memory the app uses in the top right corner, once a second (on iPad and iPhone also how "
               "much iOS still allows before it closes the app).");
    opt_section("Sound");
    opt_hint("The game's reverb effect.");
    opt_toggle("Reverb", &g_settings.reverb, true, "The game's reverb effect.");
    opt_tag("Next movie");
    opt_hint("Sound in the game's movies.");
    opt_toggle("Movie sound", &g_settings.movie_audio, true,
               "Sound in the game's movies. Applies the next time a movie starts.");
#ifdef GAME_LA_SETTINGS  // (Link's Awakening's, from the runtime this one shares: nothing in other games)
    opt_toggle("Remove blur", &g_settings.blur_removal, false,
               "Turns off the tilt-shift blur at the top and bottom of the screen.");
    opt_toggle("Hide Hero Mode icon", &g_settings.hide_hero_icon, false,
               "Hides the Hero Mode emblem in the corner of the screen while playing a Hero Mode file.");
#endif
    mods_advanced_rows();  // (the game's technical switches, OpenCourse World's address, the game files)
    opt_section("About");
    opt_hint("Please include it in bug reports.");
    opt_action("Version", app_version(), "This program's version (and build number, in an app). Please include it "
               "in bug reports.", false);
    opt_end();
}

#include "../hle/stick_deadzone.h"
#include "../hle/rumble_mix.h"
extern "C" bool input_preview_stick(int player, int right, int32_t *x, int32_t *y);  // runtime/hle/input.c

// Controls > Sticks (#98): one of the sticks of the controller of the player picked above (controls_player, #100),
// live, in a square of -100..100 each way. The cross is the stick itself, the dot what the game gets (the stick past
// its dead zone), the circle the dead zone: a stick that drifts shows as a cross off the centre while nothing is
// touched, and is cured once the circle covers it. While the stick is inside its dead zone (stick_deadzone gives the
// game 0, 0) the dot, then at the centre, is red.
static void stick_preview(const char *label, int right, int pct) {
    float scale = ImGui::GetFontSize() / 34, side = 160 * scale;
    int32_t x = 0, y = 0;
    bool connected = input_preview_stick(controls_player(), right, &x, &y);
    int32_t dx = x, dy = y;
    stick_deadzone(&dx, &dy, pct);
    // (-32768 is -100 too; y is up, the screen's goes down)
    auto shown = [](int32_t raw) {
        long v = lround(raw * 100.0 / 32767);
        return (int)(v < -100 ? -100 : v > 100 ? 100 : v);
    };
    ImGui::BeginGroup();
    ImGui::TextUnformatted(label);
    ImGui::Dummy(ImVec2(side, side));
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(), c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    dl->AddRect(a, b, dim);
    // (the dead zone: lightly filled and outlined in the text's colour, so a small one shows under the cross too)
    if (pct > 0) {
        dl->AddCircleFilled(c, pct * side / 200, ImGui::GetColorU32(ImGuiCol_TextDisabled, 0.35f));
        dl->AddCircle(c, pct * side / 200, text, 0, 2 * scale);
    }
    if (connected) {
        bool dead = pct > 0 && !dx && !dy;
        ImVec2 raw(c.x + shown(x) * side / 200, c.y - shown(y) * side / 200);
        float arm = 8 * scale;
        dl->AddLine(ImVec2(raw.x - arm, raw.y), ImVec2(raw.x + arm, raw.y), text);
        dl->AddLine(ImVec2(raw.x, raw.y - arm), ImVec2(raw.x, raw.y + arm), text);
        dl->AddCircleFilled(ImVec2(c.x + shown(dx) * side / 200, c.y - shown(dy) * side / 200), (dead ? 6 : 4) * scale,
                            dead ? ImGui::GetColorU32(ImVec4(0.75f, 0.16f, 0.12f, 1)) : text);
        ImGui::Text("X %+d  Y %+d", shown(x), shown(y));
    } else {
        ImGui::TextDisabled("No controller");
    }
    ImGui::EndGroup();
}

static void tab_about(void) {
    if (input_pad_order_active()) {  // Controls > Controller order: its page, in place of the tab's rows
        header("Controller order");
        controls_order_draw(g_font_big);
        return;
    }
    opt_section("Buttons");
    {
        static const char *const fam[] = {"Nintendo", "Xbox", "PlayStation"};
        char autol[64];
        snprintf(autol, sizeof autol, "Auto (%s)", fam[input_pad_family() % 3]);
        const char *names[] = {autol, "Nintendo", "Xbox", "PlayStation"};
        opt_hint("Which button pictures the game shows.");
        if (opt_choice("Button icons", &g_settings.prompts, names, 4, PROMPTS_AUTO,
                       "The button pictures in the game's own prompts. Auto: the kind of the controller you use."))
            settings_save();
    }
    opt_hint("Keyboard and touch are player 1; controllers player 2 on.");
    if (opt_toggle("Controllers start at player 2", &g_settings.pads_from_p2, false,
                   "The keyboard and the on-screen controls are player 1, and every controller is the next player "
                   "(player 2, 3, 4), for local multiplayer with a keyboard and one controller. Off: the first "
                   "controller is player 1's too.")) {
        settings_save();
        input_pads_reassign();
    }
    opt_hint("In menus, the bottom button confirms (the Xbox habit).");
    if (opt_toggle("A and B swapped in menus", &g_settings.menu_ab_swap, false,
                   "In the game's menus and this one, a controller's A and B trade places from where they are bound: "
                   "with the default bindings the bottom button confirms and the right one goes back (the Xbox "
                   "habit). While playing a course they stay as set below. The title screen counts as a menu, and so "
                   "does the Course Maker while editing.")) {
        settings_save();
    }
    controls_bindings_draw(ImGui::GetFontSize() / 34);
    opt_section("Sticks");
    opt_hint("Raise it if the stick drifts.");
    if (opt_int("Left stick dead zone", &g_settings.stick_deadzone_l, 0, 30, 1, 0, "%d%%",
                "Ignores small left stick movement, on every controller. Raise it if the stick drifts.", "Off")) {
        settings_save();
    }
    opt_hint("Raise it if the stick drifts.");
    if (opt_int("Right stick dead zone", &g_settings.stick_deadzone_r, 0, 30, 1, 0, "%d%%",
                "Ignores small right stick movement, on every controller. Raise it if the stick drifts.", "Off")) {
        settings_save();
    }
    stick_preview("Left stick", 0, g_settings.stick_deadzone_l);
    ImGui::SameLine(0, 48 * (ImGui::GetFontSize() / 34));
    stick_preview("Right stick", 1, g_settings.stick_deadzone_r);
    hint("Cross: the stick. Dot: what the game gets. Circle: the dead zone.");
    opt_section("Rumble");
    opt_hint("The controller vibrates when the game does.");
    if (opt_toggle("Rumble", &g_settings.rumble, true,
                   "The game's vibration (a Switch controller's HD rumble) on your controllers' motors, for every "
                   "player. Controllers without rumble, the keyboard and touch don't vibrate.")) {
        settings_save();
    }
    {
        static const char *const names[RUMBLE_STRENGTHS] = {"Low", "Medium", "High"};
        if (!g_settings.rumble) opt_disable_next();
        opt_hint("How strongly the controllers vibrate.");
        if (opt_choice("Rumble strength", &g_settings.rumble_strength, names, RUMBLE_STRENGTHS, 1,
                       "How strongly the controllers vibrate. Low suits a controller with strong motors.", false))
            settings_save();
    }
    opt_section("This menu");
#ifdef MENU_MOBILE
    hint("Open or close it: the menu button at the top right, a controller's Home button, or Minus + Plus together. "
         "Switch tabs: L / R.");
#else
    hint("Open or close it: F1 or Esc, a controller's Home / Xbox / PlayStation button, or Back + Start. Switch tabs: "
         "L / R (Q / E). Back: B (Esc). Full screen: F11 or Alt+Enter.");
#endif
}


// Reboot (runtime/main.c): the game is gone - menu and name dialog close; the ImGui context stays.
RT_ON_RESET(menu_reset) {
    set_open(false);
    g_kbd = 0;
    osk_cancel();
    pthread_mutex_lock(&q_lock);
    q_events.clear();
    pthread_mutex_unlock(&q_lock);
}

static void keyboard_draw(ImGuiIO &io, float scale) {
    // A new dialog: just its own characters, the font order for the language the game is set to (from a change of it
    // until the game is restarted, the overlay's shapes can differ from the game's). Not was_open below: a reboot
    // with the dialog up (menu_reset) leaves it set
    static unsigned seq;
    if (seq != g_kbd_seq.load()) {
        seq = g_kbd_seq.load();
        glyphs_clear(&g_cjk);
        g_cjk_more = false;
        glyphs_font_order(settings_language(), g_cjk_order);
    }
    if (glyphs_scan(&g_cjk, g_kbd_text, g_kbd_title)) {  // (a ? this frame, drawn from the next)
        for (int i = 0; i < g_cjk.n; i++)
            if (!g_font_big->FindGlyphNoFallback(g_cjk.cp[i])) g_cjk_stale = true;  // (the atlas may have them all)
        // the language changed since the atlas was built: again in its order, for the shapes of shared characters
        if (!glyphs_same_order(g_cjk_order, g_cjk_built)) g_cjk_stale = true;
    }
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 120));
    float w = fminf(io.DisplaySize.x * 0.9f, 1100 * scale);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, 0), ImGuiCond_Always);
    ImGui::Begin("##kbd", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PushFont(g_font_big);
    ImGui::PushStyleColor(ImGuiCol_Text, accent_vec());
    // (no text from the game: a name entry - Link's, a course's - or a longer text, a Course World comment)
    ImGui::TextWrapped("%s", g_kbd_title[0] ? g_kbd_title : g_kbd_max <= 32 ? "Enter your name" : "Enter text");
    ImGui::PopStyleColor();
    ImGui::PopFont();
    static bool was_open, was_pad;
    bool pad = g_last_pad.load(), appearing = !was_open || pad != was_pad;  // (switching device: focus the new one)
    was_open = true, was_pad = pad;
    if (!pad) {  // keyboard: type straight into the field
        if (appearing) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        ImGui::PushFont(g_font_big);
        ImGui::InputText("##name", g_kbd_text, (size_t)(g_kbd_max * 4 + 1 < (int)sizeof g_kbd_text ? g_kbd_max * 4 + 1 : sizeof g_kbd_text),
                         ImGuiInputTextFlags_CallbackCharFilter,
                         [](ImGuiInputTextCallbackData *d) -> int { return d->EventChar < 0x20 ? 1 : 0; });
        ImGui::PopFont();
        // (the game's limit is in characters: cut at the character boundary after the last one, never inside one)
        int chars = 0;
        for (char *p = g_kbd_text; *p; p++) {
            if (((unsigned char)*p & 0xc0) == 0x80) continue;
            if (chars++ == g_kbd_max) { *p = 0; chars--; break; }
        }
        ImGui::TextDisabled("Enter  confirm      Esc  cancel      (%d / %d)", chars, g_kbd_max);
    } else {  // controller: on-screen keyboard (osk.mm, shared with our menus' text fields)
        int r = osk_keys(g_kbd_text, sizeof g_kbd_text, g_kbd_max, appearing, scale, g_font_big);
        if (r) g_kbd = r > 0 ? 2 : 3;  // (Start / + confirms in menu_handle_event too)
    }
    ImGui::End();
    if (g_kbd.load() != 1) was_open = false;
}

// (tests: games/smm2/mods/edit_ctl.c "kbd <text>") answer the open keyboard dialog with text
extern "C" void menu_kbd_test_answer(const char *text) {
    if (g_kbd.load() != 1) return;
    snprintf(g_kbd_text, sizeof g_kbd_text, "%s", text);
    g_kbd = 2;
}

// Game thread (runtime/hle/swkbd.c): show the dialog, re-present the last frame until it's answered.
// Returns 1 confirmed (out = text, UTF-8), 0 cancelled.
// The dialog's title for the next menu_keyboard_run (UTF-8; NULL or "": a name entry's or a text's own)
extern "C" void menu_keyboard_title(const char *title) { snprintf(g_kbd_title, sizeof g_kbd_title, "%s", title ? title : ""); }

extern "C" int menu_keyboard_run(const char *initial, int max_len, char *out, int cap) {
    extern void nvn_represent(void);  // runtime/nvn/objects.c
    snprintf(g_kbd_text, sizeof g_kbd_text, "%s", initial ? initial : "");
    g_kbd_max = max_len > 0 && max_len < (int)sizeof g_kbd_text / 4 ? max_len : 8;
    input_reset();
    g_kbd_seq++;
    g_kbd = 1;
    // (test) LARECOMP_KBD_AUTO=<text>: answer at once
    if (getenv("LARECOMP_KBD_AUTO")) { snprintf(g_kbd_text, sizeof g_kbd_text, "%s", getenv("LARECOMP_KBD_AUTO")); g_kbd = 2; }
    while (g_kbd.load() == 1 && !g_rt_unwind) {  // ~60 Hz (a reboot cancels)
        uint64_t t0 = SDL_GetTicks();
        nvn_represent();
        uint64_t dt = SDL_GetTicks() - t0;
        if (dt < 16) SDL_Delay((uint32_t)(16 - dt));
    }
    bool ok = g_kbd.load() == 2 && g_kbd_text[0];
    if (ok) snprintf(out, cap, "%s", g_kbd_text);
    g_kbd = 0;
    g_kbd_title[0] = 0;
    input_reset();
    return ok;
}

// The tab bar and its pages, into the current window: the in-game menu, and the start screen's Settings (in_game
// false: nothing of the game is loaded yet - the tabs that need it are greyed out; prelaunch: the start screen's own
// first tab, game files and fonts, drawn by launcher.mm).
static void tabs_body(float scale, bool in_game, void (*prelaunch)(float), float bar_h = 0) {
    // (id: the page; -1 = Prelaunch. Ids are the old ones where a tab stayed: LARECOMP_MENU_TAB and the code below.
    // 1, the old Audio tab, opens Screen & Sound; 9, the old Quit tab, Advanced: its rows are the bar now.)
    struct Tab { const char *name, *shrt; int id; bool on; };
    Tab tabs[12];
    int ntabs = 0;
    if (prelaunch) tabs[ntabs++] = {"Prelaunch", "Prelaunch", -1, true};
    const GameModToggle *mods;
    const GameModTrigger *triggers;
    const GameModRow *mrows;
    bool have_mods = game_mod_toggles(&mods) > 0 || game_mod_rows(&mrows) > 0 || game_mod_triggers(&triggers) > 0;
    bool have_online = online_rows_available() || launcher_has_settings();
    tabs[ntabs++] = {"Game", "Game", 5, true};
    tabs[ntabs++] = {"Screen & Sound", "Screen", 0, true};
    tabs[ntabs++] = {"Controls", "Controls", 8, true};
    if (have_online) tabs[ntabs++] = {"Online", "Online", 3, true};
    if (have_mods) tabs[ntabs++] = {"Mods", "Mods", 2, true};
    tabs[ntabs++] = {"Advanced", "More", 6, true};
    int cur = 0;  // g_tab / g_tab_request hold ids
    for (int i = 0; i < ntabs; i++) if (tabs[i].id == g_tab) cur = i;
    if (!tabs[cur].on) cur = 0;
    // L/R (or Q/E) switch tabs, skipping greyed-out ones (not while typing: Q / E are letters then, and the on-screen
    // keyboard has the controller)
    if (g_tab_request_ext >= 0) {
        g_tab_request = g_tab_request_ext == 1 ? 0 : g_tab_request_ext == 9 ? 6 : g_tab_request_ext;
        g_tab_request_ext = -1;
    }
    bool any_popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId), typing = ui_text_busy();
    static int focused_tab = -99;  // the tab the controller's cursor is on (from the frame before; -99: none)
    if (!any_popup && !typing) {
        int step = ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1
                 : ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false) ? -1 : 0;
        if (step) {
            int i = cur;
            do i = (i + step + ntabs) % ntabs; while (!tabs[i].on);
            g_tab_request = tabs[i].id;
            // the cursor on the tab bar goes along (left behind, A on it switched straight back; user 2026-10-11)
            if (focused_tab != -99) g_focus_tab = tabs[i].id, g_focus_frames = 0;
        }
    }
    // Down with the cursor on the tab bar: the page's first row (option rows; other pages keep ImGui's own pick)
    bool down_from_tab = focused_tab != -99 && ImGui::GetCurrentContext()->NavCursorVisible && !any_popup &&
                         (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown) ||
                          ImGui::IsKeyPressed(ImGuiKey_DownArrow));
    opt_focus_first(down_from_tab);
    // touch: taller, wider tabs, and the pages' buttons / combos too (a fingertip's size)
    bool touch = g_touch_ui;
    ImVec2 fp = ImGui::GetStyle().FramePadding;
    if (touch) fp = ImVec2(fp.x * 1.6f, fmaxf(fp.y * 2.2f, (g_min_touch_px - ImGui::GetFontSize()) * 0.5f));
    // the names whole when they all fit, else the short ones, then tighter: a tab's name is never cut short
    float avail = ImGui::GetContentRegionAvail().x, sp = ImGui::GetStyle().ItemInnerSpacing.x;
    auto width = [&](bool shrt, float padx) {
        float t = 0;
        for (int k = 0; k < ntabs; k++) t += ImGui::CalcTextSize(shrt ? tabs[k].shrt : tabs[k].name).x + 2 * padx + sp;
        return t;
    };
    bool shrt = width(false, fp.x) > avail;
    if (shrt && width(true, fp.x) > avail) fp.x = fmaxf(4, (avail - width(true, 0)) / (2 * ntabs));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, fp);
    int was_focused = focused_tab;
    if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_NoTabListScrollingButtons | ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (int k = 0; k < ntabs; k++) {
            const Tab &t = tabs[k];
            ImGuiTabItemFlags f = g_tab_request == t.id && t.on ? ImGuiTabItemFlags_SetSelected : 0;
            char lbl[64];
            snprintf(lbl, sizeof lbl, "%s###tab%d", shrt ? t.shrt : t.name, t.id);
            ImGui::BeginDisabled(!t.on);
            // focus (controller / keyboard): the tab lights up a little with a gold bar along its bottom, instead of
            // ImGui's outline (it sits 4 px outside the tab and the tab bar's clipping could cut its top off on macOS)
            // (focused_tab: from the frame before - colours go in before the tab is drawn)
            bool lit = focused_tab == t.id && ImGui::GetCurrentContext()->NavCursorVisible;
            ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
            if (lit) {
                ImGui::PushStyleColor(ImGuiCol_Tab, theme_palette().tab_alt);
                ImGui::PushStyleColor(ImGuiCol_TabHovered, theme_palette().tab_alt);
            }
            if (g_focus_tab == -1 && !prelaunch) g_focus_tab = tabs[0].id;  // (no Prelaunch in game: the first tab)
            // (-100: the open tab - the one asked for when a switch is on its way: g_tab is still the old one this frame)
            bool focus_here = g_focus_tab == t.id ||
                              (g_focus_tab == -100 && t.id == (g_tab_request != -2 && t.on ? g_tab_request : g_tab));
            bool open = ImGui::BeginTabItem(lbl, NULL, f);
            ImGui::PopStyleColor(lit ? 3 : 1);
            if (focus_here) {  // the controller's cursor starts on this tab (SetKeyboardFocusHere skips tabs: no tab stop)
                ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
                // (shown for a controller or the keyboard; a finger or the mouse opened it: no gold bar on a tab
                // that isn't the open one)
                ImGui::SetNavCursorVisible(g_last_pad.load() || !g_touch_ui);
                // a few frames: the page's child window appearing makes ImGui pick its first widget once it's laid out
                if (++g_focus_frames >= 4) g_focus_tab = -99, g_focus_frames = 0;
                else g_focus_tab = t.id;
            }
            if (lit) {
                ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                float h = 4 * scale > 2 ? 4 * scale : 2;
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x + 2, b.y - h), ImVec2(b.x - 2, b.y),
                                                          menu_accent(255));  // (the theme's accent)
            }
            if (ImGui::IsItemFocused()) focused_tab = t.id;
            else if (focused_tab == t.id) focused_tab = -99;
            ImGui::EndDisabled();
            if (open) {
                ImGui::PopStyleVar();  // (the pages keep the menu's own frame padding)
                if (touch)  // (the pages' own buttons and fields: a fingertip's 44 pt too - the bindings table)
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x * 1.6f,
                        fmaxf(ImGui::GetStyle().FramePadding.y * 2.2f, (g_min_touch_px - ImGui::GetFontSize()) * 0.5f)));
                g_tab = t.id;
                // (Controls > Controller order: left with its tab)
                if (t.id != 8 && input_pad_order_active()) input_pad_order_request(PAD_ORDER_CANCEL);
                ImGui::Spacing();
                ImGui::BeginChild("##page", ImVec2(0, -bar_h), ImGuiChildFlags_None, ImGuiWindowFlags_NavFlattened);
                menu_scroll_child();
                // Down from the tab bar, pages that aren't option rows (Prelaunch, Controls): their first control
                // (option-row pages: opt_focus_first)
                if (down_from_tab && (t.id == -1 || t.id == 8)) {
                    opt_focus_first(false);
                    ImGui::SetKeyboardFocusHere();
                    ImGui::SetNavCursorVisible(true);
                }
                switch (t.id) {
                case -1: prelaunch(scale); break;
                case 0: tab_screen(); break;
                case 2: tab_mods(); break;
                case 3: tab_online(); break;
                case 5: tab_game(); break;
                case 6: tab_advanced(); break;
                case 8: tab_about(); break;
                }
                static const char *scroll_test = getenv("LARECOMP_MENU_SCROLL");  // test hook: page scroll, 0..1
                if (scroll_test) {
                    ImGuiWindow *pw = ImGui::GetCurrentWindow();  // (the page's own rows scroll in their child)
                    ImGuiWindow *rows = pw->DC.ChildWindows.Size ? pw->DC.ChildWindows.back() : NULL;
                    if (rows && rows->ScrollMax.y > 0) ImGui::SetScrollY(rows, rows->ScrollMax.y * (float)atof(scroll_test));
                    else ImGui::SetScrollY(ImGui::GetScrollMaxY() * (float)atof(scroll_test));
                }
                ImGui::EndChild();
                if (touch) ImGui::PopStyleVar();
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, fp);
                ImGui::EndTabItem();
            }
        }
        // Up from the page onto the tab bar: the cursor on the open tab (ImGui picks the nearest, the first one)
        if (was_focused == -99 && focused_tab != -99 && focused_tab != g_tab && g_tab_request == -2 &&
            ImGui::GetCurrentContext()->NavCursorVisible)
            g_focus_tab = g_tab, g_focus_frames = 0;
        g_tab_request = -2;
        opt_focus_first(false);  // (a page without option rows: nothing took it)
        ImGui::EndTabBar();
    }
    ImGui::PopStyleVar();
}

// The bar under the tabs, in the game: Resume, Restart game, and on the desktop Quit (to the start screen or the
// desktop; there is no start screen on iOS). Restart and Quit ask first: progress since the last save is lost.
static float bar_height(void) {
    return fmaxf(ImGui::GetFontSize() * 1.9f, g_touch_ui ? g_min_touch_px : 0) + ImGui::GetStyle().ItemSpacing.y * 2;
}
static bool bar_button(const char *label, ImVec4 fill, float h) {
    ImGui::PushStyleColor(ImGuiCol_Button, fill);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetFontSize() * 0.8f, (h - ImGui::GetFontSize()) * 0.5f));
    bool b = ImGui::Button(label);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    return b;
}
static bool bottom_bar(float h) {  // (true: B / Esc went to it - cancelled a question - and doesn't close the menu)
    static int ask;  // 0: the buttons; 1: restart?; 2: quit where?
    bool used = false;
    if (ask && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        ask = 0, used = true;
    float bh = h - ImGui::GetStyle().ItemSpacing.y * 2;
    ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y * 0.5f));
    const ImVec4 green = theme_palette().tab_selected, plain = theme_palette().button, red = ImVec4(0.55f, 0.18f, 0.14f, 1);
    float sp = ImGui::GetStyle().ItemSpacing.x;
    auto note = [&](const char *t) {  // (a line of text after the buttons, when it fits on the bar)
        float top = ImGui::GetItemRectMin().y, right = ImGui::GetItemRectMax().x;
        float room = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x - right - sp;
        if (ImGui::CalcTextSize(t).x > room) return;
        (void)top;
        ImGui::SameLine();  // (the line's text baseline is the buttons': centred on them)
        ImGui::TextDisabled("%s", t);
    };
    bool start_screen = launcher_has_settings();  // (desktop: the start screen exists)
    if (ask == 0) {
        if (bar_button("Resume", green, bh)) set_open(false), ask = 0;
        ImGui::SameLine();
        if (bar_button("Restart game", plain, bh)) ask = 1;
        if (desktop()) {
            ImGui::SameLine();
            if (bar_button("Quit...", plain, bh)) ask = 2;
        }
        note(g_touch_ui ? "Tap a name to read more" : "Click a name to read more");
    } else if (ask == 1) {
        if (bar_button("Yes, restart", red, bh)) {
            settings_save();
            rt_request_reboot(1 /* RT_REBOOT_GAME */);
            set_open(false);
            ask = 0;
        }
        ImGui::SameLine();
        if (bar_button("Cancel", plain, bh)) ask = 0;
        note("Progress since your last save is lost.");
    } else {
        if (start_screen) {
            if (bar_button("To the start screen", red, bh)) {
                settings_save();
                rt_request_reboot(2);
                set_open(false);
                ask = 0;
            }
            ImGui::SameLine();
        }
        if (bar_button("Quit the game", red, bh)) {
            settings_save();
            SDL_Event q = {};
            q.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&q);
            ask = 0;
        }
        ImGui::SameLine();
        if (bar_button("Cancel", plain, bh)) ask = 0;
        note("Progress since your last save is lost.");
    }
    return used;
}

void menu_tabs_draw(float scale, ImFont *font, ImFont *font_big, bool in_game, void (*prelaunch)(float)) {
    ImFont *f0 = g_font, *f1 = g_font_big;
    g_font = font, g_font_big = font_big;
    ImGuiStyle saved = ImGui::GetStyle();  // the menu's look (the start screen has its own style)
    style_init();
    ImGui::GetStyle().ScaleAllSizes(scale);
    tabs_body(scale, in_game, prelaunch);
    ImGui::GetStyle() = saved;
    g_font = f0, g_font_big = f1;
}

// ---- a game's host-drawn screen (game_overlay_image, runtime/game_hooks.c): one RGBA8 image, drawn first (under the
// menu) into the window, in its own shape (16:9, or the window's for SMM2's 100 Mario ending in Wide view); when it
// covers the game the rest of the window goes black.
extern "C" const uint8_t *game_overlay_image(int *w, int *h, int *full, uint64_t *seq);
#ifndef __APPLE__
extern "C" uint64_t vk_imgui_texture_stream(const void *rgba, int w, int h, float *u, float *v);  // runtime/nvn/vulkan/imgui_glue.cpp
#endif
static void game_overlay_draw(const uint8_t *img, int w, int h, bool full, uint64_t seq, ImVec2 disp) {
    static uint64_t shown = ~0ull;
    ImTextureID tid = 0;
    static float uv[2] = {1, 1};  // (the image's share of the texture)
#ifdef __APPLE__
    static id<MTLTexture> tex;
    if (!tex || (int)tex.width != w || (int)tex.height != h) {
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                     width:w height:h mipmapped:NO];
        d.usage = MTLTextureUsageShaderRead;
        tex = [MTLCreateSystemDefaultDevice() newTextureWithDescriptor:d];
        shown = ~0ull;
    }
    if (seq != shown) [tex replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:img bytesPerRow:(NSUInteger)w * 4];
    tid = (ImTextureID)(intptr_t)(__bridge void *)tex;
#else
    static uint64_t vk_id;
    if (seq != shown || !vk_id) vk_id = vk_imgui_texture_stream(img, w, h, &uv[0], &uv[1]);
    tid = (ImTextureID)vk_id;
#endif
    shown = seq;
    float s = fminf(disp.x / w, disp.y / h), dw = w * s, dh = h * s, x = (disp.x - dw) / 2, y = (disp.y - dh) / 2;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    if (full) dl->AddRectFilled(ImVec2(0, 0), disp, IM_COL32(0, 0, 0, 255));
    if (tid) dl->AddImage(tid, ImVec2(x, y), ImVec2(x + dw, y + dh), ImVec2(0, 0), ImVec2(uv[0], uv[1]));
}

// Touch: a finger dragged up / down scrolls the page under it (ImGui scrolls with a wheel or the scrollbar only). Once
// it has moved 14 px (at 1080 p) it's a drag, not a tap: the row it started on lets go without being pressed.
// On the iPhone / iPad (and LARECOMP_MENU_TOUCH=1 on a Mac, the mouse as the finger) the pages scroll as iOS's do
// (scroll_bounce.h): a rubber band past the top and the bottom, a spring back, momentum after a flick. A page's child
// window takes part by calling menu_scroll_child() right after its BeginChild; other windows (popups) scroll as before.
static bool bounce_on() {
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    return true;
#else
    static const bool test = getenv("LARECOMP_MENU_TOUCH") != NULL;
    return test;
#endif
}
static double g_menu_build_ms;  // the last frame's menu, NewFrame to Render (CPU)
static ScrollBounce g_sb;  // the page being dragged / flung (mode SB_IDLE: none)
static ImGuiID g_sb_win;   // its window
static ImGuiID g_sb_child[4];  // the pages' windows that called menu_scroll_child in the last frame
static int g_sb_child_frame;

void menu_scroll_child(void) {
    ImGuiContext &g = *ImGui::GetCurrentContext();
    ImGuiWindow *w = g.CurrentWindow;
    if (g_sb_child_frame != g.FrameCount) g_sb_child_frame = g.FrameCount, memset(g_sb_child, 0, sizeof g_sb_child);
    for (ImGuiID &c : g_sb_child)
        if (!c || c == w->ID) { c = w->ID; break; }
    if (g_sb.mode == SB_IDLE || w->ID != g_sb_win) return;
    // past an edge: the page drawn moved by that much (ImGui's own scroll stays at the edge), its layout as before -
    // the cursor's start and the work / content rects move with it, and Scroll the other way, so GetCursorPos and
    // the sizes the page reads are those of the scroll at the edge (Begin clamps Scroll again on the next frame)
    float sh = sb_shift(&g_sb);
    if (sh == 0) return;
    w->Scroll.y -= sh;
    w->DC.CursorStartPos.y += sh, w->DC.CursorPos.y += sh, w->DC.CursorPosPrevLine.y += sh;
    w->DC.CursorMaxPos.y += sh, w->DC.IdealMaxPos.y += sh;
    w->ContentRegionRect.Min.y += sh, w->ContentRegionRect.Max.y += sh;
    w->WorkRect.Min.y += sh, w->WorkRect.Max.y += sh;
    w->ParentWorkRect.Min.y += sh, w->ParentWorkRect.Max.y += sh;
}
static bool scroll_child(ImGuiID id) {  // (it called menu_scroll_child on the frame before)
    if (g_sb_child_frame < ImGui::GetFrameCount() - 1) return false;
    for (ImGuiID c : g_sb_child)
        if (c == id) return true;
    return false;
}
static void bounce_stop(void) {
    if (g_sb.mode == SB_IDLE) return;
    if (ImGuiWindow *w = ImGui::FindWindowByID(g_sb_win)) ImGui::SetScrollY(w, sb_scroll(&g_sb));
    g_sb.mode = SB_IDLE;
}

static void touch_drag_scroll(ImGuiIO &io, float scale, float dt) {
    static bool down, drag;
    static ImVec2 start, last;
    static ImGuiID win_id;
    ImGuiContext &g = *ImGui::GetCurrentContext();
    const bool bounce = bounce_on();
    if (g_sb.mode != SB_IDLE) {  // something else moves it, or it's gone: let go of it
        ImGuiWindow *bw = ImGui::FindWindowByID(g_sb_win);
        // (its page no longer drawn - another tab; a scroll asked for by the wheel, a field coming into view or the
        // controller's cursor; the controller / keyboard taking over)
        if (!bw || !scroll_child(g_sb_win) || bw->ScrollTarget.y < FLT_MAX || io.MouseWheel != 0 ||
            (g.NavCursorVisible && g_sb.mode == SB_FLING))
            g_sb.mode = SB_IDLE;
    }
    bool finger = io.MouseSource == ImGuiMouseSource_TouchScreen || bounce;
    if (!finger || !io.MouseDown[0]) {
        if (drag && g_sb.mode == SB_DRAG) sb_release(&g_sb);
        down = drag = false;
        if (g_sb.mode == SB_FLING) {
            sb_step(&g_sb, dt);
            if (ImGuiWindow *bw = ImGui::FindWindowByID(g_sb_win)) ImGui::SetScrollY(bw, sb_scroll(&g_sb));
        }
        return;
    }
    if (!down) {
        down = true, drag = false, start = last = io.MousePos, win_id = 0;
        for (ImGuiWindow *w = g.HoveredWindow; w; w = w->ParentWindow)  // (the nearest window that scrolls)
            if (w->ScrollMax.y > 0) { win_id = w->ID; break; }
        // a finger on a page still moving stops it where it is, and is no tap (iOS): it holds the page from here
        if (bounce && g_sb.mode == SB_FLING && win_id == g_sb_win && sb_moving(&g_sb)) {
            ImGui::SetKeyOwner(ImGuiKey_MouseLeft, ImGui::GetID("##touch_scroll"), ImGuiInputFlags_LockUntilRelease);
            ImGuiWindow *w = ImGui::FindWindowByID(win_id);
            sb_grab(&g_sb, w->Scroll.y, w->ScrollMax.y, w->InnerRect.GetHeight(), scale);
            drag = true;
        } else {
            bounce_stop();
        }
        return;
    }
    ImGuiWindow *w = win_id ? ImGui::FindWindowByID(win_id) : NULL;
    if (!w) return;
    if (!drag && fabsf(io.MousePos.y - start.y) > 14 * scale) {
        drag = true;
        ImGui::ClearActiveID();  // (the press doesn't become a tap on release)
        if (bounce && scroll_child(w->ID)) {
            g_sb_win = w->ID;
            sb_grab(&g_sb, w->Scroll.y, w->ScrollMax.y, w->InnerRect.GetHeight(), scale);
        }
    }
    if (drag && g_sb.mode == SB_DRAG && w->ID == g_sb_win) {
        sb_drag(&g_sb, io.MousePos.y - last.y, dt);
        ImGui::SetScrollY(w, sb_scroll(&g_sb));
    } else if (drag) {
        ImGui::SetScrollY(w, w->Scroll.y - (io.MousePos.y - last.y));
    }
    last = io.MousePos;
}

// Test hook (LARECOMP_MENU_DRAG, with LARECOMP_MENU_TOUCH=1): scripted finger strokes on the open menu, frames counted
// from its opening. "f0,x0,y0,f1,x1,y1[,hold];..." (x, y: 0..1 of the window): down at (x0, y0) on frame f0, moved in
// a straight line to (x1, y1) by frame f1, held there `hold` frames, then up. Each frame of a run logs the frame time
// and the page's place ([menu-drag]); LARECOMP_MENU_DRAG_SHOTS=<printf pattern of the frame> saves every frame while a
// stroke or its motion runs, on a fixed 1/60 s clock (the shots' own time would otherwise count as frame time).
struct DragStroke { int f0, f1, hold; float x0, y0, x1, y1; };
static std::vector<DragStroke> g_drag_test;
static bool drag_test_frame(ImGuiIO &io, long f) {
    static bool parsed;
    if (!parsed) {
        parsed = true;
        const char *e = getenv("LARECOMP_MENU_DRAG");
        for (const char *p = e; p && *p;) {
            DragStroke d = {};
            int n = sscanf(p, "%d,%f,%f,%d,%f,%f,%d", &d.f0, &d.x0, &d.y0, &d.f1, &d.x1, &d.y1, &d.hold);
            if (n >= 6) g_drag_test.push_back(d);
            p = strchr(p, ';');
            if (p) p++;
        }
    }
    bool busy = false;
    for (const DragStroke &d : g_drag_test) {
        if (f < d.f0 - 1 || f > d.f1 + d.hold + 1) continue;
        busy = true;
        float t = d.f1 > d.f0 ? fminf(fmaxf((float)(f - d.f0) / (d.f1 - d.f0), 0), 1) : 1;
        float x = (d.x0 + (d.x1 - d.x0) * t) * io.DisplaySize.x, y = (d.y0 + (d.y1 - d.y0) * t) * io.DisplaySize.y;
        io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
        io.AddMousePosEvent(x, y);
        // (the press a frame after the first move, as a finger's comes; up the frame after the hold)
        if (f == d.f0) io.AddMouseButtonEvent(0, true);
        if (f == d.f1 + d.hold + 1) io.AddMouseButtonEvent(0, false);
    }
    return busy;
}

static bool g_drew;  // the last menu_render drew (menu_redraw draws it again)

#ifdef __APPLE__
void menu_redraw(id<MTLDevice> dev, id<MTLCommandBuffer> cb, id<MTLTexture> target) {
    (void)dev;
    if (!g_drew) return;
    ImGui::SetCurrentContext(g_ctx);
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = target;
    rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
    ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), cb, enc);
    [enc endEncoding];
}
#else
void menu_redraw(void *cmd, uint32_t target_w, uint32_t target_h) {
    (void)target_w, (void)target_h;
    if (!g_drew) return;
    ImGui::SetCurrentContext(g_ctx);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), (VkCommandBuffer)cmd);  // inside the window image's rendering
}
#endif

#ifdef __APPLE__
void menu_render(id<MTLDevice> dev, id<MTLCommandBuffer> cb, id<MTLTexture> target) {
    const double tw = target.width, th = target.height;
#else
void menu_render(void *cmd, uint32_t target_w, uint32_t target_h) {
    const double tw = target_w, th = target_h;
#endif
    bool open = g_open.load();
    bool kbd = g_kbd.load() == 1;
    int ov_w = 0, ov_h = 0, ov_full = 0;
    uint64_t ov_seq = 0;
    const uint8_t *ov_img = game_overlay_image(&ov_w, &ov_h, &ov_full, &ov_seq);
    g_drew = false;
    {   // the Online service page, once, about two seconds into the first start of the session: while the game says
        // the choice is still to make (games/smm2/mods/online_setup.c - never in a scripted run)
        static long frames;
        extern bool game_online_setup_due(void);  // runtime/game_hooks.c (the game's own, or none)
        if (++frames == 120 && game_online_setup_due()) menu_online_setup_open(true);
    }
    {   // the frame rate for a tap's flash (fps_flash below): frames counted here, every presented frame, read once a
        // second - io.Framerate is only kept while the overlay draws, which it skips while nothing is on it
        static double t0;
        static long n;
        const double t = SDL_GetTicksNS() / 1e9;
        n++;
        if (t - t0 >= 1.0) { if (t0 > 0) g_flash_fps = n / (t - t0); n = 0, t0 = t; }
    }
    {   // (test) LARECOMP_TEST_TAP_FPS=<frame>: a tap's flash at that frame, the window saved 30 and 260 frames after
        // (build/tapfps_on.png shown, build/tapfps_off.png faded)
        static long at = -1, f;
        if (at < 0) at = getenv("LARECOMP_TEST_TAP_FPS") ? atol(getenv("LARECOMP_TEST_TAP_FPS")) : 0;
        if (at > 0) {
            f++;
            if (f == at) menu_fps_flash(), LOG("[ui] test: a tap's frame rate (tap for FPS %s)\n", g_settings.tap_fps ? "on" : "off");
            if (f == at + 30) snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/tapfps_on.png");
            if (f == at + 260) snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/tapfps_off.png");
            if (f > at && f <= at + 600 && (f - at) % 60 == 0) LOG("[ui] test: tap for FPS reads %.1f fps\n", g_flash_fps);
        }
    }
    const float flash = fps_flash_alpha(SDL_GetTicksNS() / 1e9);
    if (!open && !kbd && !g_settings.show_fps && !g_settings.show_memory && flash <= 0 && !ov_img && !touchpad_visible() && !notice_active()) {
        if (g_inited) { pthread_mutex_lock(&q_lock); q_events.clear(); pthread_mutex_unlock(&q_lock); }
        return;
    }
    if (!g_inited) g_atlas_scale = th / 1080.0 < 1 ? 1.0f : th / 1080.0 > 2 ? 2.0f : (float)(th / 1080.0);
#ifdef __APPLE__
    if (!g_inited) init(dev);
#else
    if (!g_inited) init();
#endif
    ImGui::SetCurrentContext(g_ctx);
#ifdef __APPLE__
    if (g_cjk_stale) fonts_rebuild(dev);
#else
    if (g_cjk_stale) fonts_rebuild();
#endif
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)tw, (float)th);
    io.DisplayFramebufferScale = ImVec2(1, 1);
    static double last;
    double now = SDL_GetTicks() / 1000.0;
    io.DeltaTime = last > 0 && now > last ? (float)(now - last) : 1.0f / 60;
    last = now;
    drain_events(io);
    // fonts are built at 34/56 px (the menu's at 39) for a ~1080 px tall, 1600 px wide output: scaled to the window, and
    // then kept readable in points - at least 15 pt (a phone), at most 24 pt on a touch screen (an iPad: the menu was
    // 37 pt there). ds: pixels per point (LARECOMP_UI_DENSITY: a test's, e.g. 2 for an iPhone on this Mac)
    static const char *ds_test = getenv("LARECOMP_UI_DENSITY");
    float ds = ds_test ? (float)atof(ds_test) : g_display_scale.load();
    if (ds <= 0) ds = 1;
    if (getenv("LARECOMP_MENU_TOUCH")) g_touch_ui = true;  // (test: the touch layout on this Mac)
    float scale = fminf((float)(th / 1080.0), (float)(tw / 1600.0));
    // (on a TV, runtime/ui/tvout_ios.mm: read from the sofa and not touched, so sized to the picture only)
    bool on_tv = tvout_on();
    if (!on_tv && 39 * scale / ds < 15) scale = 15 * ds / 39;
    if (!on_tv && g_touch_ui && 39 * scale / ds > 24) scale = 24 * ds / 39;
    if (scale < 0.3f) scale = 0.3f;
    g_min_touch_px = 44 * ds;
    io.FontGlobalScale = scale / g_atlas_scale;

#ifdef __APPLE__
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = target;
    rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
#endif
    // spacing/rounding follow the output size too (style tuned for 1080 p)
    static ImGuiStyle base;
    static float style_scale = -1;
    static int theme_seen = -1;
    if (style_scale < 0) base = ImGui::GetStyle();
    bool recolour = theme_seen != g_settings.theme;  // (Video tab > Theme: the colours of the unscaled style, then rescale)
    if (recolour) theme_apply(base), theme_seen = g_settings.theme;
    if (recolour || fabsf(style_scale - scale) > 0.01f) {
        ImGui::GetStyle() = base;
        ImGui::GetStyle().ScaleAllSizes(scale);
        style_scale = scale;
    }
#ifdef __APPLE__
    ImGui_ImplMetal_NewFrame(rp);
#else
    ImGui_ImplVulkan_NewFrame();
#endif
    const uint64_t build_t0 = SDL_GetTicksNS();
    ImGui::NewFrame();
    if (ov_img) game_overlay_draw(ov_img, ov_w, ov_h, ov_full, ov_seq, io.DisplaySize);

    if (g_settings.show_fps || g_settings.show_memory) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 16 * scale, 16 * scale), 0, ImVec2(1, 0));
        ImGui::SetNextWindowBgAlpha(0.5f);
        ImGui::Begin("##fps", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
        static uint64_t real0, gen0;  // frame generation: the share of generated frames, over about half a second
        static double t0, out_ratio;
        if (now - t0 > 0.5) {
            uint64_t dr = g_fg_real - real0, dg = g_fg_generated - gen0;
            out_ratio = dr ? 1.0 + (double)dg / dr : 1.0;
            real0 = g_fg_real, gen0 = g_fg_generated, t0 = now;
        }
        if (g_settings.show_fps) {
            if (out_ratio > 1.05) ImGui::Text("%.0f fps (%.0f with frame generation)", io.Framerate, io.Framerate * out_ratio);
            else ImGui::Text("%.0f fps", io.Framerate);
        }
        if (g_settings.show_memory) {  // (sampled once a second: the call isn't free on every frame)
            static double mem_t;
            static uint64_t used, left;
            if (now - mem_t >= 1.0 || mem_t == 0) used = plat_memory_used(&left), mem_t = now;
            if (left) ImGui::Text("%llu MB (%llu MB left)", (unsigned long long)(used >> 20), (unsigned long long)(left >> 20));
            else ImGui::Text("%llu MB", (unsigned long long)(used >> 20));
        }
        ImGui::End();
    }

    if (flash > 0 && !g_settings.show_fps && !open) {  // (a tap's frame rate: top right, under the touch controls' top row)
        float y = fmaxf(16 * scale, touchpad_top_inset() * io.DisplaySize.y + 8 * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, flash);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 16 * scale, y), 0, ImVec2(1, 0));
        ImGui::SetNextWindowBgAlpha(0.5f);
        ImGui::Begin("##tapfps", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                           ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::Text("%.0f fps", g_flash_fps);
        ImGui::End();
        ImGui::PopStyleVar();
    }
    if (!open && !kbd) touchpad_draw((float)tw, (float)th);
    if (!open && notice_active()) {
        char t[512];
        pthread_mutex_lock(&notice_lock);
        snprintf(t, sizeof t, "%s", notice_text);
        pthread_mutex_unlock(&notice_lock);
        float w = fminf(io.DisplaySize.x * 0.8f, 1100 * scale);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 40 * scale), 0, ImVec2(0.5f, 1));
        ImGui::SetNextWindowSize(ImVec2(w, 0));
        ImGui::SetNextWindowBgAlpha(0.85f);
        ImGui::Begin("##notice", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(t);
        ImGui::PopTextWrapPos();
        ImGui::End();
    }

    {   // (dt for the scroll's motion: the frame time, at most 1/20 s - a stall doesn't throw it; the drag test's
        // shots on a fixed 1/60 s)
        static long open_frames;
        open_frames = open ? open_frames + 1 : 0;
        static const bool drag_test = getenv("LARECOMP_MENU_DRAG") != NULL;
        static const char *drag_shots = getenv("LARECOMP_MENU_DRAG_SHOTS");
        bool stroke = drag_test && open && drag_test_frame(io, open_frames);
        float dt = drag_shots ? 1.0f / 60 : fminf(io.DeltaTime, 1.0f / 20);
        if (open) touch_drag_scroll(io, scale, dt);
        if (drag_test && open && (stroke || g_sb.mode != SB_IDLE)) {
            LOG("[menu-drag] frame %ld dt %.2f ms mode %d scroll %.1f shift %.1f v %.0f build %.2f ms\n", open_frames,
                io.DeltaTime * 1000, g_sb.mode, sb_scroll(&g_sb), sb_shift(&g_sb), g_sb.v, g_menu_build_ms);
            if (drag_shots) {
                extern char g_window_shot_request[256];
                snprintf(g_window_shot_request, sizeof g_window_shot_request, drag_shots, (int)open_frames);
            }
        }
    }
    opt_touch(g_touch_ui, g_min_touch_px);
    if (open) {
        // dim the game behind the menu
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 110));
        // the window: clear of a notch and the home indicator (the safe area), a slim margin, all the height; on a
        // short screen (a phone in landscape) no title line - the tabs come first and Resume closes it
        float sx = 0, sy = 0, sw = io.DisplaySize.x, sh = io.DisplaySize.y;
        if (g_safe_w.load() > 0 && g_safe_h.load() > 0 && g_safe_w.load() <= sw && g_safe_h.load() <= sh)
            sx = (float)g_safe_x.load(), sy = (float)g_safe_y.load(), sw = (float)g_safe_w.load(), sh = (float)g_safe_h.load();
        bool compact = sh / ds < 620;  // (a phone in landscape, a small desktop window)
        float m = (compact ? 8 : 18) * scale;
        float w = fminf(sw - 2 * m, 1500 * scale), h = sh - 2 * m;
        ImGui::SetNextWindowPos(ImVec2(sx + sw * 0.5f, sy + sh * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
        if (g_touch_ui) ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 34 * scale);  // (a thumb's width)
        bool nes = nes_theme();
        if (nes) {  // (the frame is drawn below, with stepped corners: ImGui's own background and border can't have them)
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        }
        ImGui::Begin("##menu", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        if (nes) {
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            nes_box(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(),
                    ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + ImGui::GetWindowHeight()),
                    ImGui::GetColorU32(theme_palette().window), NES_WHITE, 4 * scale);
        }
        ImFont *keep_big = g_font_big;  // (the window in the menu's font; header() uses g_font_big)
        g_font_big = menu_font_big();
        ImGui::PushFont(menu_font());
        // header as on the start screen's Settings: the title, and a close X in the corner (B / Esc too). ("Title
        // screen" - rt_request_reboot(RT_REBOOT_TITLE) - is to find a new home; user 2026-10-11.)
        if (!compact || g_setup) {
        ImGui::PushFont(g_font_big);
        ImGui::TextColored(accent_vec(), g_setup ? "Online service" : "Settings");
        ImGui::PopFont();
        {
            float bx = (g_touch_ui ? 64 : 44) * scale;
            ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - bx);
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
            bool close = ImGui::InvisibleButton("##close", ImVec2(bx, bx), ImGuiButtonFlags_EnableNav);
            ImGui::PopStyleColor();
            bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
            ImDrawList *dl = ImGui::GetWindowDrawList();
            if (nes) {  // a pixel X on a notched button (red when pointed at)
                nes_box(dl, p, ImVec2(p.x + bx, p.y + bx), hot ? NES_RED : NES_BLACK, hot ? NES_WHITE : NES_GREY, 3 * scale,
                        hot ? NES_RED_D : NES_RGB(21, 24, 27));
                float px = floorf(bx / 12);
                const ImU32 x[] = {NES_WHITE};
                nes_icon(dl, ImVec2(p.x + (bx - 7 * px) * 0.5f, p.y + (bx - 7 * px) * 0.5f), kNesCross, px, x);
            } else {
                ImU32 col = hot ? menu_accent(255) : IM_COL32(220, 216, 205, 255);
                float m = bx * 0.3f, t = (hot ? 3.0f : 2.4f) * scale * 1.5f;
                if (hot) dl->AddRectFilled(p, ImVec2(p.x + bx, p.y + bx), IM_COL32(255, 255, 255, 20), 8 * scale);
                dl->AddLine(ImVec2(p.x + m, p.y + m), ImVec2(p.x + bx - m, p.y + bx - m), col, t);
                dl->AddLine(ImVec2(p.x + bx - m, p.y + m), ImVec2(p.x + m, p.y + bx - m), col, t);
            }
            if (close) set_open(false);
        }
        }  // (the title line)

        bool any_popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId), typing = ui_text_busy();  // (before the
        bool setup_close = false, bar_back = false;                                                            //  pages run)
        if (g_setup) {  // (the Online service page instead of the tabs; its first row takes the controller's cursor)
            opt_focus_first(g_setup_frames++ < 3);
            setup_close = online_setup_page(scale);
            opt_focus_first(false);
        } else {
            float bar_h = bar_height();
            tabs_body(scale, true, NULL, bar_h);
            bar_back = bottom_bar(bar_h);
        }
        // B with nothing focused-deeper closes the menu (not the Esc / B that ends typing: typing is from the frame
        // before, so it's still true the frame a field lets go). The Online service page opened from the Online tab
        // goes back to the tabs instead.
        bool back = !any_popup && !typing && !ui_text_busy() &&
                    ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                    (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) &&
                    !mods_page_used_back() && !bar_back;
        if ((setup_close || back) && g_setup && !g_setup_at_start) {
            online_setup_closed();
            g_setup = false;
        } else if (setup_close || back) {
            set_open(false);
        }
        (void)mods_page_used_back();  // (a B the Mods tab used, and the menu didn't look at: not kept for later)
        ImGui::PopFont();
        g_font_big = keep_big;
        ImGui::End();
        if (g_touch_ui) ImGui::PopStyleVar();
        osk_draw(g_font_big, scale);  // (a text field activated with the controller)
    }

    if (kbd) keyboard_draw(io, scale);
    ImGui::Render();
    g_menu_build_ms = (SDL_GetTicksNS() - build_t0) / 1e6;  // (the drag test's log)
    g_drew = true;
    g_text_busy = open && ui_text_busy();
#ifdef __APPLE__
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
    ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), cb, enc);
    [enc endEncoding];
#else
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), (VkCommandBuffer)cmd);  // inside the window image's rendering
#endif
}
