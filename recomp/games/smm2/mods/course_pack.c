// The optional offline course pack's rows (0.7.20; runtime/game_rows.h GameCoursePack, recomp/docs/course-supply.md):
// the game side of the first-start page's "OFFLINE COURSES (OPTIONAL)" and the Online tab's "OFFLINE COURSES", from
// the built-in server's pack (runtime/net/embed_server.h embed_pack_*) and supply_rules.h's texts; course_pack= /
// course_pack_use= in smm2mods.ini; the download paused while the app is in the background and resumed after; free
// space before a download (plat_free_bytes); iOS backup exclusion of coursepack/ and server/cache/; the course
// supply's notices.
//
// The pack is the hub's (core/crates/server/src/pack.rs): it downloads, keeps pack.json and reports its state. This
// file only tells it what the player chose and shows what it says. smm2mods.ini is what the player chose, the hub's
// pack.json what is on the device: when the hub starts (this process) and its pack is not the size chosen, it is
// told again (a pack chosen while no hub ran, or a hub from before the choice), unless the pack was deleted outside the
// game (state missing: the player says what then, with DOWNLOAD or DELETE).
//
// Owner, 2026-12-08 (OWNER_DECISIONS 1-2): optional, default None; sizes by number of courses with the approximate
// MB, 10,000 suggested; "When needed" or "Never" only; the attribution (CC BY-NC-SA 4.0, TheGreatRambler) shown.
//
// Threads: game_course_pack* on the UI thread (each frame while a page with the rows is up: answers from what this file
// keeps, the hub's status at most every 250 ms - an in-process call, never the network); the watch (a host thread,
// started with the mod's settings) every 2 s; the SDL event watch on whichever thread sends the event.
//
// The hub is started for the pack by the watch only, never from the rows (a size chosen on the UI thread would start
// it there, with the settings of that moment: on a new player's first-start page that is this device's courses before
// "Use OpenCourse World" is pressed, and the hub's feed is fixed for the process - CRITIQUE 13; the start also reads
// the game's image, a hitch on the UI thread). The watch starts it once the menu is closed and no change of service
// waits for a restart (start_allowed), outside g_lock; the size is then told to it (the reconcile below).
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef COURSE_PACK_TEST
#include <SDL3/SDL.h>
#endif

#include "../../../runtime/game_rows.h"
#include "../../../runtime/net/embed_server.h"
#include "../../../runtime/net/netcfg.h"
#include "../../../runtime/platform.h"
#include "mod.h"
#include "supply_rules.h"

#define PACK_DIR "coursepack"   // (in the data folder, as the hub's: settings.c start_builtin_server)
#define CACHE_DIR "server/cache"
#define APPLY_AFTER_MS 1200     // a size is applied once the ring has stood still this long (stepping through the
                                // sizes would start and shrink downloads on the way)
#define ARMED_MS 6000           // DELETE's first press stays armed this long
#define STATUS_EVERY_MS 250

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_pending = -1;            // a size chosen on the ring, not applied yet (-1 none)
static uint64_t g_pending_at, g_armed_at, g_status_at;
static bool g_armed;
static char g_error[160];             // this side's stop (no space): shown until the next try
static char g_note[200];              // what the last action did ("Deleted: 9,800 courses.")
static EmbedPackStatus g_ps;          // the hub's pack, as last asked
static EmbedHubStatus g_hs;
static bool g_have_ps, g_have_hs;
static bool g_bg_paused, g_user_paused;  // paused by the background watch / by CANCEL DOWNLOAD
static bool g_reconciled;             // the hub was told the size chosen (once per process)
static int g_hub_backend = -1;        // the backend in effect when the hub was first seen (its feed is fixed then)
static unsigned g_refused;            // a size refused for space (courses; 0 none): the row says so until the next try
static bool g_start_wanted;           // the hub to be started by the watch for the pack (start_allowed)
static bool g_resume_wanted;          // ... and DOWNLOAD pressed before it ran: a paused pack goes on once it does

#ifndef COURSE_PACK_TEST
extern bool menu_input_captured(void);  // runtime/ui/menu.mm: the menu is up
#else
bool menu_input_captured(void);
#endif

static uint64_t now_ms(void) { return plat_now_ns() / 1000000ull; }

// Whether this build has the pack at all: the built-in server linked (RECOMP_EMBED_SERVER; not on Android today, whose
// build has no server - course-supply.md "Not in this release")
static bool pack_built(void) {
#ifdef RECOMP_EMBED_SERVER
    return true;
#else
    return false;
#endif
}

// The hub's status, asked at most every STATUS_EVERY_MS (g_lock held)
static void refresh(bool force) {
    uint64_t t = now_ms();
    if (!force && g_status_at && t - g_status_at < STATUS_EVERY_MS) return;
    g_status_at = t;
    EmbedPackStatus ps;
    EmbedHubStatus hs;
    memset(&ps, 0, sizeof ps), memset(&hs, 0, sizeof hs);
    g_have_ps = embed_pack_status(&ps);
    if (g_have_ps) g_ps = ps, g_ps.error[sizeof g_ps.error - 1] = 0;
    g_have_hs = embed_hub_status(&hs);
    if (g_have_hs) g_hs = hs;
}

// Bytes per course as measured on this device (0: none yet, the estimate is used)
static unsigned measured_bpc(void) {
    return g_have_ps && g_ps.have >= 50 && g_ps.bytes ? (unsigned)(g_ps.bytes / g_ps.have) : 0;
}

static uint64_t free_here(void) {
    struct stat st;
    return plat_free_bytes(stat(PACK_DIR, &st) == 0 ? PACK_DIR : ".");
}

// iOS / iPadOS: the pack and the hub's course cache are downloads, kept out of the device's backups - never server/
// itself (bests, the player's own courses, the local account: CRITIQUE B10). Elsewhere nothing to do.
static void exclude_downloads(bool pack) {
    struct stat st;
    if (stat("server", &st) == 0) {
        if (mkdir(CACHE_DIR, 0755) == 0 || errno == EEXIST) plat_exclude_from_backup(CACHE_DIR);
    }
    if (pack && (mkdir(PACK_DIR, 0755) == 0 || errno == EEXIST)) plat_exclude_from_backup(PACK_DIR);
}

// Whether the watch may start the hub for the pack now: not while the menu is up (the first-start page or the Online
// tab, where a service may still be chosen), nor while a chosen service waits for the game to restart (the hub would
// keep the old one's feed for the whole process)
static bool start_allowed(void) { return !menu_input_captured() && !net_backend_restart_needed(); }

// The player's size, applied: the space check first (a pack that wouldn't fit is not started, says why, and is not
// saved: the ring goes back to the size there is, so trying again after making room is a step on it), then saved and
// the hub told (it starts, grows or shrinks the download; 0 deletes the pack) - or, with no hub running, the watch
// asked to start one (start_allowed) and tell it. False: refused. g_lock held.
static bool apply_size(int size) {
    if (size < 0 || size >= SR_PACK_SIZES) size = 0;
    unsigned want = sr_pack_sizes[size];
    g_error[0] = 0, g_note[0] = 0, g_refused = 0;
    if (want) {
        uint64_t need, fr = free_here();
        if (!sr_pack_space_ok(want, g_have_ps ? g_ps.have : 0, measured_bpc(), fr, &need)) {
            char label[64];
            sr_space_text(need, fr, g_error, sizeof g_error);
            sr_pack_size_label(size, measured_bpc(), label, sizeof label);
            g_refused = want;
            snprintf(g_note, sizeof g_note, "%s: %s The pack stays as it was.", label, g_error);
            LOG("[mod] course pack: %s courses refused: %s\n", sr_pack_size_value(size), g_error);
            // (the notice isn't drawn over the menu, where this is chosen: the rows say it there)
            pthread_mutex_unlock(&g_lock);
            course_notice(g_note);
            pthread_mutex_lock(&g_lock);
            return false;
        }
        exclude_downloads(true);
    }
    if (size != g_mod.course_pack) {
        g_mod.course_pack = size;
        mod_ini_set("course_pack", sr_pack_size_value(size));
        LOG("[mod] course pack: %s courses chosen\n", sr_pack_size_value(size));
    }
    g_user_paused = false;
    if (embed_pack_configure(want, sr_pack_use_value(g_mod.course_pack_use))) g_reconciled = true;
    else if (want && !mod_builtin_feed()[0]) {
        g_start_wanted = true, g_reconciled = false;  // (told once the watch has started it)
        LOG("[mod] course pack: the built-in server starts for it %s\n", start_allowed() ? "now" : "once the menu is "
            "closed and no change of service waits for a restart");
    } else
        LOG("[mod] course pack: the built-in server didn't take it (%s); kept in smm2mods.ini for when it does\n",
            mod_builtin_feed()[0] ? "no pack support in it" : "not running");
    refresh(true);
    return true;
}

// A size chosen on the ring and standing still long enough: applied (g_lock held)
static void apply_pending(void) {
    if (g_pending < 0 || now_ms() - g_pending_at < APPLY_AFTER_MS) return;
    int size = g_pending;
    g_pending = -1;
    apply_size(size);
}

// ---- the rows (runtime/game_rows.h)
bool game_course_pack(GameCoursePack *out) {
    if (!pack_built()) return false;
    mod_settings_load();
    static char labels[SR_PACK_SIZES][64], status[160], desc[900], supply[96], supply_desc[600];
    static const char *names[SR_PACK_SIZES];
    pthread_mutex_lock(&g_lock);
    apply_pending();
    refresh(false);
    if (g_armed && now_ms() - g_armed_at > ARMED_MS) g_armed = false;
    memset(out, 0, sizeof *out);

    // the pack: the hub's word, else what is chosen (no hub yet: nothing downloaded in this process)
    EmbedPackStatus ps = g_ps;
    if (!g_have_ps) {
        memset(&ps, 0, sizeof ps);
        ps.want = sr_pack_sizes[g_mod.course_pack];
        ps.state = ps.want ? EMBED_PACK_PLANNED : EMBED_PACK_NONE;
        ps.use = g_mod.course_pack_use;
    }
    // (a stop of this side's - no space - shown in place of the state; with a pack there and going, next to it)
    bool going = ps.state == EMBED_PACK_DOWNLOADING || ps.state == EMBED_PACK_PAUSED || ps.state == EMBED_PACK_READY;
    if (g_error[0] && !going) ps.state = EMBED_PACK_ERROR, snprintf(ps.error, sizeof ps.error, "%s", g_error);
    unsigned bpc = measured_bpc();
    for (int i = 0; i < SR_PACK_SIZES; i++) sr_pack_size_label(i, bpc, labels[i], sizeof labels[i]), names[i] = labels[i];
    out->state = ps.state;
    out->have = ps.have, out->want = ps.want, out->played = ps.played;
    out->bytes = ps.bytes;
    out->total = ps.total_est ? ps.total_est : (uint64_t)ps.want * (bpc ? bpc : SR_PACK_BYTES_EST);
    out->percent = sr_pack_percent(ps.have, ps.want);
    out->sizes = names, out->nsizes = SR_PACK_SIZES;
    out->size = g_pending >= 0 ? g_pending : g_mod.course_pack;
    out->suggested = SR_PACK_SUGGESTED;
    out->use = g_mod.course_pack_use;
    sr_pack_status_text(ps.state, ps.have, ps.want, ps.bytes, ps.error, status, sizeof status);
    if (g_refused && g_error[0] && going) {
        char was[160];
        snprintf(was, sizeof was, "%s", status);
        sr_refused_status(was, g_refused, status, sizeof status);
    }
    out->status = status;
    out->free_bytes = free_here();
    out->delete_armed = g_armed;

    char played[200] = "";
    if (ps.have) {
        snprintf(played, sizeof played, " %u played so far.", ps.played);
        if (ps.played * 5 >= ps.have * 4 && out->size + 1 < SR_PACK_SIZES)
            snprintf(played + strlen(played), sizeof played - strlen(played), " That's most of it: a bigger size "
                     "brings more.");
    }
    // (the hub not started yet for a size chosen: when it will be)
    const char *waits = !g_start_wanted || g_have_ps ? "" : net_backend_restart_needed() ? " It starts downloading "
                        "when the game starts again with the service you chose." : " It starts downloading when the "
                        "menu is closed.";
    snprintf(desc, sizeof desc, "Archived courses kept on this device for SMM1's 100 Mario Challenge: for when your "
             "service isn't chosen, isn't answering or has none ready, and for Expert and Super Expert, where services "
             "have few. From TheGreatRambler's archive of Course World up to February 2022 (CC BY-NC-SA 4.0). "
             "Downloads in the background; you can play meanwhile.%s%s%s%s", played, waits,
             ps.state == EMBED_PACK_MISSING ? " Its files were deleted outside the game: DOWNLOAD fetches them again, "
             "DELETE forgets it." : "", g_note[0] ? "\n\n" : "");
    if (g_note[0]) snprintf(desc + strlen(desc), sizeof desc - strlen(desc), "%s", g_note);
    out->desc = desc;
    out->credit = SR_PACK_CREDIT;

    // CHALLENGE COURSES: who deals 100 Mario's courses now, and how many are ready
    char feedbuf[300];
    const char *feed = NULL;
    int ch = mod_challenge();
    if (ch) {
        int b = (int)net_backend_setting();
        HyMode m = hy_mode_split(b, g_mod.hundred, g_mod.course_world, g_mod.courses_set, false);
        feed = hy_feed(b, m, g_mod.courses, "https://opencourse.world", feedbuf, sizeof feedbuf);
        if (feed && mod_builtin_smm1() > 0) {  // (the SMM1 archive in front: its name when it deals alone)
            static char withsmm1[320];
            feed = sr_smm1_feed(mod_builtin_smm1(), feed, withsmm1, sizeof withsmm1);
        }
    }
    unsigned ready = 0, pack = 0;
    for (int d = 0; d < 4; d++) ready += g_hs.service[d], pack += g_hs.pack[d];
    if (!g_mod.course_pack || g_mod.course_pack_use == 1) pack = 0;
    if (!ch) snprintf(supply, sizeof supply, "No 100 Mario with these settings");
    else if (!feed) snprintf(supply, sizeof supply, "Your course server");
    else if (g_hub_backend >= 0 && g_hub_backend != (int)net_backend_setting())
        snprintf(supply, sizeof supply, "%s from the next app start", sr_feed_name(feed));
    else if (!g_have_hs) snprintf(supply, sizeof supply, "%s", sr_feed_name(feed));  // (no stock to say yet)
    else sr_supply_text(feed, g_hs.feed_state, ready, pack, supply, sizeof supply);
    out->supply = supply;
    if (g_have_hs)
        snprintf(supply_desc, sizeof supply_desc, "Courses SMM1's 100 Mario Challenge can deal right away, held on "
                 "this device. From your service: Easy %u, Normal %u, Expert %u, Super Expert %u. From the course pack: "
                 "Easy %u, Normal %u, Expert %u, Super Expert %u.\n\nYour service's courses come first; the pack fills "
                 "Expert and Super Expert, and Easy and Normal when the service isn't answering or has none ready.",
                 g_hs.service[0], g_hs.service[1], g_hs.service[2], g_hs.service[3], g_hs.pack[0], g_hs.pack[1],
                 g_hs.pack[2], g_hs.pack[3]);
    else
        snprintf(supply_desc, sizeof supply_desc, "Where SMM1's 100 Mario Challenge gets its courses. %s", !ch ?
                 "100 Mario is off with these settings (the Mods tab, or challenge=service)." : !feed ? "Your own "
                 "course server deals them (the course pack isn't used with it)." : "The course server built into the "
                 "app starts when Challenge Modes needs it; it holds the courses on this device.");
    out->supply_desc = supply_desc;
    out->note = g_note;
    pthread_mutex_unlock(&g_lock);
    return true;
}

// ---- 100 Mario's course source: SMM2 courses / the SMM1 archive / Mix (smm1_courses=; supply_rules.h SR_SMM1_*). The
// hub takes it when it starts (one per process: settings.c start_builtin_server), so a change waits for the next start.
bool game_course_source(GameCourseSource *out) {
    static const char *const choices[] = SR_SMM1_CHOICES;
    static char status[160], status_desc[600];
    mod_settings_load();
    pthread_mutex_lock(&g_lock);
    refresh(false);
    out->choices = choices, out->nchoices = 3, out->use = g_mod.smm1_courses;
    out->hint = SR_SMM1_HINT, out->desc = SR_SMM1_DESC;
    int running = mod_builtin_smm1();
    status_desc[0] = 0;
    if (running >= 0 && running != g_mod.smm1_courses)
        snprintf(status, sizeof status, "From the next start"),
            snprintf(status_desc, sizeof status_desc, "The course server built into the app runs with the choice it "
                     "started with: this one takes effect when the game starts again.");
    else if (!g_mod.smm1_courses || !g_have_hs || running < 0) status[0] = 0;
    else if (g_hs.smm1_state == EMBED_FEED_DOWN)
        snprintf(status, sizeof status, "Not answering: SMM2 courses for now"),
            snprintf(status_desc, sizeof status_desc, "The SMM1 archive isn't answering. 100 Mario deals SMM2 courses "
                     "(your service's, the course pack's, the ones on this device) and the game asks the archive again "
                     "later, less often each time it fails.");
    else {
        unsigned n = g_hs.smm1[0] + g_hs.smm1[1] + g_hs.smm1[2] + g_hs.smm1[3];
        snprintf(status, sizeof status, "SMM1 archive: %u ready", n);
        snprintf(status_desc, sizeof status_desc, "SMM1 courses converted and kept on this device, not played yet: "
                 "Easy %u, Normal %u, Expert %u, Super Expert %u. More are fetched a few at a time as runs use them.",
                 g_hs.smm1[0], g_hs.smm1[1], g_hs.smm1[2], g_hs.smm1[3]);
    }
    out->status = status, out->status_desc = status_desc;
    pthread_mutex_unlock(&g_lock);
    return true;
}

void game_course_source_set(int use) {
    if (use < 0 || use > 2) return;
    mod_settings_load();
    if (use == g_mod.smm1_courses) return;
    g_mod.smm1_courses = use;
    mod_ini_set("smm1_courses", sr_smm1_use_value(use));
    LOG("[mod] 100 Mario courses: %s (from the next start)\n", sr_smm1_use_value(use));
}

void game_course_pack_set(int size, int use) {
    if (!pack_built()) return;
    mod_settings_load();
    pthread_mutex_lock(&g_lock);
    g_armed = false;
    if (use == 0 || use == 1) {
        if (use != g_mod.course_pack_use) {
            g_mod.course_pack_use = use;
            mod_ini_set("course_pack_use", sr_pack_use_value(use));
            LOG("[mod] course pack: use %s\n", sr_pack_use_value(use));
            // (the hub told with the size it has: a change of USE IT never grows the pack, so no space to check -
            // the size chosen reaches it only through apply_size and its check. No hub: it starts with the ini's.)
            refresh(true);
            if (g_have_ps && g_ps.want && g_ps.state != EMBED_PACK_MISSING)
                embed_pack_configure(g_ps.want, sr_pack_use_value(use));
        }
    }
    if (size >= 0 && size < SR_PACK_SIZES && size != (g_pending >= 0 ? g_pending : g_mod.course_pack))
        g_pending = size, g_pending_at = now_ms();
    pthread_mutex_unlock(&g_lock);
}

void game_course_pack_download(bool start) {
    if (!pack_built()) return;
    mod_settings_load();
    pthread_mutex_lock(&g_lock);
    g_armed = false;
    if (g_pending >= 0) g_pending_at = 0;  // (a size still waiting: now)
    apply_pending();
    if (start) {
        g_user_paused = false;
        if (g_mod.course_pack && (!g_have_ps || g_ps.want != sr_pack_sizes[g_mod.course_pack] ||
                                  g_ps.state == EMBED_PACK_MISSING || g_error[0]))
            apply_size(g_mod.course_pack);  // (the space check again, and the hub started and told)
        if (!g_error[0]) {
            if (embed_pack_download(true)) LOG("[mod] course pack: download on\n");
            else if (g_mod.course_pack && !mod_builtin_feed()[0])
                g_start_wanted = g_resume_wanted = true;  // (the watch starts the hub, then it goes on)
        }
    } else {
        g_user_paused = true;
        if (embed_pack_download(false)) LOG("[mod] course pack: download paused\n");
    }
    refresh(true);
    pthread_mutex_unlock(&g_lock);
}

void game_course_pack_delete(void) {
    if (!pack_built()) return;
    mod_settings_load();
    pthread_mutex_lock(&g_lock);
    if (!g_armed || now_ms() - g_armed_at > ARMED_MS) {
        g_armed = true, g_armed_at = now_ms();
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_armed = false, g_pending = -1, g_error[0] = 0, g_user_paused = false;
    unsigned had = g_have_ps ? g_ps.have : 0;
    // (the hub deletes it, keeping the courses a run has queued: CRITIQUE B11. Started here if it isn't yet - a pack
    // on the device with no hub running is rare: the watch starts one at each start when a pack is chosen - outside
    // g_lock, so the rows' other calls don't wait on it)
    pthread_mutex_unlock(&g_lock);
    mod_server_ready();
    pthread_mutex_lock(&g_lock);
    g_start_wanted = g_resume_wanted = false;
    bool hub = embed_pack_delete();
    // (no hub for these settings - the player's own server, challenge=service: the folder is the pack's alone, and the
    // copies a run dealt are in server/cache, not there. Never under a hub that runs: its files are its own.)
    bool removed = !hub && !mod_builtin_feed()[0] && plat_remove_tree(PACK_DIR);
    g_mod.course_pack = 0;
    mod_ini_set("course_pack", "none");
    char n[24];
    int k = snprintf(n, sizeof n, "%u", had);
    if (had >= 1000 && k < 20) memmove(n + k - 2, n + k - 3, 4), n[k - 3] = ',';  // ("9,800": below 1,000,000)
    snprintf(g_note, sizeof g_note, "Deleted: %s courses removed from this device.", n);
    LOG("[mod] course pack: deleted (%u courses)%s\n", had, hub ? "" : removed ? ", its folder removed (no built-in "
        "server)" : ", the built-in server has no pack support");
    refresh(true);
    pthread_mutex_unlock(&g_lock);
}

// ---- the watch: every 2 s while the app runs. A pack chosen goes on downloading after a restart (the hub started);
// the hub told the size chosen once; the notices on a change of state. now_ms: the clock (tests).
static int g_last_pack = -1, g_last_feed = -1, g_last_smm1 = -1;
static uint64_t g_started_ms;

void course_pack_tick(uint64_t t) {
    pthread_mutex_lock(&g_lock);
    if (!g_started_ms) g_started_ms = t ? t : 1;
    apply_pending();
    if (g_armed && t - g_armed_at > ARMED_MS) g_armed = false;
    refresh(true);
    // the hub started for the pack (a size chosen while none ran, a pack chosen at an earlier start), once allowed;
    // outside g_lock (the start reads the game's image)
    if (g_start_wanted && mod_builtin_feed()[0]) g_start_wanted = false;  // (running already)
    if (g_start_wanted && start_allowed()) {
        g_start_wanted = false;
        pthread_mutex_unlock(&g_lock);
        mod_server_ready();
        pthread_mutex_lock(&g_lock);
        LOG("[mod] course pack: %s courses chosen; the built-in server %s\n", sr_pack_size_value(g_mod.course_pack),
            mod_builtin_feed()[0] ? "started for it" : "not started (these settings have none)");
        refresh(true);
    }
    char text[300] = "";
    if (g_have_hs && g_hub_backend < 0) {  // (the hub is up: its feed is this backend's until the app starts again)
        g_hub_backend = (int)net_backend();
        exclude_downloads(g_mod.course_pack != 0);
    }
    // the size chosen, told to the hub once it runs (a choice made while none ran; a pack.json of another size)
    if (g_have_ps && !g_reconciled) {
        g_reconciled = true;
        unsigned want = sr_pack_sizes[g_mod.course_pack];
        if (g_ps.want != want && g_ps.state != EMBED_PACK_MISSING) {
            LOG("[mod] course pack: the server has %u courses planned, %u chosen\n", g_ps.want, want);
            apply_size(g_mod.course_pack);
        }
    }
    // DOWNLOAD pressed before the hub ran: a pack it found paused goes on (unless CANCEL DOWNLOAD since)
    if (g_resume_wanted && g_have_ps) {
        g_resume_wanted = false;
        if (g_ps.state == EMBED_PACK_PAUSED && !g_user_paused && embed_pack_download(true))
            LOG("[mod] course pack: download on\n");
    }
    // notices: the download done or stopped; the feed down with the pack (or the device's courses) dealing instead
    int pack = g_have_ps ? g_ps.state : -1, feed = g_have_hs ? g_hs.feed_state : -1;
    if (g_last_pack == EMBED_PACK_DOWNLOADING && pack == EMBED_PACK_READY)
        sr_ready_notice(g_ps.have, g_ps.bytes, text, sizeof text);
    else if (g_last_pack == EMBED_PACK_DOWNLOADING && pack == EMBED_PACK_ERROR && g_ps.error[0])
        snprintf(text, sizeof text, "The course pack's download stopped: %s", g_ps.error);
    else if (g_last_feed >= 0 && g_last_feed != EMBED_FEED_DOWN && feed == EMBED_FEED_DOWN) {
        char buf[300];
        int b = (int)net_backend();
        HyMode m = hy_mode_split(b, g_mod.hundred, g_mod.course_world, g_mod.courses_set, false);
        const char *f = hy_feed(b, m, g_mod.courses, "https://opencourse.world", buf, sizeof buf);
        char withsmm1[320];
        if (f && mod_builtin_smm1() > 0) f = sr_smm1_feed(mod_builtin_smm1(), f, withsmm1, sizeof withsmm1);
        unsigned packed = 0;
        for (int d = 0; d < 4; d++) packed += g_hs.pack[d];
        if (f && *f) sr_down_notice(f, packed && g_mod.course_pack_use == 0, text, sizeof text);
    }
    // mixed: the archive down has its own notice (alone, the feed's state above is the archive's)
    int smm1 = g_have_hs && mod_builtin_smm1() == 2 ? g_hs.smm1_state : -1;
    if (!text[0] && g_last_smm1 >= 0 && g_last_smm1 != EMBED_FEED_DOWN && smm1 == EMBED_FEED_DOWN)
        snprintf(text, sizeof text, "The SMM1 archive isn't answering, so 100 Mario plays SMM2 courses for now.");
    g_last_pack = pack, g_last_feed = feed, g_last_smm1 = smm1;
    // once: 100 Mario is new on this service (split mode), for a player who has it on
    bool split = !text[0] && t - g_started_ms >= 20000 &&
                 sr_split_notice_due(mod_challenge(), g_mod.ruleset, g_mod.split_notice);
    pthread_mutex_unlock(&g_lock);
    if (text[0]) course_notice(text);
    if (split && course_notice("Challenge Modes now has SMM1's 100 Mario Challenge too: ZL / ZR switch between it and "
                               "SMM2's Endless Challenge. Its runs stay on this device.")) {
        snprintf(g_mod.split_notice, sizeof g_mod.split_notice, "shown");
        mod_ini_set("split_notice", "shown");
    }
}

// The app to the background and back (iOS, iPadOS, Android): the download pauses (a suspended app's connections are
// cut, and it would fail its way into "paused" anyway) and goes on as the app comes back - unless the player had
// cancelled it.
void course_pack_background(bool away) {
    pthread_mutex_lock(&g_lock);
    if (away && g_have_ps && g_ps.state == EMBED_PACK_DOWNLOADING && !g_bg_paused) {
        g_bg_paused = embed_pack_download(false);
        if (g_bg_paused) LOG("[mod] course pack: paused (the app is in the background)\n");
    } else if (!away && g_bg_paused) {
        g_bg_paused = false;
        if (!g_user_paused && embed_pack_download(true)) LOG("[mod] course pack: going on (the app is back)\n");
    }
    pthread_mutex_unlock(&g_lock);
}

#ifndef COURSE_PACK_TEST
static bool SDLCALL away_watch(void *userdata, SDL_Event *e) {
    (void)userdata;
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND || e->type == SDL_EVENT_DID_ENTER_BACKGROUND)
        course_pack_background(true);
    else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) course_pack_background(false);
    return true;
}

static void *watch_thread(void *arg) {
    (void)arg;
    // (the game loaded and its window up: the hub reads the course keys from the game's own code)
    while (!g_romfs_dir || !SDL_WasInit(SDL_INIT_VIDEO)) SDL_Delay(500);
    SDL_AddEventWatch(away_watch, NULL);
    SDL_Delay(3000);
    // a pack chosen: the hub starts (the next tick, once the first-start page is answered and the menu closed), so its
    // download goes on from where it was
    pthread_mutex_lock(&g_lock);
    if (g_mod.course_pack) g_start_wanted = true;
    pthread_mutex_unlock(&g_lock);
    for (;;) {
        course_pack_tick(now_ms());
        SDL_Delay(2000);
    }
    return NULL;
}
#endif

#ifdef COURSE_PACK_TEST
void course_pack_reset(void) {  // (tools/test_course_pack.c: each case from a new process's state)
    g_pending = -1, g_pending_at = g_armed_at = g_status_at = 0, g_armed = false, g_error[0] = g_note[0] = 0;
    memset(&g_ps, 0, sizeof g_ps), memset(&g_hs, 0, sizeof g_hs), g_have_ps = g_have_hs = false;
    g_bg_paused = g_user_paused = g_reconciled = false, g_hub_backend = -1;
    g_refused = 0, g_start_wanted = g_resume_wanted = false;
    g_last_pack = g_last_feed = g_last_smm1 = -1, g_started_ms = 0;
}
#endif

void course_pack_settings_loaded(void) {
#ifndef COURSE_PACK_TEST
    static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER;
    static bool started;
    if (!pack_built()) return;
    pthread_mutex_lock(&once);
    pthread_t t;
    if (!started && pthread_create(&t, NULL, watch_thread, NULL) == 0) started = true, pthread_detach(t);
    pthread_mutex_unlock(&once);
#endif
}
