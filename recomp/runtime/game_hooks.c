// Per-game hook points with neutral defaults.
//
// LAS Recomp's renderers, input and file code call into its Link's Awakening features (widescreen camera, mirror
// mode, randomizer ticks, pot glow, save editor...). Those features are the game's and were not forked; their call
// sites stay (so upstream changes still merge), and land here: every hook does nothing and reports "off". A game
// overrides any of them by defining the same function in games/<game>/ (these are weak symbols).
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cpu.h"
#include "game_rows.h"
#include "settings.h"

#define WEAK __attribute__((weak))

// ---- frame / level (renderers): the current level's name, for logs and per-level render-target resets
WEAK const char *game_level_name(void) { return ""; }
WEAK void romfs_file_read_hook(const char *path) { (void)path; }
// folders of files a game's mods generate, laid over the RomFS (and over RECOMP_MOD_DIR's: runtime/mods.c)
WEAK const char *game_romfs_overlay(void) { return NULL; }
WEAK int game_gamebanana_id(void) { return 0; }  // (runtime/gamebanana.h: none, no GameBanana list)
// The game is showing an error (runtime/services/am.c; module, desc: its code as the dialog shows it, e.g. 2306-0116,
// 0 for none): a game's mod may say what it means for the player instead (msg, true), e.g. that an online backend's
// login failed and what still works. None by default.
WEAK bool game_online_error(uint32_t module, uint32_t desc, char *msg, size_t cap) {
    (void)module, (void)desc, (void)msg, (void)cap;
    return false;
}

// ---- a game's mod settings (the overlay menu's Mods tab, runtime/ui/menu.mm): on/off toggles; none by default. An
// entry with value NULL starts a section titled by its label ({"Online", NULL, NULL, false}); the rest are switches.
typedef struct { const char *label, *desc; bool *value; bool def; } GameModToggle;
WEAK int game_mod_toggles(const GameModToggle **out) { *out = NULL; return 0; }
WEAK void game_mod_toggles_changed(void) {}
// ... and effects to try right now (the Mods tab's "Try it now" rows): a mod effect on demand, e.g. a power-up or a
// costume for the current player. available() greys a row out (no course, a run that keeps records); trigger(choice)
// asks for it (called on the UI thread: the mod applies it on the game's); choices (nchoices > 0) pick what, e.g.
// which costume. None by default.
typedef struct {
    const char *label, *desc;
    bool (*available)(void);
    void (*trigger)(int choice);
    const char *choice_label;
    const char *const *choices;
    int nchoices;
    const char *(*why)(void);  // greyed out: a few words on why (shown on the row; NULL or "": none)
} GameModTrigger;
WEAK int game_mod_triggers(const GameModTrigger **out) { *out = NULL; return 0; }
// ... and a look at the textures the game makes and drops (runtime/nvn/objects.c, on the game's thread): the guest
// address of the texels, the size and the NVN format. SMM2's costumes find the textures of their models with it.
WEAK void game_texture_init(uint64_t addr, uint32_t width, uint32_t height, uint32_t format) {
    (void)addr, (void)width, (void)height, (void)format;
}
WEAK void game_texture_final(uint64_t addr) { (void)addr; }

// ---- a game's mod settings that are not switches, in the same tab after them (runtime/game_rows.h): none
WEAK int game_mod_rows(const GameModRow **out) { *out = NULL; return 0; }
WEAK int game_mod_items(const GameModItem **out) { *out = NULL; return 0; }
WEAK void game_mod_rows_changed(void) {}
// ... and its first-start Online service page (runtime/game_rows.h): none
WEAK bool game_online_setup_due(void) { return false; }
WEAK bool game_online_setup(GameOnlineSetup *out) { (void)out; return false; }
WEAK void game_online_setup_choose(int choice, char *note, unsigned long cap) {
    (void)choice;
    if (cap) note[0] = 0;
}
WEAK void game_online_setup_later(bool never) { (void)never; }
WEAK void game_online_service_choose(int service, char *note, unsigned long cap) { (void)service; if (cap) note[0] = 0; }
WEAK int game_online_service_rows(int service, const GameModRow **out) { (void)service; *out = NULL; return 0; }
WEAK void game_online_service_rows_changed(int service) { (void)service; }
WEAK int game_online_setup_rows(int choice, const GameModRow **out) { (void)choice; *out = NULL; return 0; }
WEAK void game_online_setup_rows_changed(int choice) { (void)choice; }
// ... and its optional offline course pack (runtime/game_rows.h): none, no rows
WEAK bool game_course_pack(GameCoursePack *out) { (void)out; return false; }
WEAK void game_course_pack_set(int size, int use) { (void)size, (void)use; }
WEAK void game_course_pack_download(bool start) { (void)start; }
WEAK void game_course_pack_delete(void) {}
WEAK bool game_course_source(GameCourseSource *out) { (void)out; return false; }
WEAK void game_course_source_set(int use) { (void)use; }
// ... and its card on the setup screen (runtime/game_rows.h): none
WEAK GameSetupCard *game_setup_card(void) { return NULL; }
WEAK int game_setup_card_rows(int choice, const GameModRow **out) { (void)choice; *out = NULL; return 0; }
WEAK void game_setup_card_save(void) {}

// ---- once per frame on the game's main thread (runtime/hle/input.c), and per presented frame (renderers)
WEAK void warp_game_tick(Cpu *c) { (void)c; }
WEAK void give_item_tick(Cpu *c, uint64_t frame) { (void)c, (void)frame; }
WEAK void chamber_game_tick(Cpu *c, uint64_t frame) { (void)c, (void)frame; }
WEAK void digs_game_tick(Cpu *c, uint64_t frame) { (void)c, (void)frame; }
WEAK void qol_tick(void) {}
WEAK void pets_game_tick(Cpu *c) { (void)c; }
WEAK void warp_frame(uint64_t frame) { (void)frame; }
// a direct boot into a course (games/smm2/mods/boot.c): its tick, once per presented frame from the pad read on the
// game's main thread (runtime/hle/input.c, before a pad script's state), and whether it is still on its way, which the
// pad script's clock, the trace and the probes wait for
WEAK void boot_game_tick(Cpu *c) { (void)c; }
WEAK bool boot_holds(void) { return false; }
WEAK void boot_player_updated(uint64_t player) { (void)player; }
WEAK void game_view_tick(void) {}  // (the game's per-frame view work: none)
WEAK void save_editor_frame(uint64_t frame) { (void)frame; }

// ---- input (runtime/hle/input.c)
WEAK bool mirror_input(void) { return false; }
WEAK bool game_in_play(void) { return true; }  // the player is in play, not in a menu (menu_ab_swap: no menus known)
WEAK uint64_t pets_menu_input(uint64_t b, int32_t st[4]) { (void)st; return b; }
WEAK void input_note_rstick(int32_t ry) { (void)ry; }
// test scripts' held stick / buttons (frame-limited; 0 = none)
WEAK int32_t g_test_lx, g_test_ly, g_stick_lx, g_stick_ly;
WEAK int32_t g_test_rx, g_test_ry;  // the right stick held by a mod until g_test_rstick_until (runtime/hle/input.c)
WEAK uint64_t g_test_rstick_until;

// ---- a PC's keys, mouse buttons and wheel, before they become the game's input (runtime/hle/input.c): a game can take
// them for its own PC controls (SMM2: the Course Maker, games/smm2/mods/pc_editor.c). true: taken. Keys: an SDL scancode,
// cmd = Ctrl (Cmd on macOS); mouse: button 2 middle, 3 right, act 0 down / 1 move / 2 up, x, y in 0..1 of the window.
WEAK bool game_pc_key(int scancode, bool cmd, bool shift, bool down, bool repeat) {
    (void)scancode, (void)cmd, (void)shift, (void)down, (void)repeat;
    return false;
}
WEAK bool game_pc_mouse(int button, int act, float x, float y) { (void)button, (void)act, (void)x, (void)y; return false; }
WEAK bool game_pc_wheel(float dx, float dy, bool shift) { (void)dx, (void)dy, (void)shift; return false; }
WEAK uint64_t g_test_stick_until, g_test_buttons, g_test_buttons_until, g_stick_freeze_until;

// ---- a game's host-drawn screens over its frame (renderers via runtime/ui/menu.mm; input.c): none
// game_overlay_image: once per presented frame; an RGBA8 image to draw over the game (NULL: none), *full = opaque and
// covering the game's frame, *seq changes with the image. game_overlay_captured: the game gets no input meanwhile.
WEAK const uint8_t *game_overlay_image(int *w, int *h, int *full, uint64_t *seq) {
    (void)w, (void)h, (void)full, (void)seq;
    return 0;
}
WEAK bool game_overlay_captured(void) { return false; }
WEAK uint64_t game_input_mask(void) { return ~0ull; }
// the game's mixed audio (interleaved stereo float) just before it is played: a host screen's sounds go in here
WEAK void game_audio_mix(float *stereo, int n, int rate) { (void)stereo, (void)n, (void)rate; }  // (the player's buttons a host screen keeps from the game)

// ---- the virtual LAN's relay and room (runtime/net/vlan.c), when a game supplies them: none
WEAK bool game_lan_config(char *relay, size_t relay_len, char *room, size_t room_len, int *slot) {
    (void)relay, (void)relay_len, (void)room, (void)room_len, (void)slot;
    return false;
}

// ---- the game's modules are loaded and relocated, nothing of the game has run yet (runtime/mods.c mods_boot, after
// loader_load): where a game writes into its own loaded image (the whole mapping is read/write, runtime/loader.c)
WEAK void game_modules_loaded(void) {}

// ---- the game network stack's settings (runtime/net/netcfg.h), when a game keeps them in its own settings: none
WEAK bool game_net_config(const char *key, char *out, size_t cap) {
    (void)key, (void)out, (void)cap;
    return false;
}
WEAK void game_net_config_set(const char *key, const char *val) { (void)key, (void)val; }
// ... and a plain-HTTP request of the game's answered by its mods (runtime/services/bsd_host.c): none
WEAK bool game_http_answer(uint32_t ip, uint16_t port, const void *req, size_t len, uint8_t **resp, size_t *resp_len) {
    (void)ip, (void)port, (void)req, (void)len, (void)resp, (void)resp_len;
    return false;
}

// ---- save data written by the game (runtime/services/fs.c)
WEAK void flags_ext_save_written(const char *path, uint64_t addr, int64_t off, int64_t size) {
    (void)path, (void)addr, (void)off, (void)size;
}

// ---- screenshots requested by game code or tests (renderers: saved after the next present)
WEAK char g_window_shot_request[256];
WEAK char g_frame_shot_request[256];  // (runtime/nvn: the next presented frame, saved at its own size)

// ---- widescreen (renderers): the game's own 16:9 output, unchanged
WEAK bool widescreen_allowed(void) { return false; }
WEAK bool game_native_view_supported(void) { return false; }  // (Display tab "Native view": none)
WEAK double widescreen_shape(double window_shape) { return window_shape; }  // (reshaped: the image fills the window)
WEAK bool widescreen_box_draw(uint64_t vs_hash, uint64_t fs_hash) { (void)vs_hash, (void)fs_hash; return false; }
// (0 not boxed, 1 into the 16:9 box by the viewport, 2 the draw's projection in its uniform buffer 0 - the snapshot
// the draw uses - was scaled by fx, fy into the box: drawn with the whole target's viewport)
// (a draw into a reshaped target that samples a reshaped texture: 2 if the game moved it into the 16:9 box by its
// projection, with its texture coordinates into that texture mapped to match; 0 to keep the whole image)
WEAK int widescreen_box_scene_pane(uint64_t vs_hash, uint64_t fs_hash, float *ub0, uint64_t ub0_size, float fx, float fy) {
    (void)vs_hash, (void)fs_hash, (void)ub0, (void)ub0_size, (void)fx, (void)fy;
    return 0;
}
WEAK int widescreen_box_ui(uint64_t vs_hash, uint64_t fs_hash, float *ub0, uint64_t ub0_size, float fx, float fy) {
    (void)ub0, (void)ub0_size, (void)fx, (void)fy;
    return widescreen_box_draw(vs_hash, fs_hash) ? 1 : 0;
}
// (a draw into a plain target that reads the reshaped scene: true if the game scaled its texture coordinates, in its
// uniform buffer 0's snapshot, to read through the 16:9 box)
// (a touch at game point bx, by through the image's 16:9 box, wx, wy through the whole image: 0 through the whole
// image, 1 through the box, 2 not to the game: hle/touch.c)
WEAK int widescreen_touch_map(double bx, double by, double wx, double wy, double *dx, double *dy) { (void)bx, (void)by, (void)wx, (void)wy, (void)dx, (void)dy; return 0; }
WEAK bool widescreen_box_sample(uint64_t vs_hash, uint64_t fs_hash, float *ub0, uint64_t ub0_size, float fx, float fy) {
    (void)vs_hash, (void)fs_hash, (void)ub0, (void)ub0_size, (void)fx, (void)fy;
    return false;
}
// (a draw into a reshaped target: true if a band of the target fades to black, over what was drawn so far, before
// it - band[0] black .. band[1] clear, shares of the target's height from its top)
// (Background fill: games/smm2/native_view.c; false: the game's own drawing)
WEAK bool widescreen_bg_fill(float u[8]) { (void)u; return false; }
WEAK bool renderer_bg_fill_supported(void) { return false; }  // (a renderer that draws the fill: runtime/nvn/renderer.m)
WEAK bool widescreen_band_fade(uint64_t vs_hash, uint64_t fs_hash, float band[2]) { (void)vs_hash, (void)fs_hash, (void)band; return false; }
WEAK void widescreen_set_factor(float f) { (void)f; }
WEAK void widescreen_frame_end(uint64_t frame) { (void)frame; }
WEAK void widescreen_present_crop(uint64_t frame, double shape, float *crop, double *vx, double *vy, double *vw,
                                  double *vh) {
    (void)frame, (void)shape, (void)vx, (void)vy, (void)vw, (void)vh;
    crop[0] = 0, crop[1] = 0, crop[2] = 1, crop[3] = 1;
}
WEAK void widescreen_backdrop_seen(uint64_t hash) { (void)hash; }
WEAK void widescreen_scene_ubo(const float *u, uint64_t size) { (void)u, (void)size; }
WEAK float widescreen_effect_stretch(uint64_t fs_hash) { (void)fs_hash; return 1.0f; }
// (a draw's uniform buffer idx of a stage, as the draw will read it: u is the draw's own copy; true if the game side
// changed it. u NULL: only whether it would)
WEAK bool widescreen_patch_ubo(uint64_t vs_hash, uint64_t fs_hash, int stage, int idx, float *u, uint64_t size) {
    (void)vs_hash, (void)fs_hash, (void)stage, (void)idx, (void)u, (void)size;
    return false;
}

// ---- per-draw effects (renderers): none
WEAK bool mirror_draw(bool composite) { (void)composite; return false; }
WEAK bool pets_hide_item_cursor(void) { return false; }
WEAK bool pot_glow_active(void) { return false; }
WEAK bool pot_level_active(void) { return false; }
WEAK void pot_item_draw(float *m) { (void)m; }
WEAK void pot_probe(const float *m, bool tintable, uint64_t mesh, uint32_t inst) {
    (void)m, (void)tintable, (void)mesh, (void)inst;
}
WEAK bool pot_tint(const float *m, float tint[8], uint64_t mesh) { (void)m, (void)tint, (void)mesh; return false; }
WEAK bool pot_instance_gold(const float *m) { (void)m; return false; }
WEAK void pot_gold_tint(float tint[8]) { (void)tint; }
WEAK void escape_bottle_tint(int kind, const float *ui, uint32_t ui_size, float tint[8]) {
    (void)kind, (void)ui, (void)ui_size, (void)tint;
}

// ---- cosmetic colour choices kept in the settings file (none in the shared runtime besides "Default")
WEAK const char *const g_tunic_colours[N_TUNIC_COLOURS] = {"Default"};
WEAK const char *const g_heart_colours[N_HEART_COLOURS] = {"Default"};
