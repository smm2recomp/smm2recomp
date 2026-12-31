// User settings (larecomp.ini next to the executable's working directory), edited from the in-game menu.
#pragma once
#include <stdbool.h>

enum { ASPECT_UNLOCKED = 0, ASPECT_ORIGINAL = 1 };
// How the 16:9 game image meets a screen of another shape (iPad, iPhone Duo's inner display, a 16:10 Mac): Fit shows
// all of it with bars, Fill scales it up to cover the screen and crops the overflow (never stretched), Zoom halfway
enum { FIT_FIT = 0, FIT_ZOOM = 1, FIT_FILL = 2, N_FITS = 3 };
enum { RES_MATCH = 0, /* 1..8 = 1x..8x */ RES_DYNAMIC = 9, RES_Q75 = 10, RES_Q25 = 11, RES_Q50 = 12 };
// (11 was 67% of the display: larecomp.ini "67%" now loads as RES_Q75)
enum { UPSCALE_BILINEAR = 0, UPSCALE_METALFX = 1 /* macOS */, UPSCALE_FSR1 = 2 /* Windows: AMD FSR 1 */ };
#ifdef __APPLE__
#define UPSCALE_SHARP UPSCALE_METALFX  // each OS's non-bilinear upscaler (the default)
#else
#define UPSCALE_SHARP UPSCALE_FSR1
#endif
enum { AA_OFF = 0, AA_SMAA = 1 };
enum { RT_DEFAULT, RT_ON, RT_OFF, N_RT };  // (DEFAULT: the runtime picks for this machine, rqueue.c rq_auto)
// Vulkan's present mode (Video > Frame pacing, #85; not on Apple's platforms, which present through Metal)
enum { PRESENT_LOW_LATENCY = 0 /* mailbox */, PRESENT_VSYNC = 1 /* FIFO */ };
// V-Sync on Windows, where mailbox left a hitch every couple of seconds while scrolling (#85, #129); low latency elsewhere
#ifdef _WIN32
#define PRESENT_DEFAULT PRESENT_VSYNC
#else
#define PRESENT_DEFAULT PRESENT_LOW_LATENCY
#endif
enum { FRAMEGEN_OFF = 0, FRAMEGEN_120 = 1, FRAMEGEN_REPLAY = 2 };  // runtime/nvn/framegen.h; REPLAY: Metal's frame replay
                                                                  // (renderer.m), elsewhere the same as 120
// Menu colour themes (runtime/ui/menu.mm kThemes: the palettes, in this order; names are the ini values)
enum { THEME_DEFAULT = 0, THEME_NES = 1, N_THEMES = 2 };
extern const char *const g_theme_names[N_THEMES];  // the ini's value and the menu's label: "Default", "NES"
enum { PROMPTS_AUTO = 0, PROMPTS_NINTENDO = 1, PROMPTS_XBOX = 2, PROMPTS_PLAYSTATION = 3 };
enum { CHAOS_LETTERS_OFF = 0, CHAOS_LETTERS_EXPLORED = 1, CHAOS_LETTERS_MAP = 2 /* explored, all with the Map */ };
// System language served to the game (runtime/services/am.c GetDesiredLanguage, services/hid_set.c GetLanguageCode):
// the game picks its text language from it, as it would from the Switch's own system setting. LANG_AUTO follows the
// host locale ($LC_ALL / $LC_MESSAGES / $LANG); the rest are the codes of the languages the game has text for.
enum { LANG_AUTO = 0, N_LANGUAGES = 12 };
// Wide view, flat 2D backgrounds (SMB1 / SMB3 / SMW): the rows past the art the Switch's 216-row view shows
// (games/smm2/native_view.c widescreen_bg_fill, runtime/nvn/renderer.m bgfill_*): the art repeated (the game's own
// drawing), the background zoomed to fill the height, or mirrored at the art's edge
enum { BGFILL_REPEAT = 0, BGFILL_ZOOM = 1, BGFILL_MIRROR = 2, N_BGFILL = 3 };
extern const char *const g_bgfill_keys[N_BGFILL];  // the ini's values: "repeat", "zoom", "mirror"
// Wide view, low-camera areas: the band above the line the Switch's view stops at faded to black (widescreen_band_fade),
// or shown, filled as Background fill says (games/smm2/native_view.c; a renderer without the fill keeps the fade)
enum { LOWAREA_FADE = 0, LOWAREA_SHOW = 1, N_LOWAREA = 2 };
extern const char *const g_lowarea_keys[N_LOWAREA];  // the ini's values: "fade", "show"
extern const char *const g_language_codes[N_LANGUAGES];  // what the game is told: "ja", "en-US", "es", ...
extern const char *const g_language_names[N_LANGUAGES];  // for the menu ("Auto", "Japanese", ..., "Spanish")

typedef struct {
    int aspect;          // ASPECT_*: unlocked = fill the window (wider/taller views), original = 16:9 with bars
    bool fullscreen;
    int screen_fit;      // FIT_*: the 16:9 image on a screen of another shape (runtime/nvn/output_scale.c)
    bool touch_in_bars;  // the on-screen controller goes into the bars beside the picture when they're big enough
    bool native_view;    // (experimental, off by default) the game's own view in the screen's shape instead of a 16:9
                         // picture: SMM2's games/smm2/native_view.c (Display tab, ini native_view)
    int bg_fill;         // BGFILL_*: Wide view's rows past a flat 2D background's art (ini bg_fill: repeat / zoom / mirror)
    int low_area;        // LOWAREA_*: Wide view, the band above a low-camera area's line (ini low_area: fade / show)
    int res_mode;        // RES_MATCH, 1..4 (N x the Switch's 1080p), RES_DYNAMIC, RES_Q75/50/25 (share of the display)
    int upscaler;        // UPSCALE_*: how a lower internal resolution reaches the window (MetalFX: macOS, FSR 1: Windows)
    int antialias;       // AA_*: anti-aliasing of the game image before it is scaled to the window
    int frame_gen;       // FRAMEGEN_*: an in-between frame per real one for 120 Hz displays (the game stays at 60)
    int present;         // PRESENT_*: how frames reach the display on Vulkan (runtime/nvn/vulkan/device.c present_mode)
    float volume;        // master volume, 1 = 100%
    bool reverb;         // room reverb effect
    bool movie_audio;
    bool mute_in_background;  // silence the output while the window is unfocused / minimized or the app is in the
                              // background (Audio tab, #76): runtime/services/audio.c, bg_mute.h
    bool show_fps;
    bool show_memory;  // the app's memory use in the corner (menu.mm, platform.h plat_memory_used)
    bool dpad_move;      // the d-pad (and arrow keys) move Link like the stick
    bool menu_ab_swap;   // a controller's A and B trade places in the game's menus, not in play (#84; SMM2's title
                         // screen counts as a menu, #155): runtime/hle/input.c
    bool pads_from_p2;   // every controller is player 2, 3, 4 (the keyboard / on-screen controls stay player 1):
                         // runtime/hle/input.c
    int stick_deadzone_l;  // a controller's left stick reads 0 within this much of its centre, percent of a full tilt
    int stick_deadzone_r;  // (0..30, 0 = off; the right stick's): Controls > Sticks (#98), runtime/hle/stick_deadzone.h
    bool rumble;           // the game's vibration reaches the controllers (Controls > Rumble, #158): runtime/hle/rumble.c
    int rumble_strength;   // 0 Low, 1 Medium, 2 High (runtime/hle/rumble_mix.h rumble_strength)
    bool move_360;       // analog movement in any direction (the game snaps the stick to 8): runtime/hle/qol.c
    bool blur_removal;   // no tilt-shift blur at the top / bottom of the screen
    bool hide_hero_icon; // no Hero Mode icon on the HUD
    bool mirror_mode;    // the world mirrored left to right (Gameplay tab): renderers + runtime/hle/input.c
    int language;        // LANG_AUTO or an index into g_language_codes: the game's text language
    int prompts;         // PROMPTS_*: button glyphs (auto = follow the controller SDL reports): runtime/nvn/texpatch.c
    bool inv_keys;       // randomizer: show every dungeon's keys on the pause menu's Items page
    bool tracker;        // randomizer: check tracker on the pause menu's Map page
    int chaos_letters;   // CHAOS_LETTERS_*: room-shuffle doorway letters on the dungeon map
    bool aspect_asked;   // the start screen's one-time "authentic 16:9 or unlocked?" question was answered
    bool menu_tip_seen;  // the start screen's one-time "how to open the menu" note was shown (first PLAY ever)
    // cheats (runtime/ui/cheats.mm), applied every frame while a save is loaded
    bool cheat_hearts;   // health kept full
    bool cheat_ammo;     // bombs / arrows / magic powder kept full (for the bags Link owns)
    bool cheat_rupees;   // rupees kept at 999
    bool cheat_hookshot; // hookshot latches onto any surface (Gameplay tab; runtime/hle/hookshot.c; seeds made with it: always)
    bool no_buff_drops;  // no Guardian Acorns / Pieces of Power (Gameplay tab; runtime/hle/qol.c; seeds made with it: always)
    // difficulty (runtime/ui/difficulty.mm)
    float diff_damage;   // damage taken multiplier (1 = normal)
    bool diff_ohko;      // any hit kills
    bool diff_hero;      // Hero Mode flag forced on in the loaded save (2x damage, no recovery hearts)
    // cosmetics (runtime/ui/cosmetics.mm; applied live by runtime/nvn/texpatch.c), never part of a seed
    int tunic;           // index into g_tunic_colours (0 = Default: the game's / the seed's own)
    int hearts;          // index into g_heart_colours (0 = Default red)
    char rando_seed[128];  // active randomizer seed (rando/<name>/), empty = vanilla
    bool skip_intro;     // skip the boot logo presentation animations
    int render_thread;   // RT_*: the render thread (runtime/nvn/rqueue.c rq_on), read once at start-up;
                         // LARECOMP_RENDER_THREAD = 0 / 1, when set, wins
    int theme;           // THEME_*: the look of the menu (Video tab > Theme)
    bool ahead_fast;     // prepare shaders at full speed (all cores, no waiting for quiet moments): Video > Shaders
} Settings;

enum { N_TUNIC_COLOURS = 13, N_HEART_COLOURS = 9 };
extern const char *const g_tunic_colours[N_TUNIC_COLOURS];
extern const char *const g_heart_colours[N_HEART_COLOURS];

extern Settings g_settings;

void settings_load(void);
void settings_save(void);
// The language code to serve the game ("es", "en-US", ...): the setting, or the host locale for LANG_AUTO
const char *settings_language(void);
// That code's name for the menu ("Spanish")
const char *settings_language_name(void);
