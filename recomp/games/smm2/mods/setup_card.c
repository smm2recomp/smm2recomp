// The setup screen's "Online and settings" card, SMM2's side (runtime/game_rows.h GameSetupCard; drawn by
// runtime/ui/launcher.mm). Owner, 2026-12-08: "the initial setup screen ... have the most useful settings show up so
// the user can choose including setting up OCW from the start" (DECISIONS.md, "the launcher's setup page asks the
// online service and the main settings").
//
// It offers the first-start Online service page's choices (online_setup.c: the same names and sentences) with
// OpenCourse World's domain and token and a course server's address and token, then 100 Mario, All difficulties
// open, the Mystery Mushroom costumes and the offline course pack's size. The rules of what a choice writes are
// online_rules.c's (os_card_pick, os_card_writes: tested on their own); this file reads the settings, keeps the
// card's state and writes what changed.
//
// The card is up before the game has started in this process (or after Quit to Start Screen, when it has), so it
// reads everything from the files - smm2mods.ini, ocw-config.json - and never the running game's state: reading
// that (mod_settings_load, the network settings) would fix it at what it was before the card's choice. What it
// writes goes to the same files the game reads when it starts; once the game has run, also into the settings in
// memory (mod_settings_note), which it doesn't read again.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"
#include "online_rules.h"
#include "supply_rules.h"
#include "../../../runtime/game_rows.h"
#include "../../../runtime/net/netcfg.h"
#include "../../../runtime/net/nextendo.h"
#include "../../../runtime/platform.h"

extern const char *const os_page_label[OS_PAGE_COUNT];  // online_setup.c
extern const char *const os_page_line[OS_PAGE_COUNT];
int ocw_card_rows(GameModRow *out, int room);  // ocw.c
bool ocw_card_save(void);
void costumes_set_setting(bool on);            // costume.c

static GameSetupCard g_card;
static bool g_loaded;
static char g_note[300];

// smm2mods.ini as it is now (RECOMP_MOD_INI: another file, as settings.c)
static struct {
    bool found;
    char setup[16], backend[16], courses[16], course_world[16], ruleset[16], server[256], token[160];
    bool courses_set, server_set;
    int unlock_all, course_pack, costumes;  // (-1: not set)
} g_ini;

static void ini_read(void) {
    memset(&g_ini, 0, sizeof g_ini);
    g_ini.unlock_all = g_ini.costumes = -1;
    FILE *f = fopen(getenv("RECOMP_MOD_INI") ? getenv("RECOMP_MOD_INI") : "smm2mods.ini", "r");
    g_ini.found = f != NULL;
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '='), *e;
        if (line[0] == '#' || !eq) continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        for (e = eq + 1 + strlen(eq + 1); e > eq + 1 && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ');) *--e = 0;
        if (!strcmp(k, "online_setup")) snprintf(g_ini.setup, sizeof g_ini.setup, "%s", v);
        else if (!strcmp(k, "backend")) snprintf(g_ini.backend, sizeof g_ini.backend, "%s", v);
        else if (!strcmp(k, "course_world")) snprintf(g_ini.course_world, sizeof g_ini.course_world, "%s", v);
        else if (!strcmp(k, "ruleset")) snprintf(g_ini.ruleset, sizeof g_ini.ruleset, "%s", v);
        else if (!strcmp(k, "token")) snprintf(g_ini.token, sizeof g_ini.token, "%s", v);
        else if (!strcmp(k, "courses")) snprintf(g_ini.courses, sizeof g_ini.courses, "%s", v), g_ini.courses_set = true;
        else if (!strcmp(k, "server")) snprintf(g_ini.server, sizeof g_ini.server, "%s", v), g_ini.server_set = true;
        else if (!strcmp(k, "unlock_all")) g_ini.unlock_all = atoi(v) != 0;
        else if (!strcmp(k, "costumes")) g_ini.costumes = atoi(v) != 0;
        else if (!strcmp(k, "course_pack")) g_ini.course_pack = sr_pack_size_index(v);
    }
    if (f) fclose(f);
}

static int backend_setting(void) {  // (backend= as netcfg.c reads it; unset or unknown: ours)
    for (int i = 0; i < NET_BACKEND_COUNT; i++)
        if (!strcmp(g_ini.backend, net_backend_key((NetBackend)i))) return i;
    return !strcmp(g_ini.backend, "localnex") || !strcmp(g_ini.backend, "local_nex") ? NET_BACKEND_LOCAL_NEX
                                                                                       : NET_BACKEND_OURS;
}

// The card's state, and what it opened with (only what changed is written)
static int g_initial;
static bool t_hundred, t_unlock_all, t_costumes, i_hundred, i_unlock_all, i_costumes;
static int i_size;
static char g_server[256], g_token[160], i_server[256], i_token[160];
static GameModRow g_switches[3];
static const char *g_sizes[SR_PACK_SIZES];  // (the pack's: none in a build without it)

static const char *const MORE[OS_PAGE_COUNT] = {
    [OS_OCW] = "",
    [OS_NEXTENDO] = "You sign in with your free account on a page when the game starts.",
    [OS_SERVER] = "",
};

static void load(void) {
    ini_read();
    int current = os_current(backend_setting(), g_ini.courses, g_ini.courses_set, g_ini.course_world);
    g_initial = os_card_pick(g_ini.found, g_ini.setup, current);
    GameSetupCard *c = &g_card;
    memset(c, 0, sizeof *c);
    c->n = OS_PAGE_COUNT;
    c->label = os_page_label, c->line = os_page_line, c->more = MORE;
    c->keep = g_initial == OS_CARD_KEEP;
    c->kept = "Your online settings stay as they are. The game's menu has them (Online).";
    c->later = "The game asks when it starts. Until you choose, Course World has only this device's own courses.";
    c->pick = g_initial;
    c->link = "https://opencourse.world", c->link_choice = OS_OCW;
    c->link_text = "Your domain and token come from opencourse.world.";

    // (the defaults are settings.c's and costume.c's: 100 Mario and All difficulties open on, costumes off)
    t_hundred = i_hundred = strcmp(g_ini.ruleset, "smm2") != 0;
    t_unlock_all = i_unlock_all = g_ini.unlock_all != 0;
    t_costumes = i_costumes = g_ini.costumes == 1;
    // (the Mods tab's words, shorter: settings.c mod_toggles, costume.c)
    g_switches[0] = (GameModRow){.label = "100 Mario Challenge (SMM1)",
                                 .desc = "Challenge Modes opens SMM1's 100 Mario Challenge: 100 lives, SMM1's rules "
                                         "and screens; ZL / ZR switch to SMM2's own Endless Challenge. Off: SMM2's "
                                         "Endless Challenge only.",
                                 .value = &t_hundred, .def = true};
    g_switches[1] = (GameModRow){.label = "All difficulties open",
                                 .desc = "Expert and Super Expert can be played from the start. Off: SMM1's unlocks "
                                         "(Expert after a won Normal run, Super Expert after a won Expert run).",
                                 .value = &t_unlock_all, .def = true};
    g_switches[2] = (GameModRow){.label = "Mystery Mushroom costumes",
                                 .desc = "SMM1's costumes in Super Mario Bros. style courses; a won 100 Mario "
                                         "Challenge gives a new one. Needs your SMM1 dump (3).",
                                 .value = &t_costumes, .def = false};
    c->switches = g_switches, c->nswitches = 3;

#ifdef RECOMP_EMBED_SERVER  // (the pack needs the course server built into the app: course_pack.c pack_built)
    static char g_size_labels[SR_PACK_SIZES][64];
    for (int i = 0; i < SR_PACK_SIZES; i++)
        sr_pack_size_label(i, 0, g_size_labels[i], sizeof g_size_labels[i]), g_sizes[i] = g_size_labels[i];
    c->sizes = g_sizes, c->nsizes = SR_PACK_SIZES;
#endif
    c->size = i_size = g_ini.course_pack;
    c->suggested = SR_PACK_SUGGESTED;
    static char pack_line[300];
    snprintf(pack_line, sizeof pack_line, "Courses kept on this device for 100 Mario when the online service doesn't "
             "answer; %s suggested. The download starts in the background once the game runs (Online, Offline "
             "courses shows how far).", g_sizes[SR_PACK_SUGGESTED] ? g_sizes[SR_PACK_SUGGESTED] : "10,000 courses");
    c->pack_line = pack_line;

    snprintf(g_server, sizeof g_server, "%s", g_ini.server_set ? g_ini.server : "");
    snprintf(g_token, sizeof g_token, "%s", g_ini.token);
    snprintf(i_server, sizeof i_server, "%s", g_server);
    snprintf(i_token, sizeof i_token, "%s", g_token);
    c->note = g_note;
    g_loaded = true;
}

GameSetupCard *game_setup_card(void) {
    if (!g_loaded) load();
    return &g_card;
}

int game_setup_card_rows(int choice, const GameModRow **out) {
    static GameModRow rows[4];
    int n = 0;
    if (choice == OS_OCW) n = ocw_card_rows(rows, 4);
    else if (choice == OS_SERVER) {  // (online_setup.c's rows, on the card's own buffers)
        rows[0] = (GameModRow){.label = "Address", .desc = "Your course server's address, e.g. http://192.168.1.20:8080 "
                               "(mmk server). Plain http.", .text = g_server, .cap = sizeof g_server,
                               .hint = "http://...", .max_len = (int)sizeof g_server - 1};
        rows[1] = (GameModRow){.label = "Token", .desc = "Your account's token on that server (mmk register NAME "
                               "--server URL). Never written to a log.", .text = g_token, .cap = sizeof g_token,
                               .hint = "not set", .secret = true, .max_len = (int)sizeof g_token - 1};
        n = 2;
    }
    *out = n ? rows : NULL;
    return n;
}

// One line into smm2mods.ini, and into the settings in memory once the game has read them
static void write1(const char *key, const char *val, char *said, size_t cap) {
    mod_ini_set(key, val);
    mod_settings_note(key, val);
    // (the keys written here carry no secrets - a token goes through write_secret)
    snprintf(said + strlen(said), cap - strlen(said), " %s=%s", key, val);
}
static void write_secret(const char *key, const char *val, char *said, size_t cap) {
    mod_ini_set(key, val);
    mod_settings_note(key, val);
    snprintf(said + strlen(said), cap - strlen(said), " %s=(set)", key);
}

void game_setup_card_save(void) {
    if (!g_loaded) return;
    GameSetupCard *c = &g_card;
    char said[600] = "";
    g_note[0] = 0;
    // the settings first (whether any is written decides what a new player's online_setup= must be)
    OsWrite w[8];
    int n = 0;
    if (t_hundred != i_hundred) w[n++] = (OsWrite){"ruleset", t_hundred ? "hundred" : "smm2"};
    if (t_unlock_all != i_unlock_all) w[n++] = (OsWrite){"unlock_all", t_unlock_all ? "1" : "0"};
    if (c->size != i_size && c->size >= 0 && c->size < SR_PACK_SIZES) {
        // (the pack's own check, course_pack.c apply_size: a size that doesn't fit is not saved, and says why)
        uint64_t need, fr = plat_free_bytes(".");
        if (sr_pack_space_ok(sr_pack_sizes[c->size], 0, 0, fr, &need)) {
            w[n++] = (OsWrite){"course_pack", sr_pack_size_value(c->size)};
        } else {
            char why[120];
            sr_space_text(need, fr, why, sizeof why);
            snprintf(g_note, sizeof g_note, "%s: %s The course pack wasn't changed.", g_sizes[c->size], why);
            LOG("[mod] setup screen: course pack %s refused: %s\n", sr_pack_size_value(c->size), why);
            c->size = i_size;
        }
    }
    bool costumes = t_costumes != i_costumes;
    bool other = n > 0 || costumes;

    // the online service (online_rules.h os_card_writes): OpenCourse World's domain and token first, in their file
    bool ocw_saved = ocw_card_save();
    const GameModRow *r;
    bool ready = true;
    if (c->pick == OS_OCW) {
        int k = game_setup_card_rows(OS_OCW, &r);
        for (int i = 0; i < k; i++) ready &= r[i].text && r[i].text[0];
    }
    bool nx = c->pick == OS_NEXTENDO && nextendo_signed_in();
    OsWrite ow[OS_MAX_WRITES];
    int m = os_card_writes(c->pick, g_initial, g_ini.found, g_ini.setup, ready, nx, other, ow);
    // a course server of the player's own: its address and token as the page saves them (never empty: an empty
    // server= would stand for a server at "")
    if (c->pick == OS_SERVER && (m || strcmp(g_server, i_server) || strcmp(g_token, i_token))) {
        for (char *p = g_server + strlen(g_server); p > g_server && (p[-1] == ' ' || p[-1] == '/');) *--p = 0;
        for (char *p = g_token + strlen(g_token); p > g_token && p[-1] == ' ';) *--p = 0;
        if (g_server[0] && strcmp(g_server, i_server)) write1("server", g_server, said, sizeof said);
        if (g_token[0] && strcmp(g_token, i_token)) write_secret("token", g_token, said, sizeof said);
    }
    for (int i = 0; i < n; i++) write1(w[i].key, w[i].val, said, sizeof said);
    if (costumes) {
        // (once the game has run, costume.c keeps the switch itself; before, it reads the ini when it starts)
        if (mod_settings_loaded()) costumes_set_setting(t_costumes);
        else mod_ini_set("costumes", t_costumes ? "1" : "0");
        snprintf(said + strlen(said), sizeof said - strlen(said), " costumes=%d", t_costumes);
    }
    for (int i = 0; i < m; i++) write1(ow[i].key, ow[i].val, said, sizeof said);
    LOG("[mod] setup screen: %s%s%s\n", c->pick == OS_CARD_KEEP ? "keep what I have" : c->pick == OS_CARD_LATER ?
        "decide when the game starts" : os_page_label[c->pick], said[0] ? "; saved" : "; nothing to save", said);
    if (ocw_saved) LOG("[mod] setup screen: OpenCourse World's domain and token saved\n");
    load();  // (read again: if the card shows again, what was just written is what it opens with)
}
