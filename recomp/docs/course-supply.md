# Course supply for Challenge Modes (0.7.20): the contract

TGRCode's archive (tgrcode.com/mm2) answered HTTP 502 for days (#131). It was where the mod's 100 Mario Challenge,
and by default Course World and the Endless Challenge, got their courses. Since the first-start Online service page,
players choose Nextendo Network, OpenCourse World (OCW) or their own server, and with the first two the mod answered
nothing: SMM1's 100 Mario Challenge was gone for them. This document fixes what 0.7.20 changes so that several work
packages can be built at the same time without drifting: who answers what per service, the interfaces (I1-I4), the
built-in server's new routes, the on-device course pack, ids, states, and who owns which file and function.

Sources: the design and its review (`fix/courses/FINAL_DESIGN.md`, `CRITIQUE.md`), the owner's decisions of
2026-12-08 (`OWNER_DECISIONS.md`, which win where they differ), the research reports (`research-*.md`), and requests
to Hugging Face's dataset viewer made on 2026-12-08 for this document (below, "Hugging Face facts").

WP0 (this change) adds the interfaces as compiling stubs. Nothing behaves differently yet: every new function answers
as before 0.7.20, the new routes answer 501, and the new unit tests are marked "todo" (C) or `#[ignore]` (Rust)
until their work package makes them pass (section "Work packages").

## What the player gets

1. The player picks a service on the first-start page. **OpenCourse World is the recommended, pre-selected choice**
   (about 70,000 courses against Nextendo's about 1,600); Nextendo stays offered, and so does the player's own server.
2. With every service, Challenge Modes has **both** SMM2's own Endless Challenge and SMM1's 100 Mario Challenge.
3. 100 Mario never waits on the network for a skip or a clear: the built-in server (the "hub") deals only courses it
   holds on the device, and keeps a stock ahead.
4. An **optional** offline course pack, built on the device from Hugging Face's public copy of TheGreatRambler's
   `mm2_level` dataset. Default: none. Sizes by number of courses, with the approximate MB; 10,000 suggested.

## Architecture per service

The game's own requests to the service are never redirected. Login, Network Play, Course World and SMM2's Endless
Challenge stay the service's exactly as today. The new **split mode** (`HyMode.part`) makes the mod answer only the
100 Mario part of Challenge Modes; that run is kept by the hub under SMM1's rules, on the device.

| Choice (settings) | Course World, Network Play | SMM2's Endless | 100 Mario run | 100 Mario's courses, in order |
|---|---|---|---|---|
| **OpenCourse World** (`backend=ocw`) | OCW | OCW (native; its reserve and file preload as today, plus GetObject answered from the preload cache, WP6a) | **split**: mod -> hub, kept on the device | the hub's OCW feed (public `/api/latest/courses` + `/level_data`, no login), files harvested from native play, then the pack (tiers below) |
| **Nextendo** (`backend=nextendo`, `course_world=backend` or unset with `courses=` unset) | Nextendo | Nextendo (native, unchanged) | **split** | courses **harvested** from the player's own native play (every native GetObject file and native list result goes to the hub), then the pack. **No request of our own to Nextendo** in 0.7.20 |
| **Own server** (`backend=ours`, `courses=server`) | mod -> the player's server | mod -> the player's server | mod -> the player's server | that server (unchanged; no hub, no pack) |
| **None chosen** (`backend=ours`, `courses=local`) | mod -> hub | mod -> hub | mod -> hub | held courses, then the pack |
| **Hybrid** (`nextendo` + `course_world=mod`, or `courses=` set) | Network Play Nextendo's, Course World the mod's | mod | mod | its `courses=` as today; with `tgrcode` or `local` the pack after it |
| **TGRCode** (`courses=tgrcode`, hidden) | mod -> hub | mod -> hub | mod -> hub | `Chain(tgrcode, pack)` |
| `challenge=service` (escape hatch, any service) | service | service | **none** (as before 0.7.20) | - |

Players with `ruleset=smm2` (100 Mario turned off on the Mods tab) keep it off: split mode then answers nothing,
because the 100 Mario part is never entered (`mod_hundred_offered` needs `ruleset=hundred`).

Runs and bests of 100 Mario on Nextendo and OCW stay on the device (OWNER_DECISIONS 4): the hub's `endless.json` /
`social.json`, as today for our server. Nothing of a 100 Mario run reaches the service.

A change of service while the app runs moves 100 Mario's source at the next start (one hub per process, its feed
fixed at its start), with a short notice (WP7).

## I1: split routing (C, `games/smm2/mods/hybrid.h`)

```c
typedef struct { bool world, login, hybrid, part; } HyMode;
HyMode hy_mode_split(int backend, bool hundred, const char *course_world, bool courses_set, bool challenge_service);
typedef enum { HY_RUN, HY_COURSE, HY_WORLD } HyKind;
bool hy_mod_answers(HyMode m, HyKind kind, bool hundred_part, bool mod_course);
const char *hy_feed(int backend, HyMode m, const char *courses, const char *ocw_base, char *out, size_t cap);
```

`hy_mode` stays as it is (its table is unchanged); `hy_mode_split` adds `part`:

| backend | course_world / courses= | challenge=service | result |
|---|---|---|---|
| ours (0) | any | any | as `hy_mode` (`part` never) |
| local-nex (1) | `course_world=backend` | no | part (the leak test's setup) |
| local-nex (1) | `mod` | - | hybrid as today |
| nextendo (2) | `backend`, or unset with `courses=` unset (whatever `hundred=` says) | no | part |
| nextendo (2) | `mod`, or `courses=` set without `course_world=backend` | - | hybrid as today |
| ocw (3) | anything | no | part |
| nextendo / ocw / local-nex | as above | yes | none (all the service's, no 100 Mario) |

`hy_mod_answers`: `world` -> true (unchanged). `part` -> `HY_RUN`: `hundred_part`; `HY_COURSE`: `hundred_part &&
mod_course`; `HY_WORLD`: false. Neither -> false. Callers: `hundred_part = mod_hundred_rules()`, `mod_course =
endless_has_course(id)`. Requiring both for a course request keeps a hub course id that SMM2's native Endless happens
to share with the service.

`hy_feed` (the hub's feed, given to `embed_server_start2`):

| settings | feed |
|---|---|
| ours / hybrid, `courses=tgrcode` | `"tgrcode"` |
| ours / hybrid, `courses=local` | `""` (no feed: held courses and the pack) |
| ours / hybrid, `courses=server` | NULL: no hub |
| nextendo, part | `"nextendo"` (push only) |
| ocw, part | `"ocw:https://<domain>"`, or `"ocw:https://<domain>@<ip>"` when ocw-config.json has an `"ip"`; `""` when no domain is known. Never a token |
| local-nex, part | `""` |
| `challenge=service` | NULL |

`settings.c` (WP1) adds `mod_challenge()` (0 none, 1 the mod's whole path, 2 split) and `mod_endless_ours_now()`
(the SMM2 Endless entry fallback; always false in 0.7.20). Both are declared in `mod.h`, stubbed in `supply.c`.

### The leak list: during a 100 Mario run in split mode

Every wrapper the mod overrides, and who answers it while the player is in the 100 Mario part (`hundred_part`):

| Request (wrapper, main+) | NEX method | Kind | Answered by | Notes |
|---|---|---|---|---|
| GetEndlessModeStatus 0x14ec2d0 | 108 | RUN | **both**: the game's own first (SMM2's runs, `slots[0]`), then the hub (`slots[1]`) | a native error is ignored; the ZL/ZR switch (#67) shows both. Read only on the service (OCW creates its rows lazily: harmless) |
| GetEndlessModePlayInfo 0x14ed750 | 115 | RUN | **both**, as status (`hist[d][0]` native, `hist[d][1]` hub) | read only |
| InitEndlessMode 0x14ece20 | 109 | RUN | hub | **never** to the service: an Init resets the player's real run there |
| StartEndlessModeCourse 0x14ecf30 | 110 | RUN | hub | never to the service (OCW: a start of the same id costs a life) |
| Dominate (clear) 0x14ed120 | 111 | RUN | hub | never: it writes the service's leaderboard |
| Pass (skip) 0x14ed5e0 | 112 | RUN | hub | never |
| Suspend / Finish 0x14ed360 / 0x14ed4a0 | 113 / 114 | RUN | hub | never |
| GetEndlessModeRank 0x14eddc0 | 116 | RUN | hub (`hundred_<d>` board) | never |
| Search type 0xE 0x14d8550 | 79 | RUN | hub (`/next`) | **no native search** in 0.7.20 (no extra Nextendo or OCW requests) |
| GetObject 0x14de010 | 25 + HTTP | COURSE | hub (`/api/courses/<code>/data`) | every dealt course is held |
| GetCourses 0x14dbae0 | 70 | COURSE | hub | |
| course list info 0x14ec0d0, id check 0x14f17a0, comments 0x14e8ec0 | - | COURSE | mod (empty, as today) | |
| ReportFromBugDetection 0x14f2910 | 142 | COURSE | hub (`result: broken`) | |
| CanPostRatingAndComment 0x14ebc60, PostRatingInfo 0x14e6b90, PostPlayResult 0x14e30e0 | - | COURSE | mod / hub | never to the service for a hub course |
| GetApplicationConfig 0x14ce2f0 | - | WORLD | service, **unmerged** | `hybrid` is false in split mode, so no merge: Endless is on in the service's own config |
| GetUsers (own) 0x14d5cd0 | - | WORLD | service, **unmerged** | 100 Mario bests are never written into the service's record (they show on SMM1's screens, from the hub) |
| login, SyncUserProfile, notifications, events | - | WORLD | service | |
| every Course World list, maker page, upload, Super World | - | WORLD | service | |

In the SMM2 Endless part every RUN request is the service's, as today, and a COURSE request is the service's unless
the course is one the hub dealt in the 100 Mario part.

**Own-course exclusion:** the hub excludes the player's own courses by the local account's maker id (today) and, in
split mode, by the service's player id: `online.c` passes the id the service's own record gives the player
(`mod_set_backend_pid`, now also in split mode) to `supply_note_service_pid`, which sends `PUT /api/hub/me`. It is a
secret: never logged; kept in the hub's memory only.

**Harvest** (no request of its own): in split mode on Nextendo and OCW (`sr_harvest`), every native GetObject's file
goes to the hub (`PUT /api/remote/<source>/<data_id>/data`, on a host thread, after the game has its file), and every
native list (`capture_list`, Course World lists) goes to it as candidates (`POST /api/endless/candidates`).

**Tests:** `tools/test_hybrid.c` (`split_table`, `mod_answers`, `feeds`); the Mac leak run (WP1 acceptance):
`local-nex` + `course_world=backend` against `tools/nex_test_server`, extended to log every method: during a 100
Mario run it sees no 109-116, no 79, no 70, no 142, no rating or play result for a hub course; only 108 / 115 reads.

## Ids and codes

| Range (data id) | Whose |
|---|---|
| 0x100001 up to below 3,000,000 (`OWN_ID_MAX`) | the player's own uploads (`Store::next_id`) |
| 3,000,004 - about 40,000,000 | Nintendo's: TGRCode's, the pack's (the dataset ends at 35,899,543) |
| 1,000,000,000 and up | OCW's uploads (1,000,073,490 seen) |
| 0xC000_0000 and up (`ALIAS_BASE`) | aliases: a course whose own id can't be used |
| unknown | Nextendo's (its codes are not Nintendo-format codes) |

Rules (WP2, `hub.rs` `game_id`, `lib.rs` `Store`):
- Every held course has `Meta.source` (`local`, `tgrcode`, `archive`, `ocw`, `nextendo`), `Meta.src_id` (the source's
  own data id), `Meta.game_id` (the id the game is given) and `Meta.display_code` (the code shown: Nextendo's own code
  string; otherwise the code).
- The store's key stays the code, and the code is always `smm2_data_id_to_code(game_id)`: the mod's
  `code_to_data_id(code)` gives `game_id` back with no table.
- `game_id = src_id`, except: a Nextendo id in the own range, or an id whose code another (source, id) already
  holds -> the next alias (`index.json` `next_alias`, from `ALIAS_BASE`). Nothing is refused for a collision.
- `next_id` counts only `source = local` courses below `OWN_ID_MAX`; another source's courses never move it.
- `index.json` without the new fields still loads (`source` from `upstream`: `tgrcode` or `local`).

## I2: the hub's HTTP routes (built-in server, loopback, the local account's token)

All need `Authorization: Bearer <token>` (401 without). WP0: 501 `{"error": "not implemented yet"}`.

**`GET /api/hub`** -> 200
```json
{"feed": "ocw", "feed_state": "ok", "since": 1765170000,
 "stock": {"easy": {"service": 37, "pack": 1430}, "normal": {...}, "expert": {...}, "super_expert": {...}},
 "pack": { ...as GET /api/pack... }}
```
`feed`: `none|tgrcode|ocw|nextendo`; `feed_state`: `none|ok|slow|down|push`; `stock`: held, unplayed courses of the
100 Mario bands per difficulty (`service`: every source but the pack; `pack`: pack courses not dealt yet).

**`POST /api/hub/warm?d=<easy|normal|expert|super_expert>&ruleset=<hundred|smm2>`** -> 202 `{"held_ahead": 10}`.
Challenge Modes opened: queues `Job::Short(d)` below the low-water mark and makes the run's first batch (if a run is
active) held, so the first course is instant.

**`PUT /api/hub/me`** body `{"service": "nextendo"|"ocw", "pid": "<decimal>"}` -> 204. Kept in memory.

**`POST /api/endless/candidates`** body
```json
{"source": "nextendo", "courses": [{"data_id": 123456, "code": "<the service's code string>", "name": "...",
  "maker": "...", "maker_pid": "<decimal>", "style": 0, "theme": 2, "class": -1, "searched_d": -1,
  "plays": 40, "clears": 10, "attempts": 120, "likes": 3, "boos": 1, "uploaded": 1765000000}]}
```
-> 200 `{"accepted": 9, "known": 1, "refused": [{"data_id": 5, "why": "..."}]}`. `style` 0-4 (M1, M3, MW, WU, 3W);
`class` Nintendo's 0-3 or -1; `searched_d` the difficulty searched for or -1 (a band hint where the service has no
ratings). A candidate is listed, not held: it is dealt only once its file is held.

**`PUT /api/remote/<source>/<data_id>/data`** body: the game's file (0x5C000, decrypted with the key table found in
the game, as TGRCode's) or the plain body (0x5BFC0) -> 200 `{"code": "...", "game_id": 123456, "known": false}`;
422 not a course / can't decrypt; 400 an unknown source; 413 too large. Stored compressed in `server/cache/`; its
metadata from the candidate with that (source, data_id), else from the body (unrated).

**`GET /api/endless/<d>/wants?ruleset=&source=`** -> 200 `{"search": 0, "files": [], "held_ahead": n}`. Reserved
for the Nextendo in-flow requests (WP5, not in 0.7.20): always nothing to do.

**`/api/endless/<d>/start`, `/next`** (existing): no new parameters (the feed and the pack's use are the hub's
configuration). Each course object gains `"source"`, `"display_code"`, `"game_id"` and `"held": true`.

**`GET /api/pack`** -> 200
```json
{"state": "downloading", "have": 4200, "want": 10000, "played": 312, "bytes": 12180000, "total_est": 29000000,
 "use": "fallback", "error": "", "license": "CC BY-NC-SA 4.0", "attribution": "..."}
```
`state`: `none|planned|downloading|paused|ready|error|missing`.

**`POST /api/pack`** body `{"courses": 10000, "use": "fallback"|"never"}` -> 202 (the status). Saves both; a larger
size starts or continues the download, a smaller one deletes pieces from the plan's end, 0 deletes the pack.
**`POST /api/pack/cancel`**, **`/api/pack/resume`** -> 202 (the status). **`DELETE /api/pack`** -> 200
`{"removed": 9800, "kept": 12}` (cached copies of pack courses in a run's queue stay, CRITIQUE B11).

### The hub's store (WP2)

- Own uploads stay `courses/<code>.bin`, plain and uncompressed (a downgrade still reads them, CRITIQUE B9).
- Every other source's course is `cache/<code>.z` (deflate of the plain body). Existing upstream `.bin` files are
  read as before and moved to `cache/` compressed the first time they are read.
- Cap: `CACHE_CAP` = 3,000 courses each for `nextendo`, `ocw` and `archive`, least recently used out first; never one
  in any run's queue, never the player's own, never `tgrcode` (they can't be fetched again).
- iOS backup exclusion: `server/cache/` and `coursepack/` only (never `server/`: bests, own courses, the token).

### Tier order (OWNER_DECISIONS 3; `mmk_modes::supply::tier`)

Lower is dealt first; within a tier the existing pick rules apply (recent / cleared avoidance, castle end):

| | Easy, Normal while the feed is ok or push | Expert, Super Expert; or any difficulty while the feed is slow, down or none |
|---|---|---|
| 0 | service, in the band | service, in the band |
| 1 | service, widened | **pack, in the band** |
| 2 | pack, in the band | service, widened |
| 3 | pack, widened | pack, widened |
| 4 | unrated (any source) | unrated |

"Service" is every source but the pack (the device's own courses too). `course_pack_use=never`: no pack course is
dealt. The pack's courses are counted, not imported: one is imported into `cache/` only when it is about to be dealt.

### Stock and feed states (`mmk_modes::supply`)

- Low water: 20 held, unplayed courses per difficulty (12 for Super Expert). Below it, a deal queues `Job::Short(d)`.
  Kept across restarts (it is the store).
- Feed state of a pull source: **slow** after 2 slow answers in a row (a listing over 8 s, a course file over 20 s:
  OCW's healthy files took 5-6.3 s, #61) or busy (429); back to **ok** after 3 in time. **down** after 3 failures in a
  row (no connection, timeout, 5xx) or failures only for 120 s; nothing asked for 300 s, then one probe. **push** for
  Nextendo (never slow or down), **none** with no feed.
- The C side shows it (CHALLENGE COURSES row) and the notices (at most one every 5 minutes): "OpenCourse World isn't
  answering, so 100 Mario plays courses from your course pack."

## I3: the course pack (on the device, from Hugging Face)

No pack is hosted by the project (OWNER_DECISIONS 1). The hub (Rust, `core/crates/server/src/pack.rs`) builds it on
the player's device from Hugging Face's dataset viewer, with no token.

### Hugging Face facts (measured 2026-12-08, about 3 MB of requests)

| What | Found |
|---|---|
| Endpoints | `https://datasets-server.huggingface.co/{is-valid,splits,size,rows,filter,parquet}`; `mm2_level`: config `default`, split `train`; viewer, search and filter all enabled; `x-revision: c53dad48e14e0df066905a4e4bd5893b9e790e49` |
| `/rows` | the **whole** dataset (`num_rows_total` 26,609,725, `partial: false`), any offset (row 20,000,000 and the last row answered in 1.1-1.7 s); no filter |
| `/filter` | **partial**: only the first 1,221,876 rows are indexed (data ids 3,000,004 - about 4,588,000, uploads 2019-06-27 to 07-06; the docs: "only uses the first 5GB" of a dataset). Its `num_rows_total` counts matches in that part |
| `length` | at most 100 (101 -> HTTP 422 "must not be greater than 100") |
| `where` syntax | columns in double quotes, strings in single quotes; `=`, `<>`, `!=`, `<`, `<=`, `>`, `>=`, `AND`, `OR`, `NOT`, parentheses, `LIKE` work; **`IN (...)` and column-to-column comparisons are refused** (422) |
| `orderby` | `"likes" DESC` works (`likes DESC` without quotes: 422); otherwise rows come in row order |
| Times | 0.5-1.6 s for a query seen before; a new query shape 4-22 s (cold); responses `cache-control: max-age=120` |
| Rate limits | none sent by the viewer (no `RateLimit` headers); none documented for it. The Hub's documented anonymous limits (per IP, 5-minute window): 500 API calls, 3,000 resolver calls, 100 pages; 429 with `RateLimit` / `RateLimit-Policy` headers |
| Terms | no clause on automated downloads found (research-hf-archive.md 6); the data is CC BY-NC-SA 4.0 |
| Row size | one `/filter` row with `level_data` (base64 zlib) and every column: 4,350 bytes on the wire (100 rows: 435 KB); `level_data` base64 mean 3,443 chars (about 2.58 KB of zlib) |
| TLS | `datasets-server.huggingface.co` chains to Amazon Root CA 1: in Rust's webpki roots, **not** in `runtime/net/roots.c` (so the download is the hub's, in Rust, never `http.c`) |
| Makers | `TheGreatRambler/mm2_user` (1.23 GB) is indexed whole (`partial: false`); `"pid"='a' OR "pid"='b' ...` returns `name`, `data_id` (the maker code), about 1.35 KB a row |
| `clear_rate` | a percentage 0-100 (README says 0-1); `level_data` is zlib |

Quality courses per clear-rate band in the indexed part (`"attempts">=20 AND "plays">=20` plus the band):

| Band (clear rate %) | Courses |
|---|---|
| 66-100 | 94,145 |
| 34-66 | 229,074 |
| 26-34 | 87,251 |
| 12-26 | 202,305 |
| 5-12 | 174,254 |
| 3-5 | 60,419 |
| 0-3 | 141,247 (castles: 27,904) |

So the indexed part alone holds about 990,000 rated courses: enough for the largest size offered (50,000) in every
band, before the client-side checks drop some.

### The fetch plan

1. **Totals:** one `/filter` request per band (and per band's castle query), `length=1`, read `num_rows_total`.
2. **Plan** (`pack::plan`): want / 7 courses per band, as pages of 100 at offsets from a seeded permutation of the
   band's pages (the seed chosen once per device, so players get different courses and a restart the same plan),
   plus one castle page (`AND "theme"=2`) per 1,000 courses of a band. A bigger size appends pages; a smaller one
   drops pages from the end.
3. **Pages:** `GET /filter?dataset=TheGreatRambler/mm2_level&config=default&split=train&where=<QUALITY AND band
   [AND castle]>&offset=<n>&length=100`. Each row is checked (`pack::keep`): likes >= boos, no tag 5 (Auto), 9
   (Music) or 10 (Art), the word list on name and description, `level_data` inflates to exactly 0x5BFC0 bytes and
   parses (`Course::parse`). Duplicates (by data id) are dropped.
4. **Makers:** the kept rows' `uploader_pid`s, up to 40 per request, OR'd on `mm2_user`; name and maker code
   (`smm2_data_id_to_code(data_id, true)`). If that fails 3 times the piece is written with no maker names.
5. **Piece:** written as `pieces/pNNNN.mmkp.part`, flushed, renamed; then `pack.json` marks the page done.
6. **Pacing:** one request at a time, at least 3 s from start to start; timeout 60 s; 429: the `Retry-After` or the
   `RateLimit` `t=` value, else 30 s doubling to 5 minutes; 5xx or no connection: 10 / 30 / 60 s, then the download
   pauses (state `paused`, an error sentence) and goes on later. User-Agent `SMM2Recomp (course pack; +https://github.com/smm2recomp/smm2recomp)`.
   No token.
7. **Resume:** on open, stray `.part` files are deleted; pages not done are fetched; nothing done is fetched again.
8. **Fallback:** if `/filter` refuses three pages in a row (5xx or 422), the plan switches to `/rows` at seeded
   offsets over the whole dataset (all filtering client-side; about 2.5 times the traffic). Parquet range reads
   (needs a parquet reader on the device) are **not** in 0.7.20.

Estimates (to be replaced by measured numbers in the UI as soon as a pack has some): about 5.1 KB on disk per
course (WP3 measured 5,095 bytes; the first plan's 2.9 KB was low), so 10,000 courses about 51 MB on disk, about 50 MB downloaded (rows dropped by
`keep`, maker lookups), about 120 requests, 8-15 minutes.

### The store format (`coursepack/`, in the data folder)

- `pack.json`: `{"format": 1, "dataset": "TheGreatRambler/mm2_level", "revision": "c53dad48...", "license",
  "attribution", "seed", "want", "use", "totals": [8 numbers], "pages": [{"band", "castle", "offset", "done", "piece",
  "seen", "kept"}]}`. Written again (`.part` + rename) after each piece.
- `pieces/pNNNN.mmkp` (little-endian): `"MMKP"`, u32 version 1, u32 count, u32 index length; the index (UTF-8 JSON
  array, one record per course in TGRCode's shape so `meta_of` reads it: `course_id` (9 characters), `data_id`,
  `name`, `description`, `uploader{name, code}`, `game_style` 0-4, `theme`, `uploaded`, `plays`, `clears`,
  `attempts`, `likes`, `boos`, `difficulty` (Nintendo's class), `tags`, and `off`, `len`, `crc` (CRC-32 of the plain
  body)); then the courses, each the dataset's zlib stream as it is. A damaged piece is refused whole.
- `played.u32`: the data ids of pack courses dealt so far, appended (little-endian u32). At 80 % played the pack's row
  offers a bigger size.
- Deleted from the Files app (iOS): `pack.json` without its pieces -> state `missing` ("Not there any more").

Attribution (CC BY-NC-SA 4.0), `pack::ATTRIBUTION`: in ABOUT THESE COURSES, the size row's description on the
first-start page, the third-party notices, the README, one log line when a pack course is first served, and 100
Mario's ending credits (real makers).

## I4: C structs, functions and ini keys

`runtime/net/embed_server.h` (Rust side: `core/crates/embed/src/lib.rs`, `#[repr(C)]` mirrors):

```c
enum { EMBED_FEED_NONE, EMBED_FEED_OK, EMBED_FEED_SLOW, EMBED_FEED_DOWN, EMBED_FEED_PUSH };
enum { EMBED_PACK_NONE, EMBED_PACK_PLANNED, EMBED_PACK_DOWNLOADING, EMBED_PACK_PAUSED, EMBED_PACK_READY,
       EMBED_PACK_ERROR, EMBED_PACK_MISSING };
typedef struct { const char *dir, *name, *feed, *pack_dir, *pack_use; } EmbedServerConfig;
bool embed_server_start2(const EmbedServerConfig *cfg, char *url_out, size_t url_len, char *token_out, size_t token_len);
typedef struct { int32_t state; uint32_t have, want, played; uint64_t bytes, total_est; int32_t use; char error[128]; } EmbedPackStatus;
bool embed_pack_status(EmbedPackStatus *out);
bool embed_pack_configure(uint32_t courses, const char *use);
bool embed_pack_download(bool start);
bool embed_pack_delete(void);
typedef struct { int32_t feed_state; uint32_t service[4], pack[4]; } EmbedHubStatus;
bool embed_hub_status(EmbedHubStatus *out);
```
Rust: `mmk_embed_start2(const MmkEmbedConfig *, char *token_out, size_t cap) -> u16` (`MmkEmbedConfig` adds the game
image), `mmk_pack_status`, `mmk_pack_configure`, `mmk_pack_download`, `mmk_pack_delete`, `mmk_hub_status`. One
server per process: `mmk_embed_start` and `mmk_embed_start2` share it. Without the library (Android today) every
call returns false.

`runtime/game_rows.h`: `GameCoursePack` (state, have / want / played, bytes / total, percent, the SIZE ring's names,
the chosen and suggested size, use, the row texts, credit, free bytes, delete armed) with `game_course_pack()`,
`game_course_pack_set(size, use)`, `game_course_pack_download(bool)`, `game_course_pack_delete()`; weak defaults in
`runtime/game_hooks.c` (no rows); the SMM2 side in `games/smm2/mods/course_pack.c`.

`runtime/platform.h`: `uint64_t plat_free_bytes(const char *path)` (statvfs / GetDiskFreeSpaceExA; iOS: the
important-usage capacity, WP7) and `bool plat_exclude_from_backup(const char *path)` (iOS:
NSURLIsExcludedFromBackupKey, WP7; elsewhere true).

`games/smm2/mods/supply_rules.h` (pure, tested): the size table (0, 1,000, 5,000, 10,000, 25,000, 50,000; 10,000
suggested), `course_pack=` parsing and writing, the ring's names with MB, `course_pack_use=`, the status and
CHALLENGE COURSES texts, the space check (the rest of the pack plus 50 MB), the 5-minute notice pace, `sr_harvest`.

`games/smm2/mods/mod.h`: `mod_challenge()`, `mod_endless_ours_now()`, `supply_harvest_file()`,
`supply_harvest_list()`, `supply_note_service_pid()` (in `supply.c`).

| ini key (smm2mods.ini) | env | Values | Default |
|---|---|---|---|
| `course_pack=` | `RECOMP_MOD_COURSE_PACK` | `none` or a number of courses | `none` |
| `course_pack_use=` | - | `fallback` ("When needed"), `never` | `fallback` |
| `challenge=` | `RECOMP_MOD_CHALLENGE` | `service`: Challenge Modes all the service's (no split, no 100 Mario) | unset |
| `ocw_cache=` | - | `0`: OCW's GetObject is not answered from the preload cache (kill switch) | `1` |
| `split_notice=` | - | `shown` once "Challenge Modes now has SMM1's 100 Mario Challenge too." was shown | unset |

### Migration (WP7)

Nothing in smm2mods.ini is rewritten; behaviour follows from `hy_mode_split` and `hy_feed` at load.

| Settings | After |
|---|---|
| `backend=nextendo`, `course_world=backend` | split; 100 Mario appears (one notice) |
| `backend=ocw` | split, feed `ocw:<domain>` |
| `courses=tgrcode` | `Chain(tgrcode, pack)` |
| `courses=local` | the pack added after held courses |
| `courses=server` | unchanged |
| hybrid | unchanged, the pack after `tgrcode` / `local` |
| `ruleset=smm2` | 100 Mario stays off |
| existing `hundred_runs` | kept |

The first-start page offers OpenCourse World first, marked recommended and pre-selected; its line: "SMM1's 100 Mario
Challenge plays OpenCourse World's courses too; its runs stay on this device." Nextendo's: "...and SMM1's 100 Mario
Challenge with courses from your own play and the course pack, kept on this device." Then the section
`OFFLINE COURSES (OPTIONAL)` with `COURSE PACK ◀ None ▶`.

## Not in this release

- Nextendo in-flow searches and downloads with the player's account (design WP5 1-2; `/wants` stays empty), and
  Detailed Search as a source.
- Nextendo SMM2 Endless preload (design WP6b), and the spike that would decide it (WP-S).
- Android's built-in server (design WP-A): no 100 Mario on Nextendo / OCW on Android in 0.7.20.
- The SMM2 Endless entry fallback to the hub (`mod_endless_ours_now` stays false), and the OCW login fallback.
- A project-hosted pack, the pack builder tool (design WP8), parquet reads on the device, "Always" use of the pack.
- Course pictures from the pack (Endless and 100 Mario don't use them).

These go into PROGRESS / DECISIONS as next.

## Work packages (the next phase)

Five agents can run at once: WP1, WP2, WP3, WP4, WP7 (WP6a with any). Each owns the files or functions below; a
function listed for one WP is edited by no other. Interfaces between them are I1-I4 above; when one needs a change,
it is changed here first.

### WP1: split routing (C mod)

- **Owns:** `hybrid.c` (`hy_mode_split`, `hy_mod_answers`, `hy_feed`); `supply.c` (all); `supply_rules.c`
  `sr_harvest`; `endless.c` (the `WRAPPER` macro, `get_status`, `get_play_info`, `search_courses`, `get_course_file`'s
  harvest call, `capture_list`'s harvest call, `endless_has_course`, `mod_set_backend_pid`); `world.c` (`can_rate`,
  `post_rating`, `post_play_result`: the `hy_mod_answers` check); `online.c` (the merges' `mod_hybrid()` checks,
  `get_my_user`, the pid hand-over); `settings.c` (`mode()`, `mod_hundred`, `mod_hybrid`, `mod_answers_login`,
  `mod_hundred_offered`, `start_builtin_server`: `embed_server_start2` with `hy_feed`; the `challenge=` key in
  `set()` / `mod_settings_load`); `bridge.c` / `relabel.c` / `romfs_overlay.c:515` (what turns on with
  `mod_challenge() != 0`); `tools/nex_test_server` (log every method; 79, 108-116, 25 + an HTTP file route).
- **Consumes:** I1, I2 (`/api/hub/me`, candidates, remote PUT). **Provides:** split mode to everyone.
- **Tests:** `make test-hybrid` with `--todo` cases passing (then un-marked); `test_supply_rules harvest`.
- **Accept:** Mac leak run (above) with a screenshot of both modes after ZL/ZR; with `backend=ours` everything as
  before (existing tests, a 100 Mario run against the built-in server).

### WP2: hub pool (Rust server + embed)

- **Owns:** `mmk_modes::supply` (all); `server/src/hub.rs` (all but the pack routes' bodies); `server/src/lib.rs`
  (`Meta` fields, `from_json` / `to_json`, `Store::open`, `next_id`, `import`, the `.z` cache, the cap, `data`);
  `server/src/endless.rs` (the pick's tiers, low water, `retain`, the course JSON's new fields); `modes/src/endless.rs`
  (`Candidate` gets `source` and the tier); `server/src/upstream.rs` (`Chain`, feed health, `interval()`, `Decoder`
  for PUT); `embed/src/lib.rs` (`mmk_embed_start2`, `mmk_hub_status`).
- **Consumes:** I3's `Archive` (a `Source`), WP4's `Ocw` (a `Source`). **Provides:** I2 (all but `/api/pack`), I4's
  hub status.
- **Tests:** `cargo test -p mmk-modes supply -- --ignored`, `cargo test -p mmk-server hub -- --ignored` passing (then
  un-ignored); new: `.z` round trip and lazy move, cap and eviction (queue, own, tgrcode kept), candidates -> PUT
  `.bcd` and plain -> held, aliasing, `next_id`, `Chain` (primary failing / slow -> archive, recovery), an
  `index.json` without the new fields, a whole 100 Mario run from a synthetic 3-piece pack ending on a castle.
- **Accept:** `scripts/check.sh` green; the owner's 795 MB of `server/courses` opened by a copy, not changed until
  read.

### WP3: the pack (Rust; C API)

- **Owns:** `server/src/pack.rs` (all); in `hub.rs` the bodies of the `/api/pack` routes (a function
  `pack_route` WP2 calls); `embed/src/lib.rs` `mmk_pack_*`; `runtime/net/embed_server.c` `embed_pack_*` (already
  wired).
- **Consumes:** I3, `Store::import` (WP2). **Provides:** `Archive`, `Pack`, `/api/pack`, the C API.
- **Tests:** `cargo test -p mmk-server pack -- --ignored` passing; new: the downloader against a local `tiny_http`
  stand-in for Hugging Face (kill mid-piece then resume, grow, shrink, delete with a run's queue, a 429 with
  Retry-After, a 5xx pause, a corrupt piece), the `/rows` fallback.
- **Accept:** a real 1,000-course pack fetched from Hugging Face on the Mac (about 12 requests at the pacing above),
  its MB per 1,000 recorded here, then deleted.
- **As built (2026-12-08, branch feat/courses-wp3):** where it differs from I3 above, this wins.
  - Years mixed (the owner's resolution): the plan is made of units of 1,000 courses, each 8 `/rows` pages at
    seeded offsets over the whole dataset (2019-2022, every check made on the device), then 3 `/filter` pages per
    band, then one castle page per band. A page whose band has its share (want / 7 by the end of its unit; castles:
    one per 100 Mario run of the band's difficulty, plus half - Easy 8, Normal and Expert 16, Super Expert 6 courses
    a run) is marked done with no request, so `/filter` (2019 only) fills what `/rows` left short:
    in the real pack below 185 of 203 courses came from `/rows`. A bigger size adds units, a smaller one drops them
    from the end (their pieces deleted).
  - Pace: 2 s from start to start (the owner: at most one call per 2 s per device), not 3.
  - `pack.json` `totals` has 15 numbers (7 bands, 7 bands' castles, the dataset's rows); each page has `unit`; also
    `filter_off`, `fallback_next`, `run` (the download goes on at the next start), `started`. Pieces are named after
    their page (`r-<offset>.mmkp`, `f<band>-<offset>`, `c<band>-<offset>`, `x...` for a `/rows` stand-in).
  - Fallback: three `/filter` refusals (4xx) in a row, or three 5xx answers or timeouts followed by a `/rows` page
    that works, switch the `/filter` and castle pages to `/rows` pages for good (a 5xx-only outage of everything just
    pauses). Three such failures on the totals: the totals measured on 2026-12-08 make the plan, and its `/rows`
    pages go ahead.
  - The Archive's picks other than a run's end take a castle only while the castles left outnumber the runs the
    other courses left can make (`spare_castles`), so the last run of a difficulty still ends on a fresh castle.
  - `Pack::delete` returns `Deleted {removed, kept, dropped}`; `pack::delete_with_store` drops the store's copies of
    dealt pack courses except those in an active run's queue. The hub starts the pack with
    `pack::start(&store, pack_dir, pack_use)` (opens it, attaches it for `/api/pack` and `mmk_pack_*`, resumes a
    download that was going) and adds `pack.archive()` to its sources; `Pack::stock(hundred)` gives `GET /api/hub`'s
    `pack` stock. `Archive::endless` deals by 100 Mario's fail-rate bands (`hundred`, the default; Normal: 35-74,
    then Easy's) or SMM2's, with at least one castle in a batch of two or more.
  - Measured (a real 203-course pack, 2026-12-08): 40 requests in 142 s (14 totals, 13 pages, 13 maker lookups),
    about 6 MB downloaded, **5,095 bytes on disk per course** (4,726 of zlib course, median 3,029, plus 367 of
    index): about 5.1 MB per 1,000, not 2.9 (`BYTES_PER_COURSE_EST` is 5,100 now). Projected for 10,000: about
    500 requests, 25-30 minutes, about 110 MB downloaded, 51 MB on disk.

### WP4: OCW feed (Rust)

- **Owns:** `server/src/ocw.rs` (all).
- **Consumes:** `upstream::Source`, `Keys` (the `.bcd` decrypt). **Provides:** `Ocw` (WP2 starts it for
  `ocw:<base>`).
- **Tests:** `cargo test -p mmk-server ocw -- --ignored`; new: catalogue paging against a `tiny_http` mock shaped
  like `orm/course.go` (duplicates across shifting pages, deleted / non-Endless / dump ids dropped, bands by tries and
  clears), the `@ip` connection, pacing.
- **Accept:** against a local mock only (no requests to OCW's production server until the owner's note to the OCW
  team has gone out: OWNER_DECISIONS 5).

### WP7: UI, settings, notices, migration (C / ObjC++ runtime + mod settings)

- **Owns:** `supply_rules.c` (all but `sr_harvest`); `course_pack.c` (all: the rows, the ini keys, the SDL
  background / foreground watch, free space, backup exclusion); `runtime/game_rows.h` `GameCoursePack` (its users);
  `runtime/ui/online_setup.mm`, `mods_page.mm`, `online_rows.mm` (the rows); `online_setup.c` and `online_rules.c`
  (OCW first and pre-selected, the new texts; `OsChoice` order: `OS_OCW` before `OS_NEXTENDO`); `settings.c`
  `mod_toggles` texts and `set()`'s `course_pack` keys; `runtime/platform/*.c` `plat_free_bytes` (iOS) and
  `plat_exclude_from_backup` (iOS); notices; DECISIONS / PROGRESS / `mods.md` / the third-party notices / README.
- **Consumes:** I4 (stubs answer "no pack" until WP3 lands). **Provides:** everything the player sees.
- **Tests:** `make test-supply-rules` with `--todo` passing; `make test-online-setup` updated for OCW first.
- **Accept:** Mac: the first-start page with OCW pre-selected and the pack row; the Online tab's rows; a pack
  started, the app quit and started again, the download going on; delete with confirm. iPad (owner): background
  pause / resume, the Files app view, backup exclusion.

### WP6a: preload

- **Owns:** `course_preload.{c,h}` (`CP_DEPTH` 3, `CP_SLOTS` 5); `ocw.c` (GetObject answered from the `CP_FILE` cache,
  the `ocw_cache=0` kill switch); `endless.c` `tab_handler` / the warm-up call (`POST /api/hub/warm` when Challenge
  Modes opens, plus `cp_want` of the first course).
- **Consumes:** `/api/hub/warm` (WP2; 501 until then: ignored).
- **Tests:** `make test-course-preload` (depth 3, `CP_FILE` in GetObject).
- **Accept:** Mac run with `courses=local` and a test pack: 5 fast skips each mode, `preloaded` in the log, the first
  course instant after a restart.

### Shared files

| File | Who owns what |
|---|---|
| `endless.c` | WP1: the wrappers' routing and the harvest calls; WP6a: `tab_handler`, warm-up |
| `settings.c` | WP1: `mode()` and what follows from it, `start_builtin_server`, `challenge=`; WP7: `mod_toggles`, `course_pack` keys |
| `supply_rules.c` | WP1: `sr_harvest`; WP7: the rest |
| `hub.rs` | WP2: all but `pack_route`; WP3: `pack_route` |
| `embed/src/lib.rs` | WP2: `mmk_embed_start2`, `mmk_hub_status`; WP3: `mmk_pack_*` |
| `upstream.rs` | WP2 only (WP3 and WP4 implement `Source` in their own files) |
| `DECISIONS.md`, `PROGRESS.md`, `mods.md` | each WP appends its own entry; WP7 writes the player-facing text |
