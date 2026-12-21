// Tests for games/smm2/mods/course_pack.c: the offline course pack's rows and watch (0.7.20,
// recomp/docs/course-supply.md), against a stand-in for the built-in server's pack API (runtime/net/embed_server.h),
// the mod's settings and the clock. `make test-course-pack`.
// Usage: test_course_pack [case...]   (no case: all of them). Runs in a folder of its own under /tmp (the pack's and
// the cache's folders are made there).
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../games/smm2/mods/mod.h"
#include "../games/smm2/mods/supply_rules.h"
#include "../runtime/game_rows.h"
#include "../runtime/net/embed_server.h"
#include "../runtime/net/netcfg.h"

void course_pack_tick(uint64_t t);
void course_pack_background(bool away);
void course_pack_reset(void);

static int failures;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) { printf("  %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; }     \
    } while (0)

// ---- the stand-ins
ModSettings g_mod;
const char *g_romfs_dir = "romfs";
static uint64_t t_ms = 1000000;                  // the clock
static uint64_t t_free = 10000000000ull;         // free bytes (10 GB)
static bool hub_up;                              // the built-in server runs (mod_server_ready starts it)
static bool hub_startable = true;                // ... these settings have one
static EmbedPackStatus pack;
static EmbedHubStatus hubst;
static int n_configure, n_delete, n_dl_on, n_dl_off, n_ready_calls, challenge = 1;
static bool menu_up, restart_wait;               // the menu is up; a chosen service waits for a restart
static unsigned last_want;
static char last_use[16], ini[16][2][32], notices[8][300], excluded[8][64], removed[64];
static int n_ini, n_notices, n_excluded;

uint64_t plat_now_ns(void) { return t_ms * 1000000ull; }
uint64_t plat_free_bytes(const char *path) { (void)path; return t_free; }
bool plat_exclude_from_backup(const char *path) {
    if (n_excluded < 8) snprintf(excluded[n_excluded++], sizeof excluded[0], "%s", path);
    return true;
}
bool plat_remove_tree(const char *dir) { snprintf(removed, sizeof removed, "%s", dir); return true; }
void rt_log(const char *fmt, ...) {
    if (!getenv("TEST_LOG")) return;
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
}
void mod_settings_load(void) {}
void mod_ini_set(const char *key, const char *val) {
    for (int i = 0; i < n_ini; i++)
        if (!strcmp(ini[i][0], key)) { snprintf(ini[i][1], sizeof ini[i][1], "%s", val); return; }
    if (n_ini < 16) snprintf(ini[n_ini][0], 32, "%s", key), snprintf(ini[n_ini][1], 32, "%s", val), n_ini++;
}
static const char *ini_get(const char *key) {
    for (int i = 0; i < n_ini; i++)
        if (!strcmp(ini[i][0], key)) return ini[i][1];
    return NULL;
}
void mod_server_ready(void) { n_ready_calls++; if (hub_startable) hub_up = true; }
const char *mod_builtin_feed(void) { return hub_up ? "local" : ""; }
int mod_builtin_smm1(void) { return hub_up ? 0 : -1; }
int mod_challenge(void) { return challenge; }
bool course_notice(const char *text) {
    if (n_notices < 8) snprintf(notices[n_notices++], sizeof notices[0], "%s", text);
    return true;
}
bool menu_input_captured(void) { return menu_up; }
bool net_backend_restart_needed(void) { return restart_wait; }
NetBackend net_backend(void) { return NET_BACKEND_OURS; }
NetBackend net_backend_setting(void) { return NET_BACKEND_OURS; }
bool embed_pack_status(EmbedPackStatus *out) { if (hub_up) *out = pack; return hub_up; }
bool embed_hub_status(EmbedHubStatus *out) { if (hub_up) *out = hubst; return hub_up; }
bool embed_pack_configure(uint32_t courses, const char *use) {
    if (!hub_up) return false;
    n_configure++, last_want = courses;
    snprintf(last_use, sizeof last_use, "%s", use);
    pack.want = courses, pack.state = courses ? EMBED_PACK_DOWNLOADING : EMBED_PACK_NONE;
    return true;
}
bool embed_pack_download(bool start) {
    if (!hub_up) return false;
    start ? n_dl_on++ : n_dl_off++;
    pack.state = start ? EMBED_PACK_DOWNLOADING : EMBED_PACK_PAUSED;
    return true;
}
bool embed_pack_delete(void) {
    if (!hub_up) return false;
    n_delete++;
    memset(&pack, 0, sizeof pack);
    return true;
}

// Everything back to a new player's: no pack, no hub, the clock moved on past any pace or arming
static void fresh(void) {
    memset(&g_mod, 0, sizeof g_mod);
    snprintf(g_mod.ruleset, sizeof g_mod.ruleset, "hundred");
    snprintf(g_mod.courses, sizeof g_mod.courses, "local");
    g_mod.hundred = true;
    memset(&pack, 0, sizeof pack), memset(&hubst, 0, sizeof hubst);
    hub_up = false, hub_startable = true, challenge = 1, menu_up = restart_wait = false;
    n_configure = n_delete = n_dl_on = n_dl_off = n_ready_calls = n_ini = n_notices = n_excluded = 0;
    last_want = 0, removed[0] = 0, t_free = 10000000000ull;
    t_ms += 3600000;
    course_pack_reset();
}

static GameCoursePack rows(void) {
    GameCoursePack p;
    bool got = game_course_pack(&p);
    CHECK(got, "game_course_pack: false");
    return p;
}

// ---- the cases
// a new player: no pack, the ring's names with the MB, 10,000 suggested, the credit
static void none_yet(void) {
    fresh();
    GameCoursePack p = rows();
    CHECK(p.state == GCP_NONE && p.size == 0 && p.nsizes == SR_PACK_SIZES, "state %d size %d n %d", p.state, p.size,
          p.nsizes);
    CHECK(!strcmp(p.status, "None"), "status \"%s\"", p.status);
    CHECK(!strcmp(p.sizes[0], "None") && !strcmp(p.sizes[3], "10,000 courses (about 51 MB)"), "sizes \"%s\" \"%s\"",
          p.sizes[0], p.sizes[3]);
    CHECK(p.suggested == 3, "suggested %d", p.suggested);
    CHECK(p.credit && strstr(p.credit, "TheGreatRambler") && strstr(p.credit, "CC BY-NC-SA 4.0"), "credit");
    CHECK(p.free_bytes == t_free, "free %llu", p.free_bytes);
    CHECK(n_configure == 0 && n_ready_calls == 0, "nothing asked of the hub (configure %d, ready %d)", n_configure,
          n_ready_calls);
}

// a size is applied once the ring stands still: stepping through sizes starts one download, of the last
static void debounce(void) {
    fresh();
    game_course_pack_set(1, -1);
    GameCoursePack p = rows();
    CHECK(p.size == 1 && n_configure == 0, "at once: shown (size %d), not applied (configure %d)", p.size, n_configure);
    t_ms += 500, game_course_pack_set(2, -1);
    t_ms += 500, game_course_pack_set(3, -1);
    t_ms += 500, rows();
    CHECK(n_configure == 0, "still stepping: nothing applied (%d)", n_configure);
    t_ms += 1000, p = rows();
    CHECK(ini_get("course_pack") && !strcmp(ini_get("course_pack"), "10000"), "course_pack=%s",
          ini_get("course_pack") ? ini_get("course_pack") : "(unset)");
    CHECK(n_ready_calls == 0 && !hub_up, "the hub not started from the rows (UI thread) (%d)", n_ready_calls);
    CHECK(p.state == GCP_PLANNED && p.size == 3, "planned (state %d size %d)", p.state, p.size);
    course_pack_tick(t_ms);  // (the watch starts it and tells it the size)
    p = rows();
    CHECK(n_ready_calls == 1 && hub_up, "the watch started the hub (%d)", n_ready_calls);
    CHECK(n_configure == 1 && last_want == 10000 && !strcmp(last_use, "fallback"), "one configure of 10,000 (%d, %u, "
          "%s)", n_configure, last_want, last_use);
    CHECK(p.state == GCP_DOWNLOADING, "downloading (state %d)", p.state);
    // (the watch applies one too, without the rows drawn)
    game_course_pack_set(4, -1);
    t_ms += 1300, course_pack_tick(t_ms);
    CHECK(n_configure == 2 && last_want == 25000, "the watch applied 25,000 (%d, %u)", n_configure, last_want);
}

// not enough room: nothing started or saved (the ring back to the size there is), the row and a notice say why;
// after room is made the same size is chosen again
static void no_space(void) {
    fresh();
    t_free = 50000000;  // (50 MB: 10,000 courses need 51 MB + 50 MB)
    game_course_pack_set(3, -1);
    t_ms += 1300;
    GameCoursePack p = rows();
    course_pack_tick(t_ms);
    CHECK(n_configure == 0 && n_ready_calls == 0, "not started (%d, %d)", n_configure, n_ready_calls);
    CHECK(p.state == GCP_ERROR && !strcmp(p.status, "Stopped: Not enough free space (needs 101 MB, 50 MB free)."),
          "state %d \"%s\"", p.state, p.status);
    CHECK(p.size == 0 && !ini_get("course_pack") && g_mod.course_pack == 0, "not saved: the ring back to None (%d)",
          p.size);
    CHECK(p.note && strstr(p.note, "10,000 courses (about 51 MB): Not enough free space"), "note \"%s\"",
          p.note ? p.note : "");
    CHECK(n_notices == 1 && strstr(notices[0], "Not enough free space"), "a notice (%d)", n_notices);
    t_free = 10000000000ull;
    game_course_pack_set(3, -1);
    t_ms += 1300, rows(), course_pack_tick(t_ms);
    p = rows();
    CHECK(n_configure == 1 && last_want == 10000 && p.state == GCP_DOWNLOADING, "after room was made: started (%d, %d)",
          n_configure, p.state);
    CHECK(ini_get("course_pack") && !strcmp(ini_get("course_pack"), "10000"), "saved once it fits");
}

// a bigger size refused while a pack is there: the row keeps its state and says the size didn't fit; the ring stays
// at the size there is; USE IT then tells the hub the size it has, never the refused one
static void refused_bigger(void) {
    fresh();
    hub_up = true, g_mod.course_pack = 3;
    pack = (EmbedPackStatus){EMBED_PACK_READY, 10000, 10000, 40, 29000000, 29000000, 0, ""};
    t_free = 40000000;  // (40 MB: 15,000 more need 44 MB + 50 MB)
    game_course_pack_set(4, -1);
    t_ms += 1300;
    GameCoursePack p = rows();
    CHECK(n_configure == 0, "not told (%d)", n_configure);
    CHECK(!strcmp(p.status, "Ready, 10,000 courses, 29 MB. No room for 25,000"), "status \"%s\"", p.status);
    CHECK(p.state == GCP_READY && p.size == 3, "still ready, ring at 10,000 (%d, %d)", p.state, p.size);
    CHECK(!ini_get("course_pack") && g_mod.course_pack == 3, "course_pack not changed (%s)",
          ini_get("course_pack") ? ini_get("course_pack") : "unset");
    CHECK(p.desc && strstr(p.desc, "25,000 courses") && strstr(p.desc, "Not enough free space"), "desc says why");
    game_course_pack_set(-1, 1);
    CHECK(n_configure == 1 && last_want == 10000 && !strcmp(last_use, "never"), "USE IT: told 10,000 never (%d, %u, "
          "%s)", n_configure, last_want, last_use);
}

// the first-start page: a size chosen there doesn't start the hub while the menu is up or a chosen service waits for a
// restart (its feed would be fixed to the settings before "Use ..."); it starts once both are over
static void first_start(void) {
    fresh();
    menu_up = true;
    game_course_pack_set(3, -1);
    t_ms += 1300, rows();
    course_pack_tick(t_ms);
    CHECK(n_ready_calls == 0 && !hub_up, "menu up: not started (%d)", n_ready_calls);
    CHECK(ini_get("course_pack") && !strcmp(ini_get("course_pack"), "10000"), "the size saved");
    GameCoursePack p = rows();
    CHECK(p.desc && strstr(p.desc, "when the menu is closed"), "desc says when");
    restart_wait = true;  // ("Use OpenCourse World": the backend waits for a restart)
    menu_up = false;
    course_pack_tick(t_ms += 2000);
    CHECK(n_ready_calls == 0 && !hub_up, "restart waiting: not started (%d)", n_ready_calls);
    p = rows();
    CHECK(p.desc && strstr(p.desc, "when the game starts again"), "desc says when");
    restart_wait = false;  // (restarted: the new service in effect)
    course_pack_tick(t_ms += 2000);
    CHECK(n_ready_calls == 1 && hub_up && n_configure == 1 && last_want == 10000, "then started and told (%d, %d, %u)",
          n_ready_calls, n_configure, last_want);
}

// DOWNLOAD with no hub running and a pack paused in an earlier session: the watch starts the hub, then it goes on
static void download_before_hub(void) {
    fresh();
    g_mod.course_pack = 3;
    pack = (EmbedPackStatus){EMBED_PACK_PAUSED, 4200, 10000, 0, 12000000, 29000000, 0, ""};
    game_course_pack_download(true);
    CHECK(n_ready_calls == 0, "not started from the rows (%d)", n_ready_calls);
    course_pack_tick(t_ms);
    CHECK(hub_up && n_dl_on == 1 && pack.state == EMBED_PACK_DOWNLOADING, "started and going on (%d, %d)", n_dl_on,
          pack.state);
}

// DELETE: the first press arms, the second deletes; an armed press runs out
static void delete_confirm(void) {
    fresh();
    hub_up = true, g_mod.course_pack = 3;
    pack = (EmbedPackStatus){EMBED_PACK_READY, 10000, 10000, 40, 29000000, 29000000, 0, ""};
    game_course_pack_delete();
    GameCoursePack p = rows();
    CHECK(p.delete_armed && n_delete == 0, "first press: armed, nothing deleted");
    t_ms += 7000, p = rows();
    CHECK(!p.delete_armed, "armed runs out after a few seconds");
    game_course_pack_delete(), t_ms += 1000, game_course_pack_delete();
    p = rows();
    CHECK(n_delete == 1 && p.state == GCP_NONE && g_mod.course_pack == 0, "second press: deleted (%d, %d)", n_delete,
          p.state);
    CHECK(ini_get("course_pack") && !strcmp(ini_get("course_pack"), "none"), "course_pack=none");
    CHECK(p.note && strstr(p.note, "10,000 courses removed") , "note \"%s\"", p.note ? p.note : "");
    // no hub for these settings (own server): the pack's folder goes, the hub's cache doesn't
    fresh();
    hub_startable = false, g_mod.course_pack = 2;
    game_course_pack_delete(), game_course_pack_delete();
    CHECK(!strcmp(removed, "coursepack"), "no hub: coursepack/ removed (\"%s\")", removed);
}

// the app to the background and back: paused and resumed, unless the player cancelled
static void background(void) {
    fresh();
    hub_up = true, g_mod.course_pack = 3;
    pack = (EmbedPackStatus){EMBED_PACK_DOWNLOADING, 4200, 10000, 0, 12000000, 29000000, 0, ""};
    rows();
    course_pack_background(true);
    CHECK(n_dl_off == 1 && pack.state == EMBED_PACK_PAUSED, "away: paused (%d)", n_dl_off);
    course_pack_background(false);
    CHECK(n_dl_on == 1 && pack.state == EMBED_PACK_DOWNLOADING, "back: going on (%d)", n_dl_on);
    game_course_pack_download(false);  // (CANCEL DOWNLOAD)
    course_pack_background(true), course_pack_background(false);
    CHECK(n_dl_on == 1, "cancelled by the player: not resumed by coming back (%d)", n_dl_on);
    game_course_pack_download(true);
    CHECK(n_dl_on == 2, "DOWNLOAD: going on (%d)", n_dl_on);
}

// after a restart: the hub is told the size chosen (unless the pack was deleted outside the game); the downloads are
// kept out of the device's backups, never server/ itself
static void reconcile(void) {
    fresh();
    mkdir("server", 0755);
    g_mod.course_pack = 3;
    hub_up = true;  // (its pack.json from before: nothing planned)
    course_pack_tick(t_ms);
    CHECK(n_configure == 1 && last_want == 10000, "told 10,000 (%d, %u)", n_configure, last_want);
    bool cache = false, packdir = false, server = false;
    for (int i = 0; i < n_excluded; i++)
        cache |= !strcmp(excluded[i], "server/cache"), packdir |= !strcmp(excluded[i], "coursepack"),
            server |= !strcmp(excluded[i], "server");
    CHECK(cache && packdir && !server, "backup exclusion: cache %d, pack %d, never server/ (%d)", cache, packdir, server);
    course_pack_tick(t_ms + 2000);
    CHECK(n_configure == 1, "told once (%d)", n_configure);
    // deleted from the Files app: missing, left to the player
    fresh();
    g_mod.course_pack = 3, hub_up = true;
    pack.state = EMBED_PACK_MISSING, pack.want = 5000;
    course_pack_tick(t_ms);
    GameCoursePack p = rows();
    CHECK(n_configure == 0 && !strcmp(p.status, "Not there any more"), "missing: not fetched again by itself (%d, "
          "\"%s\")", n_configure, p.status);
}

// the notices: ready, the feed down with the pack dealing, 100 Mario added once (never for ruleset=smm2)
static void notices_case(void) {
    fresh();
    hub_up = true, g_mod.course_pack = 3;
    pack = (EmbedPackStatus){EMBED_PACK_DOWNLOADING, 9900, 10000, 0, 28700000, 29000000, 0, ""};
    hubst.feed_state = EMBED_FEED_OK;
    course_pack_tick(t_ms);
    pack.state = EMBED_PACK_READY, pack.have = 10000, pack.bytes = 29000000;
    course_pack_tick(t_ms += 2000);
    CHECK(n_notices == 1 && !strcmp(notices[0], "Course pack ready: 10,000 courses (29 MB)."), "ready: \"%s\"",
          n_notices ? notices[0] : "");
    // (feed: with ours + local there is none; the down notice needs a feed - tgrcode)
    snprintf(g_mod.courses, sizeof g_mod.courses, "tgrcode");
    hubst.pack[0] = 300, hubst.feed_state = EMBED_FEED_DOWN;
    course_pack_tick(t_ms += 2000);
    CHECK(n_notices == 2 && !strcmp(notices[1], "TGRCode isn't answering, so 100 Mario plays courses from your course "
          "pack."), "down: \"%s\"", n_notices > 1 ? notices[1] : "");
    course_pack_tick(t_ms += 2000);
    CHECK(n_notices == 2, "said once per change (%d)", n_notices);

    fresh();
    challenge = 2;
    course_pack_tick(t_ms);
    course_pack_tick(t_ms + 5000);
    CHECK(n_notices == 0, "split: not in the first seconds (%d)", n_notices);
    course_pack_tick(t_ms + 25000);
    CHECK(n_notices == 1 && strstr(notices[0], "Challenge Modes now has SMM1's 100 Mario Challenge too"), "split: once");
    CHECK(ini_get("split_notice") && !strcmp(ini_get("split_notice"), "shown"), "split_notice=shown");
    course_pack_tick(t_ms + 30000);
    CHECK(n_notices == 1, "not again (%d)", n_notices);
    fresh();
    challenge = 2;
    snprintf(g_mod.ruleset, sizeof g_mod.ruleset, "smm2");
    course_pack_tick(t_ms), course_pack_tick(t_ms + 25000);
    CHECK(n_notices == 0, "ruleset=smm2: 100 Mario stays off, nothing said (%d)", n_notices);
}

// USE IT: When needed / Never, saved and told to the hub
static void use_it(void) {
    fresh();
    hub_up = true, g_mod.course_pack = 3;
    pack = (EmbedPackStatus){EMBED_PACK_READY, 10000, 10000, 40, 29000000, 29000000, 0, ""};
    game_course_pack_set(-1, 1);
    CHECK(ini_get("course_pack_use") && !strcmp(ini_get("course_pack_use"), "never"), "course_pack_use=never");
    CHECK(n_configure == 1 && !strcmp(last_use, "never") && last_want == 10000, "told (%d, %s, %u)", n_configure,
          last_use, last_want);
    GameCoursePack p = rows();
    CHECK(p.use == 1, "use %d", p.use);
    game_course_pack_set(-1, 0);
    CHECK(!strcmp(ini_get("course_pack_use"), "fallback"), "course_pack_use=fallback");
}

// CHALLENGE COURSES: who deals 100 Mario's courses, from the hub's stock
static void supply_row(void) {
    fresh();
    GameCoursePack p = rows();
    CHECK(!strcmp(p.supply, "This device"), "no hub yet: \"%s\"", p.supply);
    hub_up = true, hubst.service[0] = 2, hubst.service[2] = 3;
    t_ms += 1000, p = rows();
    CHECK(!strcmp(p.supply, "This device: 5 ready"), "held: \"%s\"", p.supply);
    challenge = 0, t_ms += 1000, p = rows();
    CHECK(!strcmp(p.supply, "No 100 Mario with these settings"), "challenge=service: \"%s\"", p.supply);
    challenge = 1;
    snprintf(g_mod.courses, sizeof g_mod.courses, "server");
    g_mod.courses_set = true, t_ms += 1000, p = rows();
    CHECK(!strcmp(p.supply, "Your course server"), "own server: \"%s\"", p.supply);
}

static const struct { const char *name; void (*fn)(void); } cases[] = {
    {"none_yet", none_yet},   {"debounce", debounce},         {"no_space", no_space},   {"delete", delete_confirm},
    {"background", background}, {"reconcile", reconcile},     {"notices", notices_case}, {"use_it", use_it},
    {"supply_row", supply_row}, {"refused_bigger", refused_bigger}, {"first_start", first_start},
    {"download_before_hub", download_before_hub},
};

int main(int argc, char **argv) {
    char dir[] = "/tmp/test_course_pack.XXXXXX";
    if (!mkdtemp(dir) || chdir(dir)) { printf("no folder to run in\n"); return 1; }
    int bad = 0;
    for (size_t k = 0; k < sizeof cases / sizeof *cases; k++) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; i++) wanted |= !strcmp(argv[i], cases[k].name);
        if (!wanted) continue;
        int before = failures;
        cases[k].fn();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", cases[k].name);
        bad += failures != before;
    }
    rmdir("server/cache"), rmdir("server"), rmdir("coursepack");
    if (chdir("/") == 0) rmdir(dir);
    if (bad) { printf("FAILURES\n"); return 1; }
    printf("ALL PASS\n");
    return 0;
}
