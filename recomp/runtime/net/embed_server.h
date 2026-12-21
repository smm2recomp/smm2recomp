// The course server inside the app: core/crates/embed (Rust, a static library), linked when the build has it
// (`make EMBED_SERVER=1`, or automatically when its library is built: `make embed-server`). A device then needs no
// server of its own; with the upstream "tgrcode" the Endless Challenge and 100 Mario courses come from TGRCode's API
// (tgrcode.com/mm2, a third-party service reading Nintendo's Course World). Without the library both functions do
// nothing and return false: the mods use their server= setting.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Start it (once per process; later calls return the first result): its folder data_dir, upstream "tgrcode" or NULL,
// a local account named name. Fills url_out ("http://127.0.0.1:<port>") and token_out. Call after the game is
// loaded: the course key table is found in the game's own executable with the first download (never stored).
bool embed_server_start(const char *data_dir, const char *upstream, const char *name, char *url_out, size_t url_len,
                        char *token_out, size_t token_len);

// At boot (runtime/main.c: the game loaded, the mods not set up yet). RECOMP_EMBED_SERVER=tgrcode | local | off
// (default: off everywhere - until 2026-12-08 tgrcode on iOS / iPadOS; the SMM2 mod starts the server itself with the
// course source the player chose, courses= in smm2mods.ini). When it is on and no server is chosen
// (RECOMP_MOD_SERVER, or server= in smm2mods.ini), the server starts in <data>/server and the mods are pointed at it
// through their own settings (RECOMP_MOD_SERVER, RECOMP_MOD_TOKEN; RECOMP_MOD_100MARIO=1 unless set).
void embed_server_boot(void);

// ---- 0.7.20 course supply (the contract: recomp/docs/course-supply.md, "I4"). WP0 skeleton: embed_server_start2
// starts the server as embed_server_start does (a "tgrcode" feed or none; the pack and OCW feeds are WP2-4's),
// the pack and hub calls return false. Without the library all of them return false.

// The hub's feed state (GET /api/hub "feed_state"; the numbers are the Rust side's too: core/crates/embed)
enum { EMBED_FEED_NONE = 0, EMBED_FEED_OK = 1, EMBED_FEED_SLOW = 2, EMBED_FEED_DOWN = 3 };
// The course pack's state (GET /api/pack "state")
enum {
    EMBED_PACK_NONE = 0,         // no pack (course_pack=none)
    EMBED_PACK_PLANNED = 1,      // chosen, nothing fetched yet
    EMBED_PACK_DOWNLOADING = 2,
    EMBED_PACK_PAUSED = 3,       // cancelled, the app in the background, or no connection: goes on from where it was
    EMBED_PACK_READY = 4,        // have >= want
    EMBED_PACK_ERROR = 5,        // stopped: error says why (no space, Hugging Face refusing...)
    EMBED_PACK_MISSING = 6,      // pack.json there, its pieces gone (deleted from the Files app)
};

typedef struct {
    const char *dir;       // the server's folder ("server", relative to the data folder)
    const char *name;      // the local account's name
    const char *feed;      // games/smm2/mods/hybrid.h hy_feed: "tgrcode", "ocw:<base>", "" (none)
    const char *pack_dir;  // the course pack's folder ("coursepack"), NULL: no pack
    const char *pack_use;  // "fallback" (course_pack_use=, "When needed") or "never"
} EmbedServerConfig;
// As embed_server_start, with the 0.7.20 configuration. One server per process: a later call returns the first's.
bool embed_server_start2(const EmbedServerConfig *cfg, char *url_out, size_t url_len, char *token_out,
                         size_t token_len);

typedef struct {
    int32_t state;              // EMBED_PACK_*
    uint32_t have, want;        // courses held / chosen
    uint32_t played;            // pack courses dealt so far (pack_played)
    uint64_t bytes;             // on disk now
    uint64_t total_est;         // estimated on disk at want
    int32_t use;                // 0 fallback ("When needed"), 1 never
    char error[128];            // one plain sentence ("" none)
} EmbedPackStatus;
bool embed_pack_status(EmbedPackStatus *out);           // false: no hub, or no pack support in this build
bool embed_pack_configure(uint32_t courses, const char *use);  // the size chosen (0: none) and the use; saved by the hub
bool embed_pack_download(bool start);                   // start / resume (true) or pause (false)
bool embed_pack_delete(void);                           // the whole pack (courses in a run's queue stay)

typedef struct {
    int32_t feed_state;         // EMBED_FEED_*
    uint32_t service[4];        // held, unplayed courses ready per difficulty from the service (and the device's own)
    uint32_t pack[4];           // ... from the pack (counted, not imported)
    int32_t smm1_state;         // the SMM1 archive's EMBED_FEED_* (NONE: not used; smm1_courses=)
    uint32_t smm1[4];           // ... its converted courses held, unplayed, per difficulty
} EmbedHubStatus;
bool embed_hub_status(EmbedHubStatus *out);

#ifdef __cplusplus
}
#endif
