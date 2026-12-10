// The first-start "Online service" page's SMM2 side (runtime/game_rows.h; drawn by runtime/ui/online_setup.mm), the
// check on TGRCode's archive for a player who still uses it, and the notice when the course source stops answering
// (#131).
//
// Owner, 2026-12-08 (#131, #124): TGRCode's archive (tgrcode.com/mm2, a third-party service) answered 502 on every
// endpoint for days while it was the course source of every new player, so their Course World, Endless Challenge and
// 100 Mario had no courses. TGRCode is no default any more (settings.c: courses= unset is this device's own courses);
// at the first start the player chooses: Nextendo Network (recommended), OpenCourse World, TGRCode's archive, or a
// course server of their own - or keeps what they had (a player from before the page), or "Later". The rules are
// online_rules.c's (tested on their own); this file applies them to smm2mods.ini, the network settings
// (runtime/net/netcfg.h) and the mod's settings in memory (settings.c).
//
// Owner, later the same day (DECISIONS.md "TGRCode hidden"): TGRCode is hidden. The page doesn't offer it, and its
// archive is checked only while it is the course source in use (os_probe_tgrcode: courses=tgrcode in the ini, or
// RECOMP_MOD_COURSES=tgrcode). Such a player keeps it, and "Keep what I have" says what that is. The code of the
// choice stays (OS_TGRCODE, after the page's choices), so it can come back.
//
// 0.7.20 (owner, 2026-12-08; recomp/docs/course-supply.md): OpenCourse World is the recommended, pre-selected choice
// (about 70,000 courses against Nextendo's about 1,600), and with OCW or Nextendo Challenge Modes has SMM1's 100 Mario
// Challenge too, kept on the device (split mode). The page's "OFFLINE COURSES (OPTIONAL)" section is the course pack's
// (course_pack.c). The course notices share one pace (course_notice: at most one every 5 minutes).
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include "mod.h"
#include "online_rules.h"
#include "supply_rules.h"
#include "../../../runtime/game_rows.h"
#include "../../../runtime/net/http.h"
#include "../../../runtime/net/netcfg.h"
#include "../../../runtime/net/nextendo.h"

extern void menu_notice(const char *text, double seconds);  // runtime/ui/menu.mm
extern bool menu_input_captured(void);                      // ... the menu is up (its notice line isn't drawn then)
extern uint64_t plat_now_ns(void);
int ocw_setup_rows(GameModRow *out, int room);  // ocw.c
void ocw_rows_changed(void);
bool ocw_configured(void);

// (as runtime/ui/online_rows.mm says it: the iPhone / iPad open the menu with the on-screen button)
#if defined(__APPLE__) && TARGET_OS_IOS
#define MENU_HINT "open the menu (the button at the top right), Online, Choose a service"
#else
#define MENU_HINT "open the menu (F1), Online, Choose a service"
#endif

// ---- TGRCode's archive: is it answering? Asked only while it is the course source in use (os_probe_tgrcode). One
// request in the background (never on the thread that draws), a short timeout, the answer kept for two minutes. The
// same request the built-in server makes for the Endless Challenge's courses (core/crates/server/src/upstream.rs), one
// course. RECOMP_TGRCODE_PROBE_URL: another address (tests: a port nothing listens on is "connection refused").
#define TGR_PROBE_URL "https://tgrcode.com/mm2/search_endless_mode?count=1&difficulty=e"
#define TGR_PROBE_MS 6000
#define TGR_KEEP_NS (120ull * 1000000000ull)
enum { TGR_UNKNOWN, TGR_CHECKING, TGR_UP, TGR_DOWN };
static pthread_mutex_t tgr_lock = PTHREAD_MUTEX_INITIALIZER;
static int tgr_state;
static char tgr_why[96];
static uint64_t tgr_when;
static bool tgr_running, tgr_notify;

// TGRCode (hidden) not answering: where to choose another service - nothing that suggests waiting for it
static void tgr_down_notice(char *t, size_t cap, const char *why) {
    snprintf(t, cap, "TGRCode's course archive isn't answering (%s), so Course World and the Endless Challenge find "
             "no new courses. To choose another service, " MENU_HINT ".", why);
}

static void *tgr_probe_thread(void *arg) {
    (void)arg;
    const char *url = getenv("RECOMP_TGRCODE_PROBE_URL") ? getenv("RECOMP_TGRCODE_PROBE_URL") : TGR_PROBE_URL;
    HttpResponse r;
    int st = http_request("GET", url, "Accept: application/json\r\n", NULL, 0, TGR_PROBE_MS, &r);
    char why[96];
    // (429: it is there and asks to wait - the built-in server waits as it asks; that is not "down")
    bool up = (st >= 200 && st < 300) || st == 429;
    if (st) snprintf(why, sizeof why, "HTTP %d", st);
    else snprintf(why, sizeof why, "%s", r.error[0] ? r.error : "no answer");
    http_free(&r);
    pthread_mutex_lock(&tgr_lock);
    tgr_state = up ? TGR_UP : TGR_DOWN;
    snprintf(tgr_why, sizeof tgr_why, "%s", why);
    tgr_when = plat_now_ns();
    tgr_running = false;
    bool notify = tgr_notify && !up;
    tgr_notify = false;
    pthread_mutex_unlock(&tgr_lock);
    LOG("[mod] TGRCode's archive: %s (%s)\n", up ? "answering" : "not answering", why);
    if (notify) {
        char t[400];
        tgr_down_notice(t, sizeof t, why);
        course_notice(t);
    }
    return NULL;
}

// A check unless one is under way or the last answer is still fresh; notify: say so over the game if it is down
static void tgr_probe(bool notify) {
    pthread_mutex_lock(&tgr_lock);
    bool fresh = tgr_when && plat_now_ns() - tgr_when < TGR_KEEP_NS;
    bool start = !tgr_running && !fresh;
    if (notify && (start || tgr_running)) tgr_notify = true;
    if (start) tgr_running = true, tgr_state = tgr_state == TGR_UNKNOWN ? TGR_CHECKING : tgr_state;
    pthread_mutex_unlock(&tgr_lock);
    if (!start) return;
    pthread_t t;
    if (pthread_create(&t, NULL, tgr_probe_thread, NULL) == 0) pthread_detach(t);
    else {
        pthread_mutex_lock(&tgr_lock);
        tgr_running = false;
        pthread_mutex_unlock(&tgr_lock);
    }
}

static int tgr_status(char *why, size_t cap) {
    pthread_mutex_lock(&tgr_lock);
    int s = tgr_state;
    if (why) snprintf(why, cap, "%s", tgr_why);
    pthread_mutex_unlock(&tgr_lock);
    return s;
}

// ---- the course notices (mod.h): the course source isn't answering (#131), and the course supply's (0.7.20,
// course_pack.c: a service not answering with the pack in use, the pack ready, no space, 100 Mario added). At most
// one every five minutes between them all (supply_rules.h sr_notice_due), so a Course World page whose every picture
// fails says it once.
bool course_notice(const char *text) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t last;
    if (menu_input_captured()) return false;  // (not drawn over the menu: the next failure after it closes says it)
    pthread_mutex_lock(&lock);
    bool say = sr_notice_due(plat_now_ns() / 1000000000ull, &last);
    pthread_mutex_unlock(&lock);
    if (!say) return false;
    LOG("[mod] notice: %s\n", text);
    menu_notice(text, 12);
    return true;
}

// Each request to the course source, after it (server.c): status 0 is no answer (refused, timed out), 5xx the server's
// own failure. With TGRCode the built-in server answers even while TGRCode doesn't (it serves what it holds), so its
// archive is checked in the background instead, and the notice comes when that check finds it down.
void course_source_note(int status, const char *error) {
    // (a benchmark's run, RECOMP_BENCH: its course server is a closed loopback port on purpose, tools/bench.py, and a
    // notice over the run would only look like an error)
    if (getenv("RECOMP_BENCH") && *getenv("RECOMP_BENCH")) return;
    if (!strcmp(g_mod.courses, "tgrcode")) {
        tgr_probe(true);
        char why[96];
        if (tgr_status(why, sizeof why) == TGR_DOWN) {
            char t[400];
            tgr_down_notice(t, sizeof t, why);
            course_notice(t);
        }
    } else if (!strcmp(g_mod.courses, "server")) {
        if (status && status < 500) return;
        char t[600];
        if (status) snprintf(t, sizeof t, "Your course server (%s) isn't responding right now (HTTP %d). To use another "
                             "course service, " MENU_HINT ".", g_mod.server, status);
        else snprintf(t, sizeof t, "Your course server (%s) isn't responding right now (%s). To use another course "
                      "service, " MENU_HINT ".", g_mod.server, error && *error ? error : "no answer");
        course_notice(t);
    } else {  // (local: on this device. Before any choice, say once where the courses would come from.)
        static bool told;
        if (told || menu_input_captured() || (g_mod.online_setup[0] && strcmp(g_mod.online_setup, "later"))) return;
        told = true;
        menu_notice("No online service is chosen yet, so Course World and the Endless Challenge have only this "
                    "device's own courses. To choose one, " MENU_HINT ".", 12);
    }
}

// ---- the page (runtime/game_rows.h)
static bool scripted(void) {  // (a test's input or a replay: the page would sit over it and take its presses)
    static const char *const vars[] = {"LARECOMP_INPUT", "LARECOMP_HOST_INPUT", "RECOMP_PAD_SCRIPT", "RECOMP_BOOT_COURSE",
                                       "RECOMP_MOD_FLOW_TEST", "RECOMP_MOD_AUTOPLAY", "RECOMP_HUNDRED_AUTO",
                                       "LARECOMP_MENU_AT", "LARECOMP_BIND_TEST"};
    for (size_t i = 0; i < sizeof vars / sizeof *vars; i++)
        if (getenv(vars[i]) && *getenv(vars[i])) return true;
    return false;
}

bool game_online_setup_due(void) {
    mod_settings_load();
    bool env_chose = getenv("RECOMP_NET_BACKEND") || getenv("RECOMP_MOD_COURSES");
    bool due = os_page_due(g_mod.online_setup, scripted(), env_chose, getenv("RECOMP_ONLINE_SETUP"));
    LOG("[mod] online setup: %s (online_setup=%s%s)\n", due ? "the page shows" : "not shown",
        g_mod.online_setup[0] ? g_mod.online_setup : "unset", os_existing_player(g_mod.ini_found, g_mod.online_setup) ?
        ", a player from before the page" : "");
    if (due && os_probe_tgrcode(g_mod.courses)) tgr_probe(false);  // (its answer is on the page by the time it is read)
    return due;
}

static char g_server[256], g_token[160];  // the own-server choice's fields
static bool g_fields_read;
static int g_pending = -2;  // Nextendo chosen before signing in: the backend is set once the account is there
static char g_saved_courses[16];  // courses= as chosen on the page (the running source may wait for a restart)

static void read_fields(void) {
    if (g_fields_read) return;
    g_fields_read = true;
    if (mod_server_named()) snprintf(g_server, sizeof g_server, "%s", g_mod.server);
    // (the token of the built-in server's local account is not the player's: only a token= of theirs is shown)
    FILE *f = fopen(getenv("RECOMP_MOD_INI") ? getenv("RECOMP_MOD_INI") : "smm2mods.ini", "r");
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
        if (strncmp(line, "token=", 6)) continue;
        char *e = line + strlen(line);
        while (e > line + 6 && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
        snprintf(g_token, sizeof g_token, "%s", line + 6);
    }
    if (f) fclose(f);
}

// The choices' names and the sentence under each (online_rules.h OsChoice order), shared with the setup screen's card
// (setup_card.c), so both say the same
const char *const os_page_label[OS_PAGE_COUNT] = {
    [OS_OCW] = "OpenCourse World (recommended)",
    [OS_NEXTENDO] = "Nextendo Network",
    [OS_SERVER] = "My own course server",
};
const char *const os_page_line[OS_PAGE_COUNT] = {
    [OS_OCW] = "A community Course World with about 70,000 courses; needs its domain and your token from "
               "opencourse.world. SMM1's 100 Mario Challenge plays OpenCourse World's courses too; its runs stay on "
               "this device.",
    [OS_NEXTENDO] = "Course World, the Endless Challenge and Network Play on Nextendo's community servers, with a free "
                    "account, and SMM1's 100 Mario Challenge with courses from your own play and the course pack, kept "
                    "on this device.",
    [OS_SERVER] = "Advanced: a course server you run yourself (its address and your token).",
};

static const char *source_words(const char *courses) {
    return !strcmp(courses, "tgrcode") ? "TGRCode's archive" : !strcmp(courses, "server") ? "your course server"
                                                                                          : "this device's own courses";
}

bool game_online_setup(GameOnlineSetup *out) {
    mod_settings_load();
    read_fields();
    // (again once its answer is two minutes old, while the page is open; only for a player who uses it)
    if (os_probe_tgrcode(g_mod.courses)) tgr_probe(false);
    // (Nextendo chosen before signing in: the backend goes to Nextendo once the account is there, so the page's
    // "Restart the game now" appears - net_backend_select refuses Nextendo without an account)
    if (g_pending == OS_NEXTENDO && nextendo_signed_in() && net_backend_setting() != NET_BACKEND_NEXTENDO)
        net_backend_select(NET_BACKEND_NEXTENDO), g_pending = -2;

    static char nx_status[120], ocw_status[80], srv_status[300], kept[300];
    NxStatus nx;
    nextendo_status(&nx);
    if (nx.state == NX_SIGNED_IN) snprintf(nx_status, sizeof nx_status, "Signed in as %s.", nx.username[0] ? nx.username : "you");
    else if (nx.state == NX_WAITING_BROWSER) snprintf(nx_status, sizeof nx_status, "Waiting for the sign-in in your browser...");
    else snprintf(nx_status, sizeof nx_status, "Not signed in yet.");
    snprintf(ocw_status, sizeof ocw_status, "%s", ocw_configured() ? "Domain and token set." : "");
    if (g_server[0]) snprintf(srv_status, sizeof srv_status, "%s", g_server);
    else srv_status[0] = 0;

    // (OpenCourse World first and pre-selected, 0.7.20: online_rules.h OsChoice. TGRCode, hidden, is none of them.)
    static GameOnlineChoice c[OS_PAGE_COUNT];
    c[OS_OCW] = (GameOnlineChoice){
        os_page_label[OS_OCW], os_page_line[OS_OCW],
        "OpenCourse World answers Course World and SMM2's Endless Challenge through the game's own online code. Enter "
        "the domain and the personal token opencourse.world gives you (below).\n\nChallenge Modes has both: SMM2's "
        "Endless Challenge on OpenCourse World, and SMM1's 100 Mario Challenge with OpenCourse World's courses (read "
        "from its public course list, without your token), played and kept on this device: its runs and bests aren't "
        "sent to OpenCourse World.\n\nTakes effect when the game starts again.",
        ocw_status, false, false};
    c[OS_NEXTENDO] = (GameOnlineChoice){
        os_page_label[OS_NEXTENDO], os_page_line[OS_NEXTENDO],
        "Nextendo Network runs community servers for Super Mario Maker 2: Course World (search, uploads, likes), the "
        "Endless Challenge and Network Play (online co-op and versus) are all theirs. It needs a free Nextendo "
        "account: sign in below (in your browser; the game never sees your password).\n\nChallenge Modes has both: "
        "SMM2's Endless Challenge on Nextendo, and SMM1's 100 Mario Challenge with the courses you download while you "
        "play Course World and the course pack below, kept on this device (its runs aren't sent to Nextendo, and the "
        "game makes no requests of its own to Nextendo for it).\n\nTakes effect when the game starts again.",
        nx_status, false, true};
    c[OS_SERVER] = (GameOnlineChoice){
        os_page_label[OS_SERVER], os_page_line[OS_SERVER],
        "A course server of your own (mmk server, docs/self-hosting.md): its address (http://...) and your account's "
        "token (mmk register), below. Course World, the Endless Challenge and 100 Mario play its courses (the course "
        "pack isn't used with it). No Network Play.",
        srv_status, false, false};

    out->n = OS_PAGE_COUNT;
    out->c = c;
    // (what is chosen, not what runs: a course source that waits for the app's restart is still the one chosen)
    int now = os_current(net_backend_setting(), g_saved_courses[0] ? g_saved_courses : g_mod.courses,
                         g_saved_courses[0] || g_mod.courses_set, g_mod.course_world);
    out->current = os_page_current(now);
    out->now = now == OS_TGRCODE ? "TGRCode's archive" : NULL;  // (hidden: the Online tab still names it)
    out->keep = os_keep_offered(g_mod.ini_found, g_mod.online_setup, now);
    out->answered = g_mod.online_setup[0] && strcmp(g_mod.online_setup, "later") && strcmp(g_mod.online_setup, "never");
    out->pick = os_preselect(out->keep, out->current);
    // "Keep what I have": what the player's settings meant before the page (os_keep_writes), in words
    NetBackend b = net_backend_setting();
    const char *was = g_mod.courses_set ? g_mod.courses : "tgrcode";  // (unset: TGRCode, the old default)
    const char *cw = g_mod.course_world;
    // (TGRCode, hidden: said as it is - not answering, unless its check has just found it answering. It is checked
    // only when courses=tgrcode is set; the old default, courses= unset, isn't, and has been down for days.)
    const char *tgr_note = "";
    if (!strcmp(was, "tgrcode"))
        tgr_note = tgr_status(NULL, 0) == TGR_UP ? "" : " It isn't answering right now, so Course World may find no "
                                                        "new courses.";
    if (b == NET_BACKEND_OCW) snprintf(kept, sizeof kept, "OpenCourse World, as now.");
    else if (b == NET_BACKEND_NEXTENDO && !strcmp(cw, "backend"))
        snprintf(kept, sizeof kept, "Nextendo Network for Course World and Network Play, as now.");
    else if (b == NET_BACKEND_NEXTENDO)
        snprintf(kept, sizeof kept, "Network Play on Nextendo Network; Course World and 100 Mario from %s, as "
                 "before.%s", source_words(was), tgr_note);
    else snprintf(kept, sizeof kept, "Course World and 100 Mario from %s, as before.%s", source_words(was), tgr_note);
    out->kept = kept;
    return true;
}

static void apply(const OsWrite *w, int n, char *note, size_t cap) {
    bool nx_wait = false, later_app = false, moved = false;
    const char *courses = NULL;
    for (int i = 0; i < n; i++) {
        if (!strcmp(w[i].key, "backend")) {
            NetBackend want = !strcmp(w[i].val, "nextendo") ? NET_BACKEND_NEXTENDO : !strcmp(w[i].val, "ocw")
                                                                                       ? NET_BACKEND_OCW : NET_BACKEND_OURS;
            // (the built-in server runs already, its feed fixed for the process: 100 Mario's courses follow the new
            // service when the app starts again - an in-game restart keeps the server. course-supply.md, CRITIQUE 13)
            moved = mod_builtin_feed()[0] && want != net_backend();
            g_pending = -2;
            if (!net_backend_select(want)) {  // (Nextendo without an account: saved, set for real once signed in)
                mod_ini_set("backend", w[i].val);
                nx_wait = want == NET_BACKEND_NEXTENDO;
                if (nx_wait) g_pending = OS_NEXTENDO;
            }
            continue;
        }
        mod_ini_set(w[i].key, w[i].val);
        // the mod's settings in memory too: the game's restart (an in-game reboot) doesn't read smm2mods.ini again
        if (!strcmp(w[i].key, "course_world")) snprintf(g_mod.course_world, sizeof g_mod.course_world, "%s", w[i].val);
        else if (!strcmp(w[i].key, "hundred")) g_mod.hundred = atoi(w[i].val) != 0;
        else if (!strcmp(w[i].key, "online_setup"))
            snprintf(g_mod.online_setup, sizeof g_mod.online_setup, "%s", w[i].val);
        else if (!strcmp(w[i].key, "courses")) courses = w[i].val;
    }
    if (courses) {
        bool own = !strcmp(courses, "server");
        if (own && g_server[0]) mod_ini_set("server", g_server);  // (an empty field is never written: it would
        if (own && g_token[0]) mod_ini_set("token", g_token);     //  stand for a server at "")
        later_app = !mod_switch_courses(courses, own ? g_server : NULL, own ? g_token : NULL);
        snprintf(g_saved_courses, sizeof g_saved_courses, "%s", courses);
    }
    snprintf(note, cap, "Saved.");
    if (net_backend_restart_needed()) snprintf(note + strlen(note), cap - strlen(note), " Restart the game for it to take effect.");
    if (nx_wait)
        snprintf(note + strlen(note), cap - strlen(note), " Sign in to Nextendo Network above, then restart the game; "
                 "until then Course World has only this device's own courses.");
    if (later_app)
        snprintf(note + strlen(note), cap - strlen(note), " The courses change when the app starts again (quit it and "
                 "open it again).");
    else if (moved)
        snprintf(note + strlen(note), cap - strlen(note), " 100 Mario's courses follow when the app starts again (quit "
                 "it and open it again).");
    LOG("[mod] online setup: %s\n", note);
}

void game_online_setup_choose(int choice, char *note, unsigned long cap) {
    mod_settings_load();
    read_fields();
    OsWrite w[OS_MAX_WRITES];
    int n = choice < 0 ? os_keep_writes(net_backend_setting(), g_mod.courses_set, g_mod.course_world, w)
                       : os_choice_writes((OsChoice)choice, w);
    LOG("[mod] online setup: %s\n", choice < 0 ? "keep what I have" : choice == OS_NEXTENDO ? "Nextendo Network"
        : choice == OS_OCW ? "OpenCourse World" : choice == OS_TGRCODE ? "TGRCode's archive" : "my own course server");
    apply(w, n, note, cap);
}

void game_online_setup_later(bool never) {
    mod_settings_load();
    OsWrite w[OS_MAX_WRITES];
    int n = os_later_writes(g_mod.online_setup, g_mod.ini_found, never, net_backend_setting(), g_mod.courses_set,
                            g_mod.course_world, w);
    LOG("[mod] online setup: %s\n", never ? "don't ask again" : "later");
    char note[200];  // (apply: courses= switched as "Keep what I have" switches it; the note isn't shown, the page closes)
    if (n) apply(w, n, note, sizeof note);
}

int game_online_setup_rows(int choice, const GameModRow **out) {
    static GameModRow rows[4];
    int n = 0;
    if (choice == OS_OCW) n = ocw_setup_rows(rows, 4);
    else if (choice == OS_SERVER) {
        read_fields();
        rows[0] = (GameModRow){.label = "Address", .desc = "Your course server's address, e.g. http://192.168.1.20:8080 "
                               "(mmk server). Plain http.", .text = g_server, .cap = sizeof g_server,
                               .hint = "not set", .max_len = (int)sizeof g_server - 1};
        rows[1] = (GameModRow){.label = "Token", .desc = "Your account's token on that server (mmk register NAME "
                               "--server URL). Not shown until you activate this row, and never written to a log.",
                               .text = g_token, .cap = sizeof g_token, .hint = "not set", .secret = true,
                               .max_len = (int)sizeof g_token - 1};
        n = 2;
    }
    *out = n ? rows : NULL;
    return n;
}

void game_online_setup_rows_changed(int choice) {
    if (choice == OS_OCW) { ocw_rows_changed(); return; }
    if (choice != OS_SERVER) return;
    for (char *p = g_server + strlen(g_server); p > g_server && (p[-1] == ' ' || p[-1] == '/');) *--p = 0;
    for (char *p = g_token + strlen(g_token); p > g_token && p[-1] == ' ';) *--p = 0;
    // (saved as typed, never empty; in use once "My own course server" is chosen - or now, if it is the source already)
    if (g_server[0]) mod_ini_set("server", g_server);
    if (g_token[0]) mod_ini_set("token", g_token);
    if (!strcmp(g_mod.courses, "server")) mod_switch_courses("server", g_server, g_token);
}
