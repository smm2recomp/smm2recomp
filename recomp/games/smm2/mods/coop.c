// Co-op in Endless and 100 Mario: with this on and more than one player's controller connected (runtime/hle/input.c
// input_players), an Endless / 100 Mario course is played the way SMM2 plays Play Together's: every player in the
// course on their own controller, the rules SMM2's local multiplayer has (owner, 2026-10-21: lives are shared, one
// is lost only when every player is down, and anyone reaching the goal clears the course).
//
// What it takes (hooks.c, patches.py):
//   - the course's play mode ([*0x2a6bcd0 + 0xe0], stored by the player spawn 0x7100e581d0) is 0 for one player
//     (Endless, the title course, ...), 1 for local multiplayer (Play Together), 2 online. In an Endless course it is
//     made 1, with the set-up's player count ([*0x2a66fb8 + 0x40]) the number of players: SMM2 then spawns them all
//     and gives each their own controller.
//   - the controllers' poll (sead's Npad device, 0x7100263d90) reads Npads 0 .. [+0x28]; Endless leaves it at 1.
//   - Endless's miss request (endless.c start_course) comes for any player's miss: while a player still stands, no
//     life is lost.
//
// No freeze on a player's death (death_call below): a second switch.
//
// Two switches in the Mods tab (off by default), kept in smm2mods.ini; an environment variable wins over the ini:
//   RECOMP_COOP=0/1              coop=0/1
//   RECOMP_NO_DEATH_FREEZE=0/1   nofreeze=0/1
// RECOMP_COOP_TEST=<n> plays as if n players were connected (tests: LARECOMP_INPUT2 scripts player 2).
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"

typedef struct { const char *label, *desc; bool *value; bool def; } GameModToggle;  // (runtime/game_hooks.c)
void mod_ini_set(const char *key, const char *val);                                 // (settings.c)
int input_players(void);                                                            // runtime/hle/input.c

static bool g_on, g_shown, g_nofreeze, g_nofreeze_shown;
static int g_test = -1;
static void load_once(void) {
    const char *ini = getenv("RECOMP_MOD_INI") ? getenv("RECOMP_MOD_INI") : "smm2mods.ini";
    FILE *f = fopen(ini, "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "coop=", 5)) g_on = atoi(line + 5) != 0;
            else if (!strncmp(line, "nofreeze=", 9)) g_nofreeze = atoi(line + 9) != 0;
        fclose(f);
    }
    if (getenv("RECOMP_COOP")) g_on = atoi(getenv("RECOMP_COOP")) != 0;
    if (getenv("RECOMP_NO_DEATH_FREEZE")) g_nofreeze = atoi(getenv("RECOMP_NO_DEATH_FREEZE")) != 0;
    g_test = getenv("RECOMP_COOP_TEST") ? atoi(getenv("RECOMP_COOP_TEST")) : 0;
    if (g_test > 1) g_on = true;
    LOG("[mod] co-op in Endless / 100 Mario %s; no freeze on a player's death %s\n", g_on ? "on" : "off", g_nofreeze ? "on" : "off");
}
static bool coop_on(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, load_once);
    return g_on;
}

int coop_toggles(GameModToggle *out, int room) {  // (settings.c appends it to the Mods tab)
    static const GameModToggle t = {
        "Co-op in Endless and 100 Mario",
        "With a second controller connected, Endless Challenge and 100 Mario courses are played together, as in "
        "Play Together: each controller is a player (Mario, Luigi, Toad, Toadette). Lives are shared: one is lost "
        "only when every player is down, and anyone reaching the goal clears the course. From the next course.",
        &g_shown, false};
    static const GameModToggle nf = {
        "No freeze on player death",
        "With more than one player (Play Together, or co-op in Endless and 100 Mario), a player's death no longer "
        "stops the game for everyone: the others keep playing while that player's death plays, and they come back in a "
        "bubble as usual. The last player's death is as before. One player: no change.",
        &g_nofreeze_shown, false};
    if (room < 1) return 0;
    g_shown = coop_on();
    out[0] = t;
    if (room < 2) return 1;
    g_nofreeze_shown = g_nofreeze;
    out[1] = nf;
    return 2;
}
void coop_toggles_changed(void) {
    (void)coop_on();
    if (g_nofreeze_shown != g_nofreeze) {
        g_nofreeze = g_nofreeze_shown;
        mod_ini_set("nofreeze", g_nofreeze ? "1" : "0");
        LOG("[mod] no freeze on a player's death %s\n", g_nofreeze ? "on" : "off");
    }
    if (g_shown == g_on) return;
    g_on = g_shown;
    mod_ini_set("coop", g_on ? "1" : "0");
    LOG("[mod] co-op in Endless / 100 Mario %s\n", g_on ? "on" : "off");
}

// players for the next Endless course: 1 without co-op
int coop_players(void) {
    if (!coop_on()) return 1;
    int n = g_test > 1 ? g_test : input_players();
    return n < 1 ? 1 : n > 4 ? 4 : n;
}

// the course being played is an Endless one in co-op (hooks.c sets it at the course's play mode store)
static volatile bool g_course;
void coop_course(bool on) {
    if (on != g_course) LOG("[mod] co-op %s\n", on ? "course: local multiplayer" : "off for this course");
    g_course = on;
}
bool coop_in_course(void) { return g_course; }

// The course's players (the player manager *0x2c19290: four slots at +0x28): one is down when its state (+0x2424)
// is 3, in a bubble when bit 5 of +0x48c is set (as the course's own update checks them)
int coop_players_standing(void) {
    uint64_t pm = g64(MAIN_ADDR(0x2c19290));
    if (!pm) return 0;
    int n = 0;
    for (int i = 0; i < 4; i++) {
        uint64_t p = g64(pm + 0x28 + 8 * (uint64_t)i);
        if (!p) continue;
        uint32_t st = g32(p + 0x2424);
        bool bubble = (g8(p + 0x48c) >> 5) & 1;
        LOG("[mod] co-op: player %d state %u%s\n", i, st, bubble ? " (bubble)" : "");
        if (st != 3 && !bubble) n++;
    }
    return n;
}

// Start Over from the pause in a co-op course (bridge.c restart_exec): every player is taken down, as SMM2's restart
// takes down its one player, so the course restarts for all. One life goes, as with one player: each player's miss
// asks endless.c start_course, and the first ask of a Start Over posts the miss; the others take nothing, until the
// course is set up again (coop_restart_end, the bridge's retry).
static _Atomic int g_restart;  // 0 none, 1 a Start Over whose miss isn't posted yet, 2 posted
void coop_restart_begin(void) { g_restart = 1; }
int coop_restart_take(void) {  // 1: post this miss (the Start Over's), 2: take no life (its other players), 0: none
    int r = g_restart;
    if (r == 1) g_restart = 2;
    return r;
}
void coop_restart_end(void) {
    if (g_restart) LOG("[mod] co-op: Start Over done, the course is set up again\n");
    g_restart = 0;
}

// (test) RECOMP_COOP_TEST_DIE=<frame>:<slot>[,...]: in a co-op course, at those play frames (counted in the Endless
// play state's exec) the player in <slot> (0 = player 1) dies by the game's own death call (as an enemy's touch);
// player 1 jumps every 40 frames; every 5 frames for 900 frames after the first death the players' x, state and
// bubble, and the pause's world stop are logged (does the world freeze for a death while another player stands?)
void input_test_key(const char *name, bool down);  // runtime/hle/input.c
void coop_test_tick(Cpu *c) {
    static const char *spec;
    static bool read;
    static long frames, first;
    if (!read) read = true, spec = getenv("RECOMP_COOP_TEST_DIE");
    if (!spec || !*spec || !g_course) return;
    frames++;
    if (frames % 40 == 1) input_test_key("K", true);  // (player 1 jumps in place: its height moves while the world runs)
    if (frames % 40 == 11) input_test_key("K", false);
    uint64_t pm = g64(MAIN_ADDR(0x2c19290));
    if (!pm) return;
    char buf[128];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char *save = NULL, *t = strtok_r(buf, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        long f = 0, slot = 0;
        if (sscanf(t, "%ld:%ld", &f, &slot) != 2 || f != frames || slot < 0 || slot > 3) continue;
        uint64_t p = g64(pm + 0x28 + 8 * (uint64_t)slot), ev = p ? g64(p + 0x2438) : 0;
        if (!p) continue;
        uint64_t save8[8];
        memcpy(save8, c->x, sizeof save8);
        c->x[0] = p, c->x[1] = 0;
        guest_call(c, MAIN_ADDR(0x15a8270));
        uint64_t r = c->x[0];
        memcpy(c->x, save8, sizeof save8);
        LOG("[coop-test] frame %ld: player %ld dies (the death call: %llu; its event %#llx, vtable main+%#llx)\n", frames,
            slot + 1, (unsigned long long)r, (unsigned long long)ev, ev ? (unsigned long long)(g64(ev) - MAIN_ADDR(0)) : 0ull);
        if (!first) first = frames;
    }
    if (first && frames - first <= 900 && (frames - first) % 5 == 0) {
        uint64_t pf = g64(MAIN_ADDR(0x2a37ed8));
        char line[256];
        int n = snprintf(line, sizeof line, "[coop-test] +%ld:", frames - first);
        for (int i = 0; i < 2; i++) {
            uint64_t p = g64(pm + 0x28 + 8 * (uint64_t)i);
            if (p) {
                float x, y;
                uint32_t w = g32(p + 0x230), wy = g32(p + 0x234);
                memcpy(&x, &w, 4), memcpy(&y, &wy, 4);
                n += snprintf(line + n, sizeof line - n, " p%d x %.1f y %.1f state %u%s;", i + 1, x, y, g32(p + 0x2424),
                              (g8(p + 0x48c) >> 5) & 1 ? " bubble" : "");
            }
        }
        snprintf(line + n, sizeof line - n, " stop %#x\n", pf ? g32(pf + 0x330) : 0);
        LOG("%s", line);
    }
}

// No freeze on a player's death. SMM2's death call (0x71015a8270: the player, 1 for a restart) posts the player's
// death event (+0x2438, vtable main+0x2919ad0: enter 0x71012dca10 starts the 45-frame pose, exec 0x71012dc980 counts it
// down, then the fall) to the course's event queue (*0x2bd12d8 + 0x28). While an event runs there an object updates
// only if the event lets it (the object pre-update 0x71008d7c70 -> 0x71012cf260 -> the event's slot 10, 0x71012dd810:
// for the death event only the dying player), so with several players on one screen everyone else stood for the
// pose [obs 2026-12-27: player 1 held mid-jump 45 frames when player 2 died]. On split screen (the camera holder
// *0x2c55080 + 0x7d) the same call posts it to that player's own queue (+0x30, by the player's index +0x288), which
// the pre-update asks the same way [obs v3.0.3 0x71015a8270, 0x71012cf770].
// With the switch on, a death while another player is still in play (local multiplayer, play mode 1) goes to the
// player's own queue (the split-screen way: in the course's queue, letting objects move still left the other players'
// buttons ignored until the fall ended), and the death event lets every object move while another player plays.
// The last player's death (nobody else in play), a restart's (Start Over) and one player's go as before.
#define DEATH_EVENT_VT MAIN_ADDR(0x2919ad0)
#define DEATH_LETS_MOVE MAIN_ADDR(0x12dd810)  // (event, object) -> 1: the object moves during the event
#define PLAY_MODE MAIN_ADDR(0x2a6bcd0)        // (+0xe0: 0 one player, 1 local multiplayer, 2 online)
static int others_playing(uint64_t p);
static void death_lets_move(Cpu *c) {
    uint64_t ev = c->x[0];
    guest_call_orig(c, DEATH_LETS_MOVE);
    if (!(c->x[0] & 1) && ev && g64(ev) == DEATH_EVENT_VT && others_playing(g64(ev + 0x48))) c->x[0] = 1;
}
// the other players in play (neither down nor in a bubble) besides p, in local multiplayer with the switch on
static int others_playing(uint64_t p) {
    uint64_t pm = g64(MAIN_ADDR(0x2c19290)), mode = g64(PLAY_MODE);
    if (!g_nofreeze || !p || !pm || !mode || g32(mode + 0xe0) != 1) return 0;
    int n = 0;
    for (int i = 0; i < 4; i++) {
        uint64_t q = g64(pm + 0x28 + 8 * (uint64_t)i);
        if (q && q != p && g32(q + 0x2424) != 3 && !((g8(q + 0x48c) >> 5) & 1)) n++;
    }
    return n;
}
#define DEATH_CALL MAIN_ADDR(0x15a8270)  // (player, 1 for a restart) -> posted
#define CAMERAS MAIN_ADDR(0x2c55080)     // (+0x7d split screen)
static void death_call(Cpu *c) {
    uint64_t p = c->x[0], cams = g64(CAMERAS);
    int others = !(c->x[1] & 1) && cams && !g8(cams + 0x7d) && p && g64(p + 0x2438) ? others_playing(p) : 0;
    if (!others) { guest_call_orig(c, DEATH_CALL); return; }
    s8(cams + 0x7d, 1);
    guest_call_orig(c, DEATH_CALL);
    s8(cams + 0x7d, 0);
    LOG("[mod] no freeze: player %u's death in their own queue, %d other player(s) playing on\n", (unsigned)g8(p + 0x288) + 1, others);
}
void coop_register(void) {
    hle_override(DEATH_CALL, death_call, "mod: a player's death (in their own queue while another plays)");
    (void)coop_on();
    hle_override(DEATH_LETS_MOVE, death_lets_move, "mod: a player's death lets the others move (no freeze while another plays)");
}
