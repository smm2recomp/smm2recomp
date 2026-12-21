// smm2.ini (runtime/settings.c): a player's file from before the menu's redesign (2026-12-17) still loads - every
// key the menu has, with the same values - and saving it writes the same keys and values back; the leftover keys of
// the runtime's first game (Link's Awakening: aspect, cheats, colours, the randomizer...) are read without complaint
// but no longer written. `make test-settings-ini`.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../runtime/settings.h"

// (what settings.c links against: the log, the bindings' own keys, the colour names a game may give)
void rt_log(const char *fmt, ...) { (void)fmt; }
static int bind_keys;
void bind_settings_load(const char *key, const char *val) { (void)val; if (!strncmp(key, "bind_", 5)) bind_keys++; }
void bind_settings_save(FILE *f) { fprintf(f, "bind_pad_p1_a = east\n"); }
const char *const g_tunic_colours[N_TUNIC_COLOURS] = {"Default"};
const char *const g_heart_colours[N_HEART_COLOURS] = {"Default"};

static int failures;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) { printf("  %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; }     \
    } while (0)

// a v0.8.0 smm2.ini with nothing at its default, plus Link's Awakening's keys and a binding
static const char *OLD =
    "# settings\n"
    "aspect = original\nfullscreen = 1\nscreen_fit = zoom\ntouch_in_bars = 0\nnative_view = 1\nvolume = 1.50\n"
    "reverb = 0\nmovie_audio = 0\nmute_in_background = 1\nskip_intro = 1\nshow_fps = 1\nshow_memory = 1\n"
    "ahead_fast = 1\ntheme = NES\nupscaler = bilinear\nframe_gen = 120\npresent = vsync\nantialias = smaa\n"
    "resolution = 2x\ninv_keys = 0\ndpad_move = 1\nmenu_ab_swap = 1\npads_from_p2 = 1\nstick_deadzone_l = 12\n"
    "stick_deadzone_r = 7\nmove_360 = 1\nblur_removal = 1\nhide_hero_icon = 1\nprompts = xbox\nmirror_mode = 1\n"
    "language = fr\ntracker = 0\naspect_asked = 1\nmenu_tip_seen = 1\nchaos_letters = off\ncheat_hearts = 1\n"
    "cheat_ammo = 1\ncheat_rupees = 1\ncheat_hookshot = 1\nno_buff_drops = 1\ndiff_damage = 2.00\ndiff_ohko = 1\n"
    "diff_hero = 1\ntunic = Default\nhearts = Default\nbind_pad_p1_a = east\nrando_seed = seed one\n";

// what saving writes for the SMM2 keys (the same values as read)
static const char *const KEPT[] = {
    "fullscreen = 1", "screen_fit = zoom", "touch_in_bars = 0", "native_view = 1", "volume = 1.50", "reverb = 0",
    "movie_audio = 0", "mute_in_background = 1", "skip_intro = 1", "show_fps = 1", "show_memory = 1", "ahead_fast = 1",
    "theme = NES", "upscaler = bilinear", "frame_gen = 120", "present = vsync", "antialias = smaa", "resolution = 2x",
    "dpad_move = 1", "menu_ab_swap = 1", "pads_from_p2 = 1", "stick_deadzone_l = 12", "stick_deadzone_r = 7",
    "prompts = xbox", "language = fr", "bind_pad_p1_a = east",
};
static const char *const DROPPED[] = {"aspect", "inv_keys", "move_360", "blur_removal", "hide_hero_icon", "mirror_mode",
                                      "tracker", "aspect_asked", "menu_tip_seen", "chaos_letters", "cheat_hearts",
                                      "cheat_ammo", "cheat_rupees", "cheat_hookshot", "no_buff_drops", "diff_damage",
                                      "diff_ohko", "diff_hero", "tunic", "hearts", "rando_seed"};

// --rumble <strength>: the file (LARECOMP_SETTINGS) has Rumble off at that strength
static int rumble_readback(int want) {
    g_settings.rumble = true;
    g_settings.rumble_strength = 0;
    settings_load();
    return !g_settings.rumble && g_settings.rumble_strength == want ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--rumble")) return rumble_readback(atoi(argv[2]));
    const char *argv0 = argv[0];
    char path[] = "/tmp/test_settings_ini_XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return 2;
    FILE *f = fdopen(fd, "w");
    fputs(OLD, f);
    fclose(f);
    setenv("LARECOMP_SETTINGS", path, 1);
    unsetenv("RECOMP_SKIP_INTRO");
    settings_load();
    // read as before (the menu's rows and the game read these)
    CHECK(g_settings.fullscreen && g_settings.screen_fit == FIT_ZOOM && !g_settings.touch_in_bars && g_settings.native_view,
          "the picture's keys");
    CHECK(g_settings.volume > 1.49f && g_settings.volume < 1.51f && !g_settings.reverb && !g_settings.movie_audio &&
          g_settings.mute_in_background, "the sound's keys");
    CHECK(g_settings.theme == THEME_NES && g_settings.res_mode == 2 && g_settings.upscaler == UPSCALE_BILINEAR &&
          g_settings.frame_gen == FRAMEGEN_120 && g_settings.present == PRESENT_VSYNC && g_settings.antialias == AA_SMAA,
          "the graphics keys");
    CHECK(g_settings.dpad_move && g_settings.menu_ab_swap && g_settings.pads_from_p2 && g_settings.stick_deadzone_l == 12 &&
          g_settings.stick_deadzone_r == 7 && g_settings.prompts == PROMPTS_XBOX, "the controls' keys");
    CHECK(!strcmp(settings_language(), "fr") && g_settings.skip_intro && g_settings.show_fps && g_settings.show_memory &&
          g_settings.ahead_fast, "the game's keys");
    CHECK(bind_keys == 1, "the binding went to the bindings (%d)", bind_keys);
    // (the leftovers are still read, so nothing about them breaks a load)
    CHECK(g_settings.aspect == ASPECT_ORIGINAL && g_settings.cheat_hearts && !strcmp(g_settings.rando_seed, "seed one"),
          "the leftover keys were read");
    settings_save();
    f = fopen(path, "r");
    char text[8192] = "";
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    text[n] = 0;
    if (f) fclose(f);
    for (size_t i = 0; i < sizeof KEPT / sizeof *KEPT; i++) {
        char line[96];
        snprintf(line, sizeof line, "\n%s\n", KEPT[i]);
        CHECK(strstr(text, line), "saved without \"%s\"", KEPT[i]);
    }
    for (size_t i = 0; i < sizeof DROPPED / sizeof *DROPPED; i++) {
        char key[64];
        snprintf(key, sizeof key, "\n%s = ", DROPPED[i]);
        CHECK(!strstr(text, key), "still writes %s", DROPPED[i]);
    }
    // (newer keys: a v0.8.0 file has no bg_fill - Zoomed - and a chosen fill is written by its name, so a player's
    // own Repeat or Mirrored stays)
    CHECK(g_settings.bg_fill == BGFILL_ZOOM && strstr(text, "\nbg_fill = zoom\n"), "background fill not Zoomed by default");
    const int kept_fills[] = {BGFILL_MIRROR, BGFILL_REPEAT};
    for (int i = 0; i < 2; i++) {
        g_settings.bg_fill = kept_fills[i];
        settings_save();
        f = fopen(path, "r");
        n = f ? fread(text, 1, sizeof text - 1, f) : 0;
        text[n] = 0;
        if (f) fclose(f);
        char want[48];
        snprintf(want, sizeof want, "\nbg_fill = %s\n", g_bgfill_keys[kept_fills[i]]);
        CHECK(strstr(text, want), "%s not written", want + 1);
    }
    CHECK(g_settings.low_area == LOWAREA_SHOW && strstr(text, "\nlow_area = show\n"), "low areas not shown by default");
    g_settings.low_area = LOWAREA_FADE;  // (a player who chose Fade to black keeps it)
    settings_save();
    f = fopen(path, "r");
    n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    text[n] = 0;
    if (f) fclose(f);
    CHECK(strstr(text, "\nlow_area = fade\n"), "low_area = fade not written");
    // Controls > Rumble (#158): a v0.8.0 file has neither key - on, Medium - and a player's own choice comes back
    CHECK(g_settings.rumble && g_settings.rumble_strength == 1 && strstr(text, "\nrumble = 1\n") &&
          strstr(text, "\nrumble_strength = medium\n"), "rumble not on at Medium by default");
    g_settings.rumble = false;
    g_settings.rumble_strength = 2;
    settings_save();
    f = fopen(path, "r");
    n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    text[n] = 0;
    if (f) fclose(f);
    CHECK(strstr(text, "\nrumble = 0\n") && strstr(text, "\nrumble_strength = high\n"), "rumble off / High not written");
    // (read back by a fresh run of this program, main's --rumble: settings_load reads the file once a process)
    for (int k = 0; k < 2; k++) {
        if (k) {  // (a strength it doesn't know: Medium)
            f = fopen(path, "a");
            if (f) { fputs("rumble_strength = loud\n", f); fclose(f); }
        }
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            execl(argv0, argv0, "--rumble", k ? "1" : "2", (char *)NULL);
            _exit(3);
        }
        int st = 1;
        waitpid(pid, &st, 0);
        CHECK(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0,
              k ? "an unknown rumble strength not read as Medium" : "rumble off / High not read back");
    }
    unlink(path);
    printf(failures ? "FAILURES\n" : "ALL PASS\n");
    return failures != 0;
}
