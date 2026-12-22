// The overlay menu's Mods tab (menu.mm tab_mods): a page choice at the top, then
//   Built-in    the game's own mods (game_mod_toggles, by section) and "Try it now";
//   Installed   the player's mods (runtime/usermods.h), by category, with a search; a mod's row opens its page (on /
//               off, order, its GameBanana page, remove);
//   GameBanana  the game's mods there (runtime/gamebanana.h), most downloaded first or a search; a row opens its page
//               (details, which file, install);
//   Online      the online backend, the game's own settings for it (game_rows) and the app's own rows.
// Rows are the menu's option rows, so a controller, touch and the mouse all work it; B (Esc) leaves a mod's page.
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../game.h"  // GAME_TITLE
#include "../game_rows.h"
#include "imgui.h"
#include "option_rows.h"

extern "C" {
#include "../gamebanana.h"
#include "../usermods.h"
#include "../net/netcfg.h"
}
extern "C" bool launcher_has_settings(void);  // (launcher.mm: the desktop's app rows)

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
    const char *(*why)(void);
} GameModTrigger;
extern "C" int game_mod_triggers(const GameModTrigger **out);
extern "C" bool launcher_settings_rows(void);
extern "C" bool online_rows_available(void);
extern "C" void online_rows(void);
extern "C" void rt_request_reboot(int kind);
void menu_close(void);  // (menu.mm)

// A game's settings that are not switches (runtime/game_rows.h): the Online page draws them under the backend
// choice, since that is what they configure (OpenCourse World's domain and token, games/smm2/mods/ocw.c).
// (no menu_keyboard_run here: it blocks re-presenting frames from the game thread, and these rows are drawn during
// a present - opt_text has its own field, with the on-screen keyboard for a controller)
#define MAX_SHOWN_ROWS 16
#define ROW_SETS 3  // (0: the Online tab's rows; 1: the Online service page's, runtime/ui/online_setup.mm; 2: the
                    //  Advanced tab's OpenCourse World address)
static bool g_row_shown[ROW_SETS][MAX_SHOWN_ROWS];  // a secret row was activated: its field is drawn until the menu closes
// What each text row held when the game last stored it. opt_text reports a change only when Enter confirmed one
// (ImGuiInputTextFlags_EnterReturnsTrue), while ImGui edits the buffer as it is typed: so a field left by clicking
// away, tabbing on, or closing the keyboard showed the new text and kept it in memory, but the game was never told
// to store it - and it was gone at the next start (owner's report on 0.5.5: "credentials would not save"). The
// comparison below notices that the moment the row stops being edited, whichever way it was left.
static char g_row_was[ROW_SETS][MAX_SHOWN_ROWS][256];
static bool g_row_known[ROW_SETS][MAX_SHOWN_ROWS];
extern "C" void game_mod_rows_hide(void) {  // (menu.mm, when the menu closes)
    for (int k = 0; k < ROW_SETS; k++)
        for (int i = 0; i < MAX_SHOWN_ROWS; i++) g_row_shown[k][i] = false;
}
void game_rows_forget(int set) {  // (another page's rows will be drawn in this set: what they held is not known)
    for (int i = 0; i < MAX_SHOWN_ROWS; i++) g_row_known[set][i] = false, g_row_shown[set][i] = false;
}

// A game's rows, drawn (set: which page's, each with its own state); true when one of them was changed
bool game_rows_draw(const GameModRow *r, int n, int set) {
    bool *shown = g_row_shown[set], *known = g_row_known[set];
    char (*was)[256] = g_row_was[set];
    bool changed = false;
    for (int i = 0; i < n; i++) {
        if (!r[i].value && !r[i].text) { opt_section(r[i].label); continue; }
        if (r[i].line) opt_hint(r[i].line);
        if (r[i].value) { changed |= opt_toggle(r[i].label, r[i].value, r[i].def, r[i].desc); continue; }
        // a secret: "set" / "not set" until the row is activated, then the field itself (never masked in place -
        // that would mean swapping the buffer under a live ImGui field)
        if (r[i].secret && i < MAX_SHOWN_ROWS && !shown[i]) {
            if (r[i].line) opt_hint(r[i].line);
            if (opt_action(r[i].label, r[i].text[0] ? "set" : "not set", r[i].desc)) shown[i] = true;
            continue;
        }
        // max_len is in characters, as the game's own keyboard limit is: cut at the boundary after the last one,
        // never inside one (a domain is ASCII, but nothing here promises that)
        if (r[i].max_len > 0 && !opt_text_editing(r[i].label)) {
            int chars = 0;
            for (char *q = r[i].text; *q; q++) {
                if (((unsigned char)*q & 0xc0) == 0x80) continue;
                if (chars++ == r[i].max_len) { *q = 0; break; }
            }
        }
        if (i < MAX_SHOWN_ROWS && !known[i]) {  // (first sight: what it already held is not a change)
            snprintf(was[i], sizeof was[0], "%s", r[i].text);
            known[i] = true;
        }
        bool entered = opt_text(r[i].label, r[i].text, (size_t)r[i].cap, r[i].hint, r[i].desc);
        changed |= entered;
        if (entered && i < MAX_SHOWN_ROWS)  // (stored now: not again on the next frame)
            snprintf(was[i], sizeof was[0], "%s", r[i].text);
        // the row is no longer being edited and holds something else than when it was last stored
        else if (i < MAX_SHOWN_ROWS && !opt_text_editing(r[i].label) && strcmp(r[i].text, was[i])) {
            snprintf(was[i], sizeof was[0], "%s", r[i].text);
            changed = true;
        }
    }
    return changed;
}

static void game_rows(void) {
    const GameModRow *r;
    int n = game_mod_rows(&r);
    if (game_rows_draw(r, n, 0)) game_mod_rows_changed();
}

static bool g_back_used;  // B / Esc went to a page here this frame (the menu doesn't close on it)
bool mods_page_used_back(void) { bool u = g_back_used; g_back_used = false; return u; }
static bool back_pressed(void) {
    return ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

static int g_page;             // 0 built-in, 1 installed, 2 GameBanana
static int g_mod = -1;         // the installed mod whose page is open
static int g_gb = 0;           // the GameBanana mod whose page is open (its id)
static int g_gb_file;
static bool g_ask_remove;
static char g_note[300];       // the last action's outcome (turned off another mod, installed...)
static char g_search[96], g_gb_search[96];
static bool g_gb_loaded;

static void fmt_size(uint64_t b, char *out, size_t cap) {
    if (b >= 1 << 30) snprintf(out, cap, "%.1f GB", b / 1073741824.0);
    else if (b >= 1 << 20) snprintf(out, cap, "%.0f MB", b / 1048576.0);
    else snprintf(out, cap, "%.0f KB", b / 1024.0);
}
static bool contains(const char *hay, const char *needle) {
    if (!*needle) return true;
    for (const char *p = hay; *p; p++)
        if (!strncasecmp(p, needle, strlen(needle))) return true;
    return false;
}

// ---------------------------------------------------------------- built-in
// The game's switches laid out (game_mod_items: grouped, plain names, a hint each), the ones of one tab: GMI_MODS
// here, GMI_ADVANCED on the Advanced tab. false: the game has no layout (its switches are listed as they come).
static bool mod_items(int place) {
    const GameModItem *it;
    int n = game_mod_items(&it);
    if (n <= 0) return false;
    bool changed = false;
    const char *group = NULL;
    for (int i = 0; i < n; i++) {
        if (it[i].place != place || !it[i].value) continue;
        if (!group || strcmp(group, it[i].group)) opt_section(group = it[i].group);
        if (it[i].hint) opt_hint(it[i].hint);
        if (it[i].tag) opt_tag(it[i].tag);
        changed |= opt_toggle(it[i].label, it[i].value, it[i].def, it[i].desc);
    }
    if (changed) game_mod_toggles_changed();
    return true;
}

static void page_builtin(void) {
    if (!mod_items(GMI_MODS)) {
        const GameModToggle *t;
        int n = game_mod_toggles(&t);
        if (n > 0 && t[0].value) opt_section("Built-in mods");
        bool changed = false;
        for (int i = 0; i < n; i++) {
            if (!t[i].value) { opt_section(t[i].label); continue; }
            changed |= opt_toggle(t[i].label, t[i].value, t[i].def, t[i].desc);
        }
        if (changed) game_mod_toggles_changed();
    }
    const GameModTrigger *tr;
    int nt = game_mod_triggers(&tr);
    static int choice[16];
    for (int i = 0; i < nt && i < 16; i++) {
        if (i == 0) opt_section("Try it now");
        bool on = !tr[i].available || tr[i].available();
        if (tr[i].nchoices > 0) {
            if (!on) opt_disable_next();
            opt_hint("Which one the row below puts on.");
            opt_choice(tr[i].choice_label ? tr[i].choice_label : tr[i].label, &choice[i], tr[i].choices,
                       tr[i].nchoices, 0, tr[i].desc);
        }
        const char *why = !on && tr[i].why ? tr[i].why() : NULL;
        if (!on) opt_disable_next();
        if (why && *why) opt_action(tr[i].label, why, tr[i].desc, false);
        else if (opt_button(tr[i].label, tr[i].desc) && on && tr[i].trigger) tr[i].trigger(choice[i]);
    }
}

// ---------------------------------------------------------------- installed
static void credit(const UserMod &m, char *out, size_t cap) {
    snprintf(out, cap, "%s%s%s%s%s%s%s%s%s", m.author[0] ? "By " : "", m.author, m.author[0] ? ". " : "",
             m.category[0] ? m.category : "", m.category[0] ? ". " : "", m.license[0] ? "Licence: " : "", m.license,
             m.license[0] ? ". " : "", m.url);
}
static void apply_row(void) {
    if (!usermods_changed_since_start()) return;
    opt_section("Not applied yet");
    if (opt_button("Restart the game to apply",
                   "The changed mods load when the game starts again. This goes back to the start screen: progress "
                   "since your last save is lost."))
        rt_request_reboot(2), menu_close();
}
static void page_mod(int i) {
    UserMod m;
    if (!usermods_get(i, &m)) { g_mod = -1; return; }
    if (back_pressed()) { g_mod = -1, g_ask_remove = false, g_back_used = true; return; }
    char cred[700], desc[1800], conf[400], sz[32];
    credit(m, cred, sizeof cred);
    snprintf(desc, sizeof desc, "%s%s%s", m.description, m.description[0] ? "\n\n" : "", cred);
    opt_section(m.name);
    if (opt_action("< Back to installed mods", "", "Back to the list (B).", false)) { g_mod = -1, g_ask_remove = false; return; }
    bool on = m.enabled;
    int nconf = usermods_conflicts(i, conf, sizeof conf);
    char tdesc[1200];
    snprintf(tdesc, sizeof tdesc, "%s%s%s%s", m.has_romfs ? "Loads this mod's game files at the next start." :
             "This mod has no game files to load.", nconf && !on ? "\n\nIt replaces some of the same files as: " : "",
             nconf && !on ? conf : "", nconf && !on ? ". Turning it on turns those off." : "");
    if (!m.has_romfs) opt_disable_next();
    if (opt_toggle("On", &on, false, tdesc)) {
        char off[400];
        usermods_set_enabled(i, on, off, sizeof off);
        snprintf(g_note, sizeof g_note, "%s%s%s", off[0] ? "Turned off (same files): " : "", off, off[0] ? "." : "");
    }
    if (g_note[0]) opt_action(g_note, "", "", false);
    opt_action("By", m.author[0] ? m.author : "unknown", desc, false);
    if (m.category[0]) opt_action("Category", m.category, desc, false);
    if (m.license[0]) opt_action("Licence", m.license, "The author's licence. Mods are never part of " GAME_TITLE ": "
                                 "each player downloads them.", false);
    fmt_size(m.bytes, sz, sizeof sz);
    char files[64];
    snprintf(files, sizeof files, "%d (%s)", m.nfiles, sz);
    opt_action("Game files", files, "What it replaces or adds in the game's RomFS.", false);
    if (m.has_exefs) opt_action("Code patches", "not loaded yet", "Patches to the game's code (exefs / .ips) aren't supported yet.", false);
    opt_section("Order");
    if (opt_button("Load earlier", "Mods later in the list win where two replace the same file.")) usermods_move(i, -1), g_mod = i > 0 ? i - 1 : i;
    if (opt_button("Load later", "Mods later in the list win where two replace the same file.")) usermods_move(i, 1), g_mod = i + 1 < usermods_count() ? i + 1 : i;
    opt_section("More");
    if (m.url[0] && opt_button("Open its page", m.url)) SDL_OpenURL(m.url);
    if (!g_ask_remove) {
        if (opt_button("Remove", "Deletes the mod from this device.")) g_ask_remove = true;
    } else if (opt_button("Yes, remove it", "Deletes the mod's files from this device.")) {
        usermods_remove(i);
        g_mod = -1, g_ask_remove = false;
    }
}
static void page_installed(void) {
    if (g_mod >= 0) { page_mod(g_mod); return; }
    int n = usermods_count();
    if (usermods_crash_note()[0]) {
        opt_section("Turned off after an error");
        char d[800];
        snprintf(d, sizeof d, "The game stopped with an error while these mods were on, so they're off now: %s. If "
                 "the error wasn't theirs, turn them back on below.", usermods_crash_note());
        opt_action(usermods_crash_note(), "", d, false);
    }
    apply_row();
    if (!n) {
        opt_section("Installed mods");
        opt_action("None yet", "", "Get mods from GameBanana (the next page), or copy a mod's folder into the data "
                   "folder's mods/ (its files in mods/<name>/romfs).", false);
        return;
    }
    opt_section("Installed mods");
    opt_text("Search installed", g_search, sizeof g_search, "name, author, category", "Shows only the mods that match.");
    // by category: each one once, in the order first seen
    char cats[32][64];
    int nc = 0;
    for (int i = 0; i < n; i++) {
        UserMod m;
        if (!usermods_get(i, &m)) continue;
        const char *c = m.category[0] ? m.category : "Other";
        bool seen = false;
        for (int k = 0; k < nc && !seen; k++) seen = !strcmp(cats[k], c);
        if (!seen && nc < 32) snprintf(cats[nc++], sizeof cats[0], "%s", c);
    }
    for (int k = 0; k < nc; k++) {
        bool header = false;
        for (int i = 0; i < n; i++) {
            UserMod m;
            if (!usermods_get(i, &m) || strcmp(m.category[0] ? m.category : "Other", cats[k])) continue;
            if (!contains(m.name, g_search) && !contains(m.author, g_search) && !contains(cats[k], g_search)) continue;
            if (!header) opt_section(cats[k]), header = true;
            char label[260], cred[700], desc[2000], conf[300];
            snprintf(label, sizeof label, "%s%s%s", m.name, m.author[0] ? "  -  " : "", m.author);
            credit(m, cred, sizeof cred);
            int nconf = m.enabled ? 0 : usermods_conflicts(i, conf, sizeof conf);
            snprintf(desc, sizeof desc, "%s%s%s%s%s%s", m.description, m.description[0] ? "\n\n" : "", cred,
                     nconf ? "\n\nShares files with: " : "", nconf ? conf : "", m.has_exefs ? "\n\nIts code patches aren't loaded." : "");
            ImGui::PushID(i);
            if (opt_action(label, m.enabled ? "On" : nconf ? "Off (conflict)" : "Off", desc, false)) g_mod = i, g_note[0] = 0;
            ImGui::PopID();
        }
    }
}

// ---------------------------------------------------------------- GameBanana
static bool installed_gb(int id, bool *on) {
    int n = usermods_count();
    for (int i = 0; i < n; i++) {
        UserMod m;
        if (usermods_get(i, &m) && m.gb_id == id) { if (on) *on = m.enabled; return true; }
    }
    return false;
}
static void install_status_row(void) {
    int id;
    float p;
    char msg[200];
    GbState st = gb_install_state(&id, &p, msg, sizeof msg);
    if (!msg[0] || !strcmp(msg, "Starting")) return;
    char val[32] = "";
    if (st == GB_BUSY && p >= 0) snprintf(val, sizeof val, "%.0f%%", p * 100);
    opt_action(msg, val, st == GB_BUSY ? "Downloading and unpacking happen on this device. Select to cancel." : "", false);
    if (st == GB_BUSY && ImGui::IsItemClicked()) gb_install_cancel();
}
static void page_gb_mod(int id) {
    if (back_pressed()) { g_gb = 0, g_back_used = true; return; }
    GbMod m;
    bool have = gb_get(id, &m);
    if (!have) gb_details(id);
    opt_section(have ? m.name : "Loading...");
    if (opt_action("< Back to GameBanana", "", "Back to the list (B).", false)) { g_gb = 0; return; }
    if (!have) return;
    char desc[1600], v[64];
    snprintf(desc, sizeof desc, "%s\n\nBy %s on GameBanana: gamebanana.com/mods/%d%s%s", m.text, m.author, id,
             m.license[0] ? ". Licence: " : "", m.license);
    opt_action("By", m.author, desc, false);
    if (m.category[0]) opt_action("Category", m.category, desc, false);
    snprintf(v, sizeof v, "%d", m.downloads);
    opt_action("Downloads", v, desc, false);
    if (m.license[0]) opt_action("Licence", m.license, "The author's licence. The mod is downloaded onto this device "
                                 "only; it is never part of " GAME_TITLE ".", false);
    opt_section("Install");
    if (m.nfiles > 1) {
        static const char *names[GB_MAX_FILES];
        static char labels[GB_MAX_FILES][200];
        for (int i = 0; i < m.nfiles; i++) {
            char sz[32];
            fmt_size(m.file_size[i], sz, sizeof sz);
            snprintf(labels[i], sizeof labels[i], "%s (%s)", m.file_name[i], sz);
            names[i] = labels[i];
        }
        if (g_gb_file >= m.nfiles) g_gb_file = 0;
        opt_choice("File", &g_gb_file, names, m.nfiles, 0, m.file_desc[g_gb_file][0] ? m.file_desc[g_gb_file] :
                   "The mod has several downloads (versions or parts): which one to install.");
    } else if (m.nfiles == 1) {
        char sz[32];
        fmt_size(m.file_size[0], sz, sizeof sz);
        opt_action("File", sz, m.file_name[0], false);
        g_gb_file = 0;
    }
    bool on = false, inst = installed_gb(id, &on);
    int busy_id;
    bool busy = gb_install_state(&busy_id, NULL, NULL, 0) == GB_BUSY;
    if (busy || !m.nfiles) opt_disable_next();
    if (opt_button(inst ? "Install again" : "Install and turn on",
                   "Downloads the mod from GameBanana onto this device, unpacks it and turns it on (another mod that "
                   "replaces the same files goes off). It loads at the next start."))
        gb_install(id, g_gb_file, true);
    install_status_row();
    char url[80];
    snprintf(url, sizeof url, "https://gamebanana.com/mods/%d", id);
    if (opt_button("Open on GameBanana", url)) SDL_OpenURL(url);
}
static void page_gb(void) {
    if (!gb_available()) { opt_section("GameBanana"); opt_action("Not for this game", "", "", false); return; }
    if (g_gb) { page_gb_mod(g_gb); return; }
    if (!g_gb_loaded) gb_refresh(NULL), g_gb_loaded = true;
    opt_section("GameBanana");
    if (opt_text("Search GameBanana", g_gb_search, sizeof g_gb_search, "name", "Searches GameBanana's mods for this game."))
        gb_refresh(g_gb_search);
    if (g_gb_search[0] && opt_button("Most downloaded", "Back to the most downloaded mods."))
        g_gb_search[0] = 0, gb_refresh(NULL);
    install_status_row();
    char msg[160];
    GbState st = gb_list_state(msg, sizeof msg);
    static GbMod list[100];
    int n = st == GB_BUSY ? 0 : gb_list(list, 100);
    if (st != GB_IDLE || !n) {
        opt_action(msg[0] ? msg : "Nothing found", "", "Mods are listed from GameBanana's public site. Downloads go onto "
                   "this device only; each mod's author and licence are shown on its page.", false);
        if (st == GB_ERROR && opt_button("Try again", "")) gb_refresh(g_gb_search);
    }
    opt_section(g_gb_search[0] ? "Results" : "Most downloaded");
    for (int i = 0; i < n; i++) {
        bool on = false, inst = installed_gb(list[i].id, &on);
        char label[260], desc[1500];
        snprintf(label, sizeof label, "%s  -  %s", list[i].name, list[i].author);
        if (list[i].details)
            snprintf(desc, sizeof desc, "%s. %d downloads.%s%s\n\n%s", list[i].category, list[i].downloads,
                     list[i].license[0] ? " Licence: " : "", list[i].license, list[i].text);
        else snprintf(desc, sizeof desc, "%s. By %s.", list[i].category, list[i].author);
        ImGui::PushID(list[i].id);
        if (opt_action(label, inst ? (on ? "On" : "Installed") : "", desc, false)) g_gb = list[i].id, g_gb_file = 0;
        if (ImGui::IsItemFocused() && !list[i].details) gb_details(list[i].id);  // (the pane fills in)
        ImGui::PopID();
    }
}

// ---------------------------------------------------------------- the tab
// (tests) LARECOMP_MODS_PAGE=<0..3>: the page shown first; RECOMP_GB_INSTALL=<mod id>[:<file>]: install that mod from
// GameBanana in the background at the first look at the tab (game_boot also calls mods_page_test)
void mods_page_test(void) {
    static bool done;
    if (done) return;
    done = true;
    if (const char *p = getenv("LARECOMP_MODS_PAGE")) g_page = atoi(p);
    if (const char *p = getenv("LARECOMP_MODS_MOD")) g_mod = atoi(p);   // (an installed mod's page open)
    if (const char *p = getenv("LARECOMP_MODS_GB")) g_gb = atoi(p);     // (a GameBanana mod's page open)
    if (getenv("RECOMP_GB_INSTALL")) {  // (a list: id[:file],...; one after another; RECOMP_GB_INSTALL_OFF=1: installed off)
        static pthread_t t;
        pthread_create(&t, NULL, [](void *) -> void * {
            const char *g = getenv("RECOMP_GB_INSTALL");
            bool on = !getenv("RECOMP_GB_INSTALL_OFF");
            for (const char *p = g; p && *p;) {
                int id = 0, fi = 0;
                if (sscanf(p, "%d:%d", &id, &fi) >= 1 && id > 0) {
                    gb_install(id, fi, on);
                    SDL_Delay(200);
                    char msg[200];
                    while (gb_install_state(NULL, NULL, msg, sizeof msg) == GB_BUSY) SDL_Delay(200);
                    fprintf(stderr, "[gamebanana] test install %d:%d: %s\n", id, fi, msg);
                }
                p = strchr(p, ',');
                if (p) p++;
            }
            fprintf(stderr, "[gamebanana] test installs done\n");
            return NULL;
        }, NULL);
        pthread_detach(t);
    }
}
void mods_page(void) {
    mods_page_test();
    char installed[40];
    snprintf(installed, sizeof installed, "My mods (%d)", usermods_count());
    const char *pages[] = {"Built-in", installed, "Get mods"};
    int np = gb_available() ? 3 : 2;
    if (g_page >= np) g_page = 0;
    int page = g_page;
    opt_hint(np == 3 ? "Built-in mods, the mods you added, or more from GameBanana." : "Built-in mods, or the mods you added.");
    opt_choice("Show", &page, pages, np, 0, "Built-in: this program's own mods (SMM1's features and more). My mods: "
               "mods you added (they load at the next start). Get mods: download more from GameBanana.");
    if (page != g_page) g_mod = -1, g_gb = 0;  // (another page: no mod's page open)
    g_page = page;
    switch (g_page) {
    case 0: page_builtin(); break;
    case 1: page_installed(); break;
    default: page_gb(); break;
    }
}

// ---------------------------------------------------------------- the offline course pack (runtime/game_rows.h)
// The game's optional course pack (SMM2: games/smm2/mods/course_pack.c; 0.7.20, recomp/docs/course-supply.md), on
// the Online tab ("Offline courses": every row) and on the first-start Online service page (page: "Offline courses
// (optional)", the size alone and what it is doing). Nothing when the game or the build has no pack.
static void free_text(unsigned long long b, char *out, size_t cap) {
    if (!b) snprintf(out, cap, "not known");
    else if (b >= 1000000000ull) snprintf(out, cap, "%.1f GB", b / 1e9);
    else snprintf(out, cap, "%llu MB", b / 1000000ull);
}
// The SIZE ring: from None the first step goes to the suggested size (10,000), not the smallest; with a pack on the
// device None isn't on it (DELETE, with its confirmation, removes it - a ring step must not)
static void pack_size_ring(const GameCoursePack &p, const char *label, const char *desc) {
    bool has = p.have > 0 || p.state == GCP_DOWNLOADING || p.state == GCP_PAUSED || p.state == GCP_READY;
    int first = has ? 1 : 0, v = p.size - first;
    if (v < 0) v = 0;
    if (opt_choice(label, &v, p.sizes + first, p.nsizes - first, 0, desc, false)) {
        int size = v + first;
        if (p.size == 0 && size == 1 && p.suggested > 0 && p.suggested < p.nsizes) size = p.suggested;
        game_course_pack_set(size, -1);
    }
}
void course_pack_rows(bool page) {
    GameCoursePack p;
    if (!game_course_pack(&p) || p.nsizes <= 0) return;
    char fr[32], d[1600];
    free_text(p.free_bytes, fr, sizeof fr);
    if (page) {
        opt_section("Offline courses (optional)");
        snprintf(d, sizeof d, "Archived courses kept on this device for SMM1's 100 Mario Challenge, for when your "
                 "service isn't chosen, isn't answering or is slow, and for Expert and Super Expert, where services have few. "
                 "From TheGreatRambler's archive of Course World up "
                 "to February 2022 (CC BY-NC-SA 4.0), downloaded from Hugging Face. %s suggested. Downloads in the "
                 "background; you can play meanwhile. Change or delete it later: Online, Offline courses.\n\nFree on "
                 "this device: %s.\n\n%s", p.suggested > 0 && p.suggested < p.nsizes ? p.sizes[p.suggested] : "",
                 fr, p.credit ? p.credit : "");
        pack_size_ring(p, "Course pack", d);
        if (p.state != GCP_NONE) opt_action(p.status, "", p.desc, false);
        return;
    }
    opt_section("Offline courses");
    opt_hint("Where 100 Mario's next courses come from right now.");
    opt_action("Challenge courses", p.supply ? p.supply : "", p.supply_desc ? p.supply_desc : "");
    opt_hint("Archived courses kept on this device, for 100 Mario.");
    opt_action("Course pack", p.status, p.desc);
    snprintf(d, sizeof d, "How many archived courses to keep on this device (the MB are what they take on it). More "
             "downloads only the difference; fewer deletes some. %s suggested.\n\nFree on this device: %s.",
             p.suggested > 0 && p.suggested < p.nsizes ? p.sizes[p.suggested] : "", fr);
    opt_hint("How many archived courses to keep on this device.");
    pack_size_ring(p, "Size", d);
    if (p.state == GCP_DOWNLOADING) {
        char pct[16];
        snprintf(pct, sizeof pct, "%d%%", p.percent);
        if (opt_action("Cancel download", pct, "Pauses the download. DOWNLOAD goes on from where it was."))
            game_course_pack_download(false);
    } else if (p.size > 0 && p.state != GCP_READY) {
        if (opt_button("Download", "Downloads in pieces from Hugging Face, a few seconds apart; if it stops (no "
                       "connection, the app closed) it goes on from where it was."))
            game_course_pack_download(true);
    }
    static const char *const uses[] = {"When needed", "Never"};
    int use = p.use;
    opt_hint("When needed: when your service has none ready or isn't answering.");
    if (opt_choice("Use it", &use, uses, 2, 0, "When needed: your service's courses first; the pack when it has none "
                   "ready or isn't answering, and for Expert and Super Expert, where services have few. Never: the "
                   "pack stays on this device and 100 Mario doesn't deal from it. SMM2's Endless Challenge stays your "
                   "service's own either way.", false))
        game_course_pack_set(-1, use);
    // (something on the device to delete: a planned pack with nothing fetched goes back to None on SIZE)
    if (p.have || p.bytes || p.state == GCP_DOWNLOADING || p.state == GCP_PAUSED || p.state == GCP_READY ||
        p.state == GCP_MISSING) {
        char mb[48];
        snprintf(mb, sizeof mb, "%llu MB", (p.bytes + 500000ull) / 1000000ull);
        if (opt_action("Delete the course pack", p.delete_armed ? "Press again to delete" : mb,
                       "Removes the pack's courses from this device (a course a 100 Mario run has already dealt stays "
                       "until the run is over). Press twice."))
            game_course_pack_delete();
    }
    opt_action("About these courses", "CC BY-NC-SA 4.0", p.credit ? p.credit : "");
}

// The Online tab (owner, 2026-10-30: the Mods tab's Online page was hard to find; 2026-12-17: one place for everything
// online). One "Online service" row - it was two, "Choose a service" and "Online backend", for the same thing (the
// game's rules: games/smm2/mods/online_rules.h OsService) - with the chosen service's own fields under it, then the
// offline course pack, then the app's update check (desktop). OpenCourse World's optional address is on the Advanced
// tab (mods_advanced_rows).
extern "C" void menu_online_setup_open(bool at_start);  // (menu.mm)
extern "C" bool launcher_update_rows(void);             // (launcher.mm)
extern "C" bool launcher_files_rows(void);
static char g_service_note[400];

// The chosen service's text rows, without (advanced: only) OpenCourse World's optional address
static int service_rows(int service, bool advanced, GameModRow *out, int room) {
    const GameModRow *r;
    int n = game_online_service_rows(service, &r), m = 0;
    for (int i = 0; i < n && m < room; i++) {
        bool addr = r[i].text && !strcmp(r[i].label, "Address") && r[i].hint && !strcmp(r[i].hint, "ask the resolver");
        if (addr == advanced) out[m++] = r[i];
    }
    return m;
}

// 100 Mario's course source (runtime/game_rows.h GameCourseSource; owner 2026-12-21: opt in, SMM2 courses by default):
// on the Online tab above the offline pack, since it is where 100 Mario's courses come from.
static void course_source_rows(void) {
    GameCourseSource c;
    if (!game_course_source(&c) || c.nchoices <= 0) return;
    opt_section("100 Mario courses (experimental)");
    int use = c.use;
    opt_tag("Restart");
    opt_hint(c.hint);
    if (opt_choice("Courses from", &use, c.choices, c.nchoices, 0, c.desc, false) && use != c.use)
        game_course_source_set(use);
    if (c.status && c.status[0]) opt_action(c.status, "", c.status_desc ? c.status_desc : "", false);
}

void online_page(void) {
    GameOnlineSetup s;
    if (game_online_setup(&s) && s.nservices > 0) {
        opt_section("Online service");
        const char *names[8];
        int k = 0;
        for (int i = 0; i < s.nservices && k < 8; i++) names[k++] = s.services[i];
        int cur = s.service, was = cur;  // (-1: none chosen yet - no segment lit)
        char desc[1600];
        int dn = snprintf(desc, sizeof desc, "Where Course World, the Endless Challenge and 100 Mario get their courses.");
        for (int i = 0; i < s.n && dn < (int)sizeof desc; i++) {
            char name[96];
            snprintf(name, sizeof name, "%s", s.c[i].label);
            if (char *q = strstr(name, " (")) *q = 0;
            dn += snprintf(desc + dn, sizeof desc - dn, "\n\n%s: %s", name, s.c[i].line);
        }
        if (dn < (int)sizeof desc)
            snprintf(desc + dn, sizeof desc - dn, "\n\nUntil you choose, Course World has only this device's own courses. "
                     "A change takes effect when the game restarts.");
        opt_tag("Restart");
        opt_hint(s.service < 0 ? "Not chosen yet: Course World has only this device's courses."
                               : "Where Course World, Endless and 100 Mario courses come from.");
        if (opt_choice("Service", &cur, names, k, cur, desc, false) && cur != was && cur >= 0) {
            game_online_service_choose(cur, g_service_note, sizeof g_service_note);
            game_rows_forget(0), game_rows_forget(2);
        }
        if (s.service >= 0) {
            static GameModRow rows[8];
            int n = service_rows(s.service, false, rows, 8);
            opt_indent(1);
            if (n > 0 && game_rows_draw(rows, n, 0)) game_online_service_rows_changed(s.service);
            opt_indent(-1);
        }
        if (g_service_note[0]) opt_action(g_service_note, "", "", false);
        if (net_backend_restart_needed()) {
            opt_hint("Progress since your last save is lost.");
            if (opt_action("Restart the game now", "Restart",
                           "The online service you chose takes effect when the game starts again. Progress since your "
                           "last save is lost."))
                rt_request_reboot(1 /* RT_REBOOT_GAME */), menu_close();
        }
    } else if (online_rows_available()) {
        online_rows();  // (a game without the service page: the backend row alone)
    }
    course_source_rows();
    course_pack_rows(false);
    launcher_update_rows();
}

// The Advanced tab's rows of the game's (menu.mm tab_advanced): its technical switches (preload, the word filter,
// broken courses), OpenCourse World's optional address, and the app's game files (desktop)
void mods_advanced_rows(void) {
    mod_items(GMI_ADVANCED);
    GameOnlineSetup s;
    if (game_online_setup(&s) && s.service >= 0) {
        static GameModRow rows[4];
        int n = service_rows(s.service, true, rows, 4);
        if (n > 0) {
            opt_section("OpenCourse World");
            if (game_rows_draw(rows, n, 2)) game_online_service_rows_changed(s.service);
        }
    }
    if (launcher_has_settings()) {
        opt_section("App");
        launcher_files_rows();
    }
}
