// Mod settings (games/smm2/mods/mod.h) and start-up: environment variables win over smm2mods.ini (key=value lines
// in the data folder, next to larecomp.ini). Nothing is on unless asked for.
//
//   RECOMP_MOD_100MARIO=1        hundred=1          100 Mario Challenge on SMM2's Endless Challenge
//   RECOMP_MOD_SERVER=<url>      server=<url>       our course server, plain http (default http://127.0.0.1:8080)
//   RECOMP_MOD_TOKEN=<token>     token=<token>      the account's token (`mmk register NAME --server URL`)
//   RECOMP_MOD_RULESET=<name>    ruleset=<name>     hundred (SMM1's 100 lives, 8/16/16/6 clears; default) or smm2
//   RECOMP_MOD_TIMEOUT_MS=<n>    timeout_ms=<n>     per request (default 8000)
//   RECOMP_MOD_LOG=1             log=1              log requests and overrides
//   RECOMP_MOD_COURSES=<src>     courses=<src>      server (the server above), tgrcode (a server built into the
//                                                   game, fed from TGRCode's archive of SMM2 courses) or local (that
//                                                   built-in server with only its own courses: nothing is fetched).
//                                                   Unset: local (online_rules.h; TGRCode was the default until
//                                                   2026-12-08, when its archive stopped answering: #131)
//   RECOMP_MOD_COURSE_WORLD=<w>  course_world=<w>   with local-nex: mod (the mod answers Course World, the Endless
//                                                   Challenge and 100 Mario while the game's NEX client logs in to
//                                                   the backend: hybrid) or backend (split, hybrid.h)
//                                unlock_all=0       SMM1's 100 Mario locks (Expert after a won Normal run...; with SMM1's
//                                                   screens); default 1: every difficulty open
//   RECOMP_MOD_PRELOAD=0         preload=0          don't fetch the next Endless courses ahead (on by default;
//                                                   course_preload.h)
//                                ocw_cache=0        OCW: the game's own GetObject even when the preload holds the
//                                                   course's file (on by default; ocw.c)
//                                online_setup=<w>   the first-start "Online service" page's answer (online_rules.h:
//                                                   absent or later: it shows; never, or the service chosen: not;
//                                                   nextendo, gone since #152: rewritten to later)
//   RECOMP_MOD_CHALLENGE=service challenge=service  with OCW: Challenge Modes all the service's, as before
//                                                   0.7.20 (no 100 Mario). Unset: split - SMM1's 100 Mario Challenge
//                                                   from the built-in server next to the service's own Endless
//                                                   Challenge (hybrid.h hy_mode_split, docs/course-supply.md)
//   RECOMP_MOD_COURSE_PACK=<n>   course_pack=<n>    the offline course pack (0.7.20, course_pack.c): none (default)
//                                                   or a number of courses (1000, 5000, 10000, 25000, 50000)
//                                course_pack_use=<u> fallback ("When needed", default) or never
//   RECOMP_MOD_SMM1_COURSES=<u>  smm1_courses=<u>   100 Mario's courses: off (SMM2 courses, default), archive (the SMM1
//                                                   archive's, converted on this device; supply_rules.h SR_SMM1_DESC)
//                                                   or mix (about half each). With the built-in server only
//                                split_notice=shown "Challenge Modes now has SMM1's 100 Mario Challenge too." was shown
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/stat.h>

#include "mod.h"
#include "../../../runtime/game_rows.h"
#include "hybrid.h"
#include "online_rules.h"
#include "supply_rules.h"
#include "../../../runtime/net/netcfg.h"
#include "../../../runtime/net/online.h"

ModSettings g_mod;
static volatile bool smm2_session;  // Challenge Modes is on SMM2's Endless Challenge (bridge.c)

static void set(const char *key, const char *val) {
    if (!strcmp(key, "hundred")) g_mod.hundred = atoi(val) != 0;
    else if (!strcmp(key, "courses"))
        snprintf(g_mod.courses, sizeof g_mod.courses, "%s", val), g_mod.courses_set = true;
    else if (!strcmp(key, "course_world")) snprintf(g_mod.course_world, sizeof g_mod.course_world, "%s", val);
    else if (!strcmp(key, "server")) snprintf(g_mod.server, sizeof g_mod.server, "%s", val), g_mod.server_set = true;
    else if (!strcmp(key, "token")) snprintf(g_mod.token, sizeof g_mod.token, "%s", val);
    else if (!strcmp(key, "ruleset")) snprintf(g_mod.ruleset, sizeof g_mod.ruleset, "%s", val);
    else if (!strcmp(key, "timeout_ms")) g_mod.timeout_ms = atoi(val);
    else if (!strcmp(key, "log")) g_mod.log = atoi(val) != 0;
    else if (!strcmp(key, "challenge_mode")) g_mod.mode_endless = !strcmp(val, "endless");
    else if (!strcmp(key, "preload")) g_mod.preload = atoi(val) != 0;
    else if (!strcmp(key, "unlock_all")) g_mod.unlock_all = atoi(val) != 0;
    else if (!strcmp(key, "ocw_cache")) g_mod.ocw_cache = atoi(val) != 0;
    else if (!strcmp(key, "online_setup")) snprintf(g_mod.online_setup, sizeof g_mod.online_setup, "%s", val);
    else if (!strcmp(key, "challenge")) g_mod.challenge_service = !strcmp(val, "service");
    else if (!strcmp(key, "course_pack")) g_mod.course_pack = sr_pack_size_index(val);
    else if (!strcmp(key, "course_pack_use")) g_mod.course_pack_use = sr_pack_use(val);
    else if (!strcmp(key, "smm1_courses")) g_mod.smm1_courses = sr_smm1_use(val);
    else if (!strcmp(key, "split_notice")) snprintf(g_mod.split_notice, sizeof g_mod.split_notice, "%s", val);
}

static int settings_done;
bool mod_settings_loaded(void) { return settings_done; }

void mod_settings_load(void) {
    if (settings_done) return;
    settings_done = 1;
    snprintf(g_mod.server, sizeof g_mod.server, "http://127.0.0.1:8080");
    snprintf(g_mod.ruleset, sizeof g_mod.ruleset, "hundred");
    // The mod answers Course World and its login unless the ini says otherwise, on every platform: without an
    // smm2mods.ini (a new player's data folder) the desktop builds used to leave the mod off, and Course World then ran
    // SMM2's own sign-in, asked for a Mii and fell back to the title (user reports, 2026-10-22). Its courses: what the
    // player chose on the first-start "Online service" page (online_setup.c); until then this device's own (courses=
    // unset: the built-in server without a feed). TGRCode, the default from 2026-10-22, is no default any more: its
    // archive answered 502 for days and a new player's Course World, Endless Challenge and 100 Mario had no courses
    // (#131, DECISIONS.md 2026-12-08).
    g_mod.hundred = true;
    g_mod.timeout_ms = 8000;
    g_mod.preload = true;
    g_mod.unlock_all = true;
    g_mod.ocw_cache = true;
    FILE *f = fopen(getenv("RECOMP_MOD_INI") ? getenv("RECOMP_MOD_INI") : "smm2mods.ini", "r");
    g_mod.ini_found = f != NULL;
    if (f) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            char *eq = strchr(line, '='), *e;
            if (line[0] == '#' || !eq) continue;
            *eq = 0;
            for (e = eq + 1 + strlen(eq + 1); e > eq + 1 && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '); ) *--e = 0;
            set(line, eq + 1);
        }
        fclose(f);
    }
    static const struct { const char *env, *key; } envs[] = {
        {"RECOMP_MOD_100MARIO", "hundred"}, {"RECOMP_MOD_SERVER", "server"}, {"RECOMP_MOD_TOKEN", "token"},
        {"RECOMP_MOD_RULESET", "ruleset"},  {"RECOMP_MOD_TIMEOUT_MS", "timeout_ms"}, {"RECOMP_MOD_LOG", "log"},
        {"RECOMP_MOD_COURSES", "courses"},  {"RECOMP_MOD_COURSE_WORLD", "course_world"},
        {"RECOMP_MOD_PRELOAD", "preload"},  {"RECOMP_MOD_CHALLENGE", "challenge"},
        {"RECOMP_MOD_COURSE_PACK", "course_pack"}, {"RECOMP_MOD_SMM1_COURSES", "smm1_courses"},
    };
    for (size_t i = 0; i < sizeof envs / sizeof *envs; i++)
        if (getenv(envs[i].env)) set(envs[i].key, getenv(envs[i].env));
    // Nextendo Network shut down for good (#152, DECISIONS.md 2026-12-16): its settings are rewritten once. backend=
    // nextendo becomes ours (netcfg.c already runs this session as ours, and logged it; RECOMP_NET_BACKEND=nextendo
    // from the environment isn't the ini's and is left), with hundred=1, without which nothing would answer Course
    // World under ours; online_setup=nextendo becomes later, so the page asks again (OpenCourse World pre-selected,
    // and a line on why). A hybrid player's course source (courses=, course_world=mod) stays as it was.
    bool nx_ini = net_backend_retired() && !getenv("RECOMP_NET_BACKEND"), nx_setup = !strcmp(g_mod.online_setup, "nextendo");
    if (nx_ini) {
        mod_ini_set("backend", "ours");
        if (!g_mod.hundred) mod_ini_set("hundred", "1"), g_mod.hundred = true;
    }
    if (nx_setup) {
        snprintf(g_mod.online_setup, sizeof g_mod.online_setup, "%s", os_setup_read("nextendo"));
        mod_ini_set("online_setup", g_mod.online_setup);
    }
    if (nx_ini || nx_setup)
        LOG("[mod] Nextendo Network has shut down (issue #152): smm2mods.ini now says%s%s; Course World from %s\n",
            nx_ini ? " backend=ours" : "", nx_setup ? " online_setup=later (the Online service page asks again)" : "",
            g_mod.courses_set ? g_mod.courses : "this device's own courses until another service is chosen");
    size_t n = strlen(g_mod.server);
    while (n && g_mod.server[n - 1] == '/') g_mod.server[--n] = 0;
    if (strcmp(g_mod.ruleset, "smm2") && strcmp(g_mod.ruleset, "hundred")) snprintf(g_mod.ruleset, sizeof g_mod.ruleset, "hundred");
    if (g_mod.timeout_ms <= 0) g_mod.timeout_ms = 8000;
    extern volatile bool cp_verbose;  // (course_preload.c: its fetches and hits in the log too)
    cp_verbose = g_mod.log;
    snprintf(g_mod.courses, sizeof g_mod.courses, "%s", os_courses(g_mod.courses, g_mod.courses_set));
    smm2_session = g_mod.mode_endless;  // (the mode used last: its rules from the first menu request on)
    HyMode m = hy_mode_split(net_backend(), g_mod.hundred, g_mod.course_world, g_mod.courses_set,
                             g_mod.challenge_service);
    if (m.hybrid)
        LOG("[mod] hybrid: the game logs in to the %s backend (Network Play); Course World, the Endless Challenge and "
            "100 Mario from the mod\n", net_backend_key(net_backend()));
    else if (m.part)
        LOG("[mod] split: Course World, Network Play and SMM2's Endless Challenge from the %s backend; SMM1's 100 Mario "
            "Challenge from this device (built-in server)%s\n", net_backend_key(net_backend()),
            strcmp(g_mod.ruleset, "hundred") ? ", but 100 Mario is off (ruleset smm2)" : "");
    if (m.world && !strcmp(g_mod.courses, "tgrcode"))
        LOG("[mod] 100 Mario Challenge on: courses from TGRCode (built-in server), ruleset %s\n", g_mod.ruleset);
    else if (m.world && !strcmp(g_mod.courses, "local"))
        LOG("[mod] 100 Mario Challenge on: this device's own courses (built-in server, no feed%s), ruleset %s\n",
            g_mod.online_setup[0] ? "" : "; no online service chosen yet", g_mod.ruleset);
    else if (m.world)
        LOG("[mod] 100 Mario Challenge on: server %s, ruleset %s, %s\n", g_mod.server, g_mod.ruleset,
            g_mod.token[0] ? "signed in" : "NO TOKEN (set RECOMP_MOD_TOKEN)");
    if (g_mod.course_pack)
        LOG("[mod] course pack: %s courses, use %s\n", sr_pack_size_value(g_mod.course_pack),
            sr_pack_use_value(g_mod.course_pack_use));
    if (g_mod.smm1_courses)
        LOG("[mod] 100 Mario courses: %s (the SMM1 archive, through a community API with no published terms)\n",
            g_mod.smm1_courses == 1 ? "SMM1 archive" : "mix of SMM2 and the SMM1 archive");
    course_pack_settings_loaded();  // (course_pack.c: its watch - the download goes on after a restart)
}

void mod_settings_note(const char *key, const char *val) {
    if (!settings_done || !strcmp(key, "backend")) return;  // (not read yet: the game reads the ini when it starts)
    if (!strcmp(key, "courses")) mod_switch_courses(val, NULL, NULL);  // (server= / token= noted before it)
    else set(key, val);
}

// ---- courses=tgrcode / local: the course server built into the app (core/crates/embed, runtime/net/embed_server.h;
// it returns false when the build doesn't link it), on a loopback port with a local account; with tgrcode fed from
// TGRCode's course archive (it finds the course key table in the loaded game itself), with local only the courses
// it holds (the player's own, and what an earlier feed brought). One server per process: a second start returns the
// first's address, so the feed is the one of the first request until the app starts again (mod_builtin_feed). If it
// can't start, the mod falls back to server= / token=.
#include "../../../runtime/net/embed_server.h"

static char builtin_feed[160];     // the feed the built-in server started with ("" none yet; "local" for no feed)
static int builtin_smm1 = -1;      // ... and the SMM1 archive's use (smm1_courses=; -1 not started)
int mod_builtin_smm1(void) { return builtin_smm1; }
static char builtin_url[64], builtin_token[160];  // ... where it answers, its local account's token
static volatile bool courses_used;  // a request has gone to the course source this session
const char *mod_builtin_feed(void) { return builtin_feed; }
bool mod_courses_used(void) { return courses_used; }
bool mod_server_named(void) { mod_settings_load(); return g_mod.server_set; }

static volatile bool hub_failed;  // split: the built-in server didn't start (no 100 Mario this session: mode())
static HyMode mode(void);

// The hub's feed for these settings (hybrid.h hy_feed; NULL: no built-in server). OCW's public base from
// ocw-config.json: its domain (and "ip"), never its token.
static const char *builtin_feed_for(HyMode m, char *out, size_t cap) {
    char ocw[160] = "";
    extern bool ocw_public_base(char *out, size_t cap);  // (ocw.c)
    if (m.part && net_backend() == NET_BACKEND_OCW) ocw_public_base(ocw, sizeof ocw);
    return hy_feed(net_backend(), m, g_mod.courses, ocw, out, cap);
}

static void start_builtin_server(void) {
    char url[256], token[160], feed[160];
    const char *name = getenv("RECOMP_USER_NAME") ? getenv("RECOMP_USER_NAME") : "Player";
    HyMode m = mode();
    if (!builtin_feed_for(m, feed, sizeof feed)) return;
    // (the SMM1 archive in front of the feed when the player chose it: the hub's split_smm1)
    char hub_feed[200];
    int smm1 = g_mod.ruleset[0] && !strcmp(g_mod.ruleset, "hundred") ? g_mod.smm1_courses : 0;
    sr_smm1_feed(smm1, feed, hub_feed, sizeof hub_feed);
    // (the course pack's folder always: its rows configure it through this hub; its use as the player set it)
    EmbedServerConfig cfg = {.dir = "server", .name = name, .feed = hub_feed, .pack_dir = "coursepack",
                             .pack_use = sr_pack_use_value(g_mod.course_pack_use)};
    if (embed_server_start2(&cfg, url, sizeof url, token, sizeof token)) {
        snprintf(g_mod.server, sizeof g_mod.server, "%s", url);
        snprintf(g_mod.token, sizeof g_mod.token, "%s", token);
        snprintf(builtin_feed, sizeof builtin_feed, "%s", feed[0] ? feed : "local");
        builtin_smm1 = smm1;
        snprintf(builtin_url, sizeof builtin_url, "%s", url);
        snprintf(builtin_token, sizeof builtin_token, "%s", token);
        // (the feed may name OCW's domain and address: not secret, but nothing of the account either)
        LOG("[mod] built-in course server on %s (%s)%s\n", url,
            !strcmp(feed, "tgrcode") ? "courses from TGRCode" : !feed[0] ? "this device's own courses" :
            "courses from OpenCourse World",
            m.part ? ": SMM1's 100 Mario Challenge" : "");
        if (smm1) LOG("[mod] 100 Mario: %s (the SMM1 archive, converted on this device)\n", sr_smm1_use_value(smm1));
    } else if (m.part) {
        // (no library in this build, or it couldn't start: the split's 100 Mario part goes away for the session and
        // Challenge Modes is all the service's, as before 0.7.20; nothing of 100 Mario may go to the service)
        hub_failed = true;
        LOG("[mod] the built-in course server didn't start: no 100 Mario Challenge this session (Challenge Modes is "
            "the %s backend's own)\n", net_backend_key(net_backend()));
    } else {
        LOG("[mod] the built-in course server didn't start; using server=%s\n", g_mod.server);
    }
}

// The course source chosen while the game runs (the Online service page, online_setup.c): true when it takes effect
// now, false when it waits for the app to start again - the built-in server already runs with another feed (one per
// process). server / token (NULL: unchanged) are a server of the player's own, for courses=server.
bool mod_switch_courses(const char *courses, const char *server, const char *token) {
    mod_settings_load();
    bool builtin = !strcmp(courses, "tgrcode") || !strcmp(courses, "local");
    if (builtin && builtin_feed[0] && strcmp(builtin_feed, courses)) return false;
    snprintf(g_mod.courses, sizeof g_mod.courses, "%s", courses);
    g_mod.courses_set = true;
    if (builtin && builtin_feed[0]) {  // (back to the server that runs: its address and account again)
        snprintf(g_mod.server, sizeof g_mod.server, "%s", builtin_url);
        snprintf(g_mod.token, sizeof g_mod.token, "%s", builtin_token);
    } else if (!builtin) {
        if (server) snprintf(g_mod.server, sizeof g_mod.server, "%s", server), g_mod.server_set = server[0] != 0;
        if (token) snprintf(g_mod.token, sizeof g_mod.token, "%s", token);
        size_t n = strlen(g_mod.server);
        while (n && g_mod.server[n - 1] == '/') g_mod.server[--n] = 0;
    }
    LOG("[mod] courses from %s from now on\n", !strcmp(courses, "tgrcode") ? "TGRCode" : builtin ? "this device" :
        g_mod.server);
    return true;
}

void mod_server_ready(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    mod_settings_load();
    courses_used = true;
    char feed[160];
    if (builtin_feed_for(mode(), feed, sizeof feed)) pthread_once(&once, start_builtin_server);
}

// Who answers what, per online backend (hybrid.h, backend.c): with ours the mod answers everything (hundred=1) or
// nothing; with local-nex only course_world=mod makes it hybrid. Split (0.7.20): with Course World the service's (ocw;
// local-nex with course_world=backend) the
// mod answers the 100 Mario part of Challenge Modes, unless challenge=service - or the built-in server it needs isn't
// in this build (Android) or didn't start: then nothing of it, rather than 100 Mario's requests going to the service.
static HyMode mode(void) {
    mod_settings_load();
    HyMode m = hy_mode_split(net_backend(), g_mod.hundred, g_mod.course_world, g_mod.courses_set,
                             g_mod.challenge_service);
#ifndef RECOMP_EMBED_SERVER
    m.part = false;
#endif
    if (hub_failed) m.part = false;
    // (ruleset=smm2: 100 Mario is off, so nothing of the split's either - no status of the mod's, no hub, no harvest;
    // the Mods tab's switch turns it on, at once)
    return hy_mode_ruleset(m, !strcmp(g_mod.ruleset, "hundred"));
}
bool mod_hundred(void) { return mode().world; }
bool mod_hybrid(void) { return mode().hybrid; }
bool mod_answers_login(void) { return mode().login; }
bool mod_part(void) { return mode().part; }
int mod_hy_backend(void) { return (int)net_backend(); }
// Challenge Modes: with 100 Mario offered (ruleset=hundred) Course World's Endless Challenge button (relabelled,
// relabel.c) opens the mode used last: SMM1's 100 Mario Challenge or SMM2's own Endless Challenge; ZL / ZR switch
// (bridge.c). SMM1's rules apply only in the 100 Mario part; the session flag says the player is in SMM2's. In split
// mode the same, with SMM2's Endless the service's own (ruleset=smm2 players keep 100 Mario off: mode() has no part
// for them, so the mod answers nothing at all).
bool mod_hundred_offered(void) { return mod_challenge() != 0 && !strcmp(g_mod.ruleset, "hundred"); }
bool mod_hundred_rules(void) { return mod_hundred_offered() && !mod_smm2_session(); }
bool mod_smm2_session(void) { mod_settings_load(); return smm2_session; }
void mod_set_smm2_session(bool on) {
    if (on == smm2_session) return;
    smm2_session = on;
    extern void endless_apply_mode(void);  // endless.c: the run records as this mode sees them (start lives too)
    endless_apply_mode();
    LOG("[mod] %s\n", on ? "SMM2's own Endless Challenge (SMM2's rules)" : "back to the 100 Mario Challenge");
}

// The system services report a connection while a mod answers the login (runtime/net/online.h; in hybrid the
// backend's real connection does).
bool net_pretend_online(void) { return mod_answers_login() || (getenv("RECOMP_PRETEND_ONLINE") && atoi(getenv("RECOMP_PRETEND_ONLINE"))); }

// ---- the overlay menu's Mods tab (runtime/ui/menu.mm): one switch per SMM1 feature, kept in smm2mods.ini. Only
// "100 Mario Challenge (SMM1)" so far (on: Course World's Endless Challenge button opens SMM1's 100 Mario Challenge;
// off: SMM2's own Endless Challenge, against our server under SMM2's rules); costumes, mid-air shell jumps and
// overlapping pipes will follow.
typedef struct { const char *label, *desc; bool *value; bool def; } GameModToggle;
static bool t_hundred = true, t_preload = true, t_unlock_all = true;
static bool t_costumes;  // (mods/costume.c)
bool costumes_setting(void);
void costumes_set_setting(bool on);

void mod_ini_set(const char *key, const char *val) {  // replace or add one key=value line (also backend.c)
    const char *path = getenv("RECOMP_MOD_INI") ? getenv("RECOMP_MOD_INI") : "smm2mods.ini";
    char lines[64][512];
    int n = 0;
    bool done = false;
    FILE *f = fopen(path, "r");
    if (f) {
        while (n < 64 && fgets(lines[n], sizeof lines[n], f)) {
            size_t kl = strlen(key);
            if (!strncmp(lines[n], key, kl) && lines[n][kl] == '=') snprintf(lines[n], sizeof lines[n], "%s=%s\n", key, val), done = true;
            n++;
        }
        fclose(f);
    }
    if (!done && n < 64) snprintf(lines[n++], sizeof lines[0], "%s=%s\n", key, val);
    if ((f = fopen(path, "w"))) {
        for (int i = 0; i < n; i++) fputs(lines[i], f);
        fclose(f);
    }
}

void mod_remember_mode(bool endless) {
    mod_settings_load();
    if (g_mod.mode_endless == endless) return;
    g_mod.mode_endless = endless;
    mod_ini_set("challenge_mode", endless ? "endless" : "hundred");
}

static int mod_toggles(const GameModToggle **out) {
    static const GameModToggle toggles[] = {
        {"100 Mario Challenge (SMM1)",
         "Course World's Endless Challenge opens SMM1's 100 Mario Challenge: 100 lives, 8 / 16 / 16 / 6 courses, "
         "SMM1's rules and screens; ZL / ZR switch to SMM2's own Endless Challenge. Off: the button opens SMM2's "
         "own Endless Challenge only. Both play courses from your online service; 100 Mario also from the course "
         "pack (Online, Offline courses), and its runs stay on this device.",
         &t_hundred, true},
        {"All difficulties open",
         "Expert and Super Expert can be played from the start. Off: SMM1's unlocks, where Expert opens after a "
         "completed Normal run and Super Expert after a completed Expert run (with SMM1's screens). Takes effect at "
         "once.",
         &t_unlock_all, true},
        // (the course source is the Online tab's "Choose a service" page's, online_setup.c. A "Courses: TGRCode (off:
        // my server)" switch was here until TGRCode was hidden, DECISIONS.md 2026-12-08; courses=tgrcode in
        // smm2mods.ini still works)
        {"Preload the next course",
         "While a course of the Endless Challenge or 100 Mario Challenge is played, the next courses are "
         "downloaded in the background, so a skip or a clear goes on without the wait. Works with every service and "
         "the course pack. Takes effect at once.",
         &t_preload, true},
        // (the backend, incl. OpenCourse World, is the Online section's: runtime/ui/online_rows.mm. OCW's domain
        // and token are its own rows: mods/ocw.c game_mod_rows)
        // (costumes: mods/costume.c)
        {"Mystery Mushroom costumes",
         "SMM1's costumes in Super Mario Bros. style courses: the Big Mushroom becomes the Mystery Mushroom, and a "
         "won 100 Mario Challenge gives a new costume. Models come from your SMM1 dump. Takes effect at the next start.",
         &t_costumes, false},
    };
    // (the mod is off and the backend is ours: nothing to switch)
    mod_settings_load();
    if (!g_mod.hundred && net_backend_setting() == NET_BACKEND_OURS) { *out = NULL; return 0; }
    t_hundred = !strcmp(g_mod.ruleset, "hundred");
    t_costumes = costumes_setting();
    t_preload = g_mod.preload;
    t_unlock_all = g_mod.unlock_all;
    *out = toggles;
    return (int)(sizeof toggles / sizeof *toggles);
}

static void mod_toggles_changed(void) {
    snprintf(g_mod.ruleset, sizeof g_mod.ruleset, "%s", t_hundred ? "hundred" : "smm2");
    mod_ini_set("ruleset", g_mod.ruleset);
    LOG("[mod] 100 Mario Challenge (SMM1) %s\n", t_hundred ? "on" : "off");
    if (t_unlock_all != g_mod.unlock_all) {
        g_mod.unlock_all = t_unlock_all;
        mod_ini_set("unlock_all", t_unlock_all ? "1" : "0");
        LOG("[mod] all 100 Mario difficulties open: %s\n", t_unlock_all ? "on" : "off");
    }
    if (t_preload != g_mod.preload) {
        g_mod.preload = t_preload;
        mod_ini_set("preload", t_preload ? "1" : "0");
        LOG("[mod] preload the next course %s\n", t_preload ? "on" : "off");
    }

    costumes_set_setting(t_costumes);
}

// The tab: the switches above (when there is something to switch), then the SMM1 extras' (smm1_extras.c: one per SMM1
// feature, always there), then the SMW goal wipe's (smw_goal.c), the Muncher hit box's (muncher_hitbox.c), quick level return's
// (quick_retry.c), co-op's (coop.c) and Lanky Mario's (lanky.c).
int smm1_extras_toggles(GameModToggle *out, int room);
void smm1_extras_toggles_changed(void);
int smw_goal_toggles(GameModToggle *out, int room);
void smw_goal_toggles_changed(void);
int muncher_hitbox_toggles(GameModToggle *out, int room);
void muncher_hitbox_toggles_changed(void);
int quick_retry_toggles(GameModToggle *out, int room);
void quick_retry_toggles_changed(void);
int coop_toggles(GameModToggle *out, int room);
void coop_toggles_changed(void);
int lanky_toggles(GameModToggle *out, int room);
void lanky_toggles_changed(void);
int relax_toggles(GameModToggle *out, int room);
void relax_toggles_changed(void);
// OpenCourse World's own section, with its domain and token (mods/ocw.c): not switches, so it goes through the
// GameModRow hook instead (runtime/game_rows.h)
int ocw_rows(GameModRow *out, int room);
void ocw_rows_changed(void);
static int own_shown;  // (the tab showed the switches above: apply them on a change)

// The tab's groups (owner, 2026-10-30: grouped, as SMM1's own features are): each switch goes under the first group
// whose list starts its label; a switch no group names goes under "Other" at the end. (A group is a row without a
// switch: runtime/ui/mods_page.mm shows it as a section header. The order of the switches doesn't matter to their
// mods: each one's _changed reads its own.)
static const struct { const char *name; const char *labels[8]; } GROUPS[] = {
    {"100 Mario Challenge", {"100 Mario Challenge", "SMM1 course card", "Co-op", "Quick level return"}},
    {"SMM1 power-ups", {"Mystery Mushroom", "Lanky Mario"}},
    {"SMM1 moves and hit boxes",
     {"Mid-air shell jumps", "Ground pound hop", "Catch while spin jumping", "Muncher hit box", "One-way wall ledge",
      "Fire Flower wall climb"}},
    {"SMM1 Course Maker", {"Overlapping pipes"}},
    {"Look and sound", {"SMW goal wipe", "Full death fanfare", "SMM1 title letters"}},
    {"Courses", {"Preload the next course", "No word filter", "Play courses the game calls broken"}},
};
static int group_of(const char *label) {
    for (size_t g = 0; g < sizeof GROUPS / sizeof *GROUPS; g++)
        for (int k = 0; k < 8 && GROUPS[g].labels[k]; k++)
            if (!strncmp(label, GROUPS[g].labels[k], strlen(GROUPS[g].labels[k]))) return (int)g;
    return -1;
}

int game_mod_toggles(const GameModToggle **out) {
    static GameModToggle flat[32], all[48];  // (each mod below is given the room that is left)
    const GameModToggle *own;
    int n = own_shown = mod_toggles(&own);
    for (int i = 0; i < n; i++) flat[i] = own[i];
    n += smm1_extras_toggles(flat + n, (int)(sizeof flat / sizeof *flat) - n);
    n += smw_goal_toggles(flat + n, (int)(sizeof flat / sizeof *flat) - n);
    n += muncher_hitbox_toggles(flat + n, (int)(sizeof flat / sizeof *flat) - n);
    n += quick_retry_toggles(flat + n, (int)(sizeof flat / sizeof *flat) - n);
    n += coop_toggles(flat + n, (int)(sizeof flat / sizeof *flat) - n);
    n += lanky_toggles(flat + n, (int)(sizeof flat / sizeof *flat) - n);
    n += relax_toggles(flat + n, (int)(sizeof flat / sizeof *flat) - n);
    int m = 0, ngroups = (int)(sizeof GROUPS / sizeof *GROUPS);
    for (int g = 0; g <= ngroups; g++) {  // (g == ngroups: the switches no group names)
        bool header = false;
        for (int i = 0; i < n; i++) {
            if (!flat[i].value || group_of(flat[i].label) != (g < ngroups ? g : -1)) continue;
            if (!header) all[m++] = (GameModToggle){g < ngroups ? GROUPS[g].name : "Other", "", NULL, false}, header = true;
            all[m++] = flat[i];
        }
    }
    *out = m ? all : NULL;
    return m;
}

// The menu's layout of the same switches (runtime/game_rows.h game_mod_items; owner, 2026-12-17: "clean up the mods
// tab", plain names and a hint per row, the ones people use most first, technical ones on the Advanced tab). Each
// switch is matched by the start of its label above; the table's order is the tab's order. A switch it doesn't name
// goes under "More" at the end, as it comes.
static const struct {
    const char *match, *group, *label, *hint, *tag;
    int place;
} ITEMS[] = {
    {"100 Mario Challenge", "100 Mario Challenge", "100 Mario Challenge (SMM1)",
     "The Endless Challenge button opens SMM1's 100 Mario; ZL / ZR switch back.", NULL, GMI_MODS},
    {"All difficulties open", "100 Mario Challenge", "All difficulties open",
     "Expert and Super Expert from the start. Off: SMM1's unlocks.", NULL, GMI_MODS},
    {"SMM1 course card", "100 Mario Challenge", "SMM1 course card",
     "SMM1's card (course, maker, lives) before each 100 Mario course.", "Next course", GMI_MODS},
    {"Quick level return", "Quick retry", "Quick retry",
     "After a miss you're back in the course in about a second.", NULL, GMI_MODS},
    {"Mystery Mushroom", "SMM1 power-ups", "Mystery Mushroom costumes",
     "SMM1's costumes in Super Mario Bros. courses (needs your SMM1 dump).", "Restart", GMI_MODS},
    {"Lanky Mario", "SMM1 power-ups", "Lanky Mario (Weird Mushroom)",
     "Now and then a mushroom makes Mario lanky (needs your SMM1 dump).", "Restart", GMI_MODS},
    {"Mid-air shell jumps", "SMM1 moves", "Mid-air shell jumps",
     "SMM1's timing for landing on a shell kicked off a wall.", NULL, GMI_MODS},
    {"Ground pound hop", "SMM1 moves", "Ground pound hop",
     "A ground pound rises a little first (SMW and NSMBU courses).", NULL, GMI_MODS},
    {"Catch while spin jumping", "SMM1 moves", "Catch while spin jumping",
     "A spin jump can grab or catch an item (SMW courses).", NULL, GMI_MODS},
    {"Fire Flower wall climb", "SMM1 moves", "Fire Flower wall climb",
     "SMM1's wall climb with fireballs works again (NSMBU courses).", NULL, GMI_MODS},
    {"One-way wall ledge", "SMM1 moves", "One-way wall ledge",
     "A sideways one-way wall has a ledge to stand on and kick off.", "Next course", GMI_MODS},
    {"Muncher hit box", "SMM1 moves", "Muncher hit box",
     "Munchers only hurt 2 px inside them, as in SMM1.", NULL, GMI_MODS},
    {"Overlapping pipes", "SMM1 Course Maker", "Overlapping pipes",
     "Pipes may overlap other pipes, in the Course Maker and in courses.", "Next course", GMI_MODS},
    {"Full death fanfare", "SMM1 look and sound", "Full death fanfare in pits",
     "The death fanfare plays to its end after a fall into a pit.", NULL, GMI_MODS},
    {"SMM1 title letters", "SMM1 look and sound", "SMM1 title letters",
     "Tap a letter of the title logo and it does what it did in SMM1.", NULL, GMI_MODS},
    {"Co-op in Endless", "Co-op", "Co-op in Endless and 100 Mario",
     "With a second controller, play Endless and 100 Mario together.", "Next course", GMI_MODS},
    {"SMW goal wipe", "More", "SMW goal wipe",
     "Super Mario World courses end with SMW's circle wipe and sound.", NULL, GMI_MODS},
    {"Preload the next course", "Courses", "Preload the next course",
     "Endless and 100 Mario download the next courses while you play.", NULL, GMI_ADVANCED},
    {"No word filter", "Courses", "No word filter",
     "Course and maker names the game would star out are shown as they are.", NULL, GMI_ADVANCED},
    {"Play courses the game calls broken", "Courses", "Play courses the game calls broken",
     "Plays a course the game would refuse as corrupt.", "Next course", GMI_ADVANCED},
};

int game_mod_items(const GameModItem **out) {
    static GameModItem items[48];
    const GameModToggle *t;
    int n = game_mod_toggles(&t), m = 0;  // (each mod's switch shows its value now)
    bool used[48] = {false};
    const int nitems = (int)(sizeof ITEMS / sizeof *ITEMS);
    for (int k = 0; k < nitems && m < 48; k++)
        for (int i = 0; i < n && i < 48; i++) {
            if (used[i] || !t[i].value || strncmp(t[i].label, ITEMS[k].match, strlen(ITEMS[k].match))) continue;
            used[i] = true;
            items[m++] = (GameModItem){ITEMS[k].group, ITEMS[k].label, ITEMS[k].hint, t[i].desc, t[i].value, t[i].def,
                                       ITEMS[k].tag, ITEMS[k].place};
            break;
        }
    for (int i = 0; i < n && i < 48 && m < 48; i++)  // (a switch the table doesn't name yet)
        if (t[i].value && !used[i])
            items[m++] = (GameModItem){"More", t[i].label, NULL, t[i].desc, t[i].value, t[i].def, NULL, GMI_MODS};
    *out = m ? items : NULL;
    return m;
}

// The non-switch rows of the same tab (runtime/game_hooks.c): OpenCourse World's section only, so far.
int game_mod_rows(const GameModRow **out) {
    static GameModRow all[8];
    int n = ocw_rows(all, (int)(sizeof all / sizeof *all));
    *out = n ? all : NULL;
    return n;
}

void game_mod_rows_changed(void) { ocw_rows_changed(); }

void game_mod_toggles_changed(void) {
    if (own_shown) mod_toggles_changed();
    smm1_extras_toggles_changed();
    smw_goal_toggles_changed();
    muncher_hitbox_toggles_changed();
    quick_retry_toggles_changed();
    coop_toggles_changed();
    lanky_toggles_changed();
    relax_toggles_changed();
}

// Overrides are registered before the game's first instruction runs (dispatch reads them on every first call). Each
// one checks the settings when it is called (they are read then, from the data folder) and runs the game's own
// function when its mod is off.
__attribute__((constructor)) static void mods_start(void) {
    extern void world_register(void);
    world_register();  // (first: the first override of an address wins, before the trace wrappers)
    extern void superworld_register(void);
    superworld_register();
    online_register();
    endless_register();
    extern void bridge_register(void);
    bridge_register();
}

int game_gamebanana_id(void) { return 7348; }  // (Super Mario Maker 2 on GameBanana: runtime/gamebanana.h)
