# SMM1 archive course feed ("route A") - resume note

Job (Adrian, 2026-12-21): opt-in 100 Mario course source "SMM2 courses / SMM1 archive / Mix", off by default.
Branch feat/smm1-archive-feed, worktree worktrees/smm1-archive. Background: ~/smm-work/smm1-server-findings.md.
Build dirs: see "Build" at the end (remove when done).

## Decisions
- Licences: SMCraft is GPL-3.0, this repo GPL-3.0: the converter is ported with credit.
- API: api.bobac-analytics.com/smm1 (HerobrineTV, MIT app, API has NO published terms). Endpoints used (openapi.yaml
  in HerobrineTV/SMM1-Level-Downloader docs/api): /randomLevels?count<=20&minclearrate&maxclearrate&minclears
  &hascoursefile=1 (fallback /searchRandomLevels/{entry}), /level/{id}?files=1 (sub area). Never /countdownload,
  /firststart or anything that writes. Its own limit: 100/min per IP for searches and /level.
- Codes: SMM1 code checksum = HMAC-MD5(key=MD5("9f2b4678"), u64 LE id) bytes [3],[2] (checked on 77A9-0000-003D-1D4F).
- Bands: SMM1's own (v208 client, modes::hundred::Difficulty::band) fail rate Easy 0-34, Normal 0-74, Expert 75-95,
  Super Expert 96-100 -> clear-rate queries.

## Live requests (count every one; log: /Volumes/SSD/smm-work/smm1-archive/live/requests.log, answers kept there)
- 2026-12-21 21:10-21:12: 6 requests, all HTTP 200, UA "mmk-server (SMM2 recomp, SMM1 course feed)":
  4x /randomLevels?count=5 (easy 66-100, normal 26-100, expert 5-25.99, super expert 0-4.99 clear %),
  2x /level/<id>?files=1 (9554826, 8366442).
- Findings: /randomLevels exists (array, main area course_data_ash ~1.5-3.5 KB b64); /level answers an OBJECT, not an
  array; sub_objcount is null for an empty sub area (checked: 9554826's sub file has 0 parts) and a number otherwise;
  all 20 main areas converted (losses: SMM1-only sound effects, start widened, Mystery Mushrooms).
- 2026-12-21 22:58 live run "live1" (game, Easy, real API, fresh cache): 28 requests (5 randomLevels, 23 level),
  57 converted, 26 skipped start_ground, 1 parts, 5 refused by the game (start brick, doors, Thwomps, Bowser).
- 2026-12-21 23:25: 1 request by hand (curl, same UA): /level/3458295?files=1 (Waluigi 1-5, to diagnose a refusal;
  answer kept in /Volumes/SSD/smm-work/smm1-archive/live2).
- 2026-12-21 23:50 live run "live2run" (after the start-zone fixes): 22 requests (6 randomLevels, 16 level),
  59 converted, 38 start_ground skips, 2 refused (pipes on pipes -> now skipped; a Lakitu with 0x10000, kind 0x8).
- TOTAL live: 6 + 28 + 1 + 22 = 57 requests, all read-only, none failed.

## Status
- [x] worktree, ASH0 decoder (formats/src/ash0.rs), sound_effects port
- [x] SMM1 code checksum, converter port (server/src/smm1_convert.rs), archive client (server/src/smm1_archive.rs),
      hub wiring (hub.rs Smm1Use via feed prefix "smm1=archive;"/"smm1=mix;", upstream.rs Smm1Lane, endless.rs stock
      and pick), GET /api/hub/smm1, Rust stub test (hub.rs smm1_archive_courses_deal_in_100_mario)
- [x] C: smm1_courses= (settings.c, mod.h), supply_rules sr_smm1_*, course_pack.c game_course_source*, Online tab row
      "100 Mario courses" (mods_page.mm), notices; tools/smm1_archive_mock.py
- [x] MILESTONE 2026-12-21 21:27: first SMM1 archive course end to end on the Mac. Run r2 (scratch data, muted,
      hidden, slot taken/freed): the built-in hub's feed asked the local mock (tools/smm1_archive_mock.py replaying the
      6 recorded LIVE answers: real archive course files) -> converted -> served -> 100 Mario Easy (RECOMP_MOD_FLOW_TEST=0,
      autoplay) played "Sky Kristall" (3DC9-0000-0388-744E, NSMBU airship; start moved 2 columns) and CLEARED it in
      10.8 s. Shots: ~/.switchboard/share/smm1-archive/sky-kristall-{card,playing}.png.
      Found on the way: the game's validity check (0x7100fcab10) called courses with parts in SMM2's wider start
      ground corrupt (kind 1) -> fix: main area moved 2 columns right (smm1_convert::moved_right), else skipped.
- [x] 2026-12-21 evening (after the coordinator's "continue"):
      - Cards: maker names were wrong for every upstream course without a maker ID (all shared one player id, the
        last noted name won) -> endless.c maker_pid keys them by name. SMM1 card shows the SMM1 code
        (hundred_credit.code / current_code now 20 chars; shown_code()). SMM2's own card keeps the 9-char game code:
        the game's entry string (+0x10) holds 10 UTF-16 units (cap logged: 10).
      - The game refused 5 more converted courses (kind 1). Found what its check (0x7100fcab10; checker at
        main+0x2b23738: error bits +0x940, problem list +0x948/+0x950, entries are object records, part id at +0x20)
        lists: parts in SMM2's protected start zone (start brick part 37 listed; = mmk_editor protected(): x 0-6,
        start_y..+3), Bowser/Bowser Jr with SMM1's 0x40000, a Big Mushroom with 0x4 in a pipe, 39 Grinders with 0x4.
        Fixes in smm1_convert: start-zone parts removed (<=4, no pipe/door/linked) else Skip::StartGround; 0x40000
        cleared off USES_ATTR parts; 0x4 cleared on parts with one EditDB form (mmk_editor::parts::forms; editor is
        now a normal dep of mmk-server). Built-ins test still >= 70/76. endless.c logs the checker's findings on
        every broken report (log_course_check).
      - A course the game still refuses: stats.game_refused (persisted), skip reason game_refused, dropped from
        the cache, never fetched again (endless_report; hub test covers it).
      - Runs (mock replaying recorded answers, scratch data, muted, hidden): r7 Normal (flow test): every course
        loads, Evolution of Koopa + kill the dogs cleared; r9 Expert through the REAL SMM1 flow (RECOMP_HUNDRED_AUTO=2)
        with the SMM1 card: "boo house" card shows 89E6-0000-03BF-7239 + chobson86; マルマルタイムアタック (39 Grinders)
        now plays; r10 Super Expert (flow test): Münzen Level 2 and Schlos des fliegenden Etwas play; with only 2
        SE courses in the mock the band widening dealt Easy ones after them (the real archive has plenty).
      - Mix test (hub.rs smm1_mix_deals_both). Docs: recomp/docs/mods.md "SMM1 courses in 100 Mario",
        course-supply.md ids table.
      - Shots in ~/.switchboard/share/smm1-archive/: expert-smm1-card-boo-house.png, super-expert-*.png.
- [x] Later fixes: semisolids over the start and non-semisolid parts in the start ground count (built-ins 69/76);
      only parts <= 2x2 are removed; pipes on pipes skip (built-ins 65/76; SMM2 refuses them unless the SMM1 extras
      "Overlapping pipes" is on). Open: a Lakitu with 0x10000 (kind 0x8), Thwomps/Bowsers with kind 0x40/0x2, doors
      kind 0x4 near the start - refused ones go to game_refused (the window is answered, next course). The check's
      problem entries: x,y px (tile centres) at +0, +4; w,h tiles at +0xc, +0x10; the problem kind at +0x18 (0x4000 the
      cell query found an overlap, FUN_7100fcd230 via FUN_7100fcf140); part id at +0x20; the other part at +0x28.
- Plays differently: autoplay can't judge physics; SMM1 tricks (shell jumps, overlapping pipes) need the SMM1 extras
  settings or don't work; Weird Mushroom courses are skipped (the Lanky Mario mod could take them later).
- Ideas left: Weird Mushroom courses via the Lanky Mario mod; a hub converter version so caches made by an older
  converter are redone (nothing shipped yet, so not needed now).
- Scratch: /Volumes/SSD/smm-work/smm1-archive/{data,scripts/run.sh,live,build}. run.sh <tag> <secs> [ENV..]
  (INPUT=, SHOT=; mock on :8679 with --levels live/). Reach 100 Mario: INPUT="2500:L:20,2500:R:20,2800:RIGHT:8,
  2900:A:8,3300:DOWN:8,3400:A:8,4600:DOWN:8,4700:RIGHT:8,4800:A:8" + RECOMP_MOD_FLOW_TEST=<d> RECOMP_MOD_AUTOPLAY=jump.
  The machine is slow under load (menu at ~240 s): give runs 360+ s. SMM1 flow instead of the flow test:
  RECOMP_HUNDRED_AUTO=<d> RECOMP_HUNDRED_SMM1_CARD=1 RECOMP_HUNDRED_SHOTS=<dir>. Clear data/server/cache and
  data/server/smm1 after converter changes (cached courses are not re-converted).
- Build (moved off the SSD 2026-12-21 when it hit 0): CARGO_TARGET_DIR=~/smm-work/target-smm1 (release embed +
  tests, debug info off), exe B=~/smm-work/smm1-archive-build/smm2 (make ... EMBED_LIB=<target>/aarch64-apple-darwin/
  release/libmmk_embed.a <B>/smm2recomp); check.sh target /Volumes/SSD/smm-work/target-smm1-check. All build output removed at the end (2026-12-21);
  rebuild as above. Ghidra copy for the checker RE was at /Volumes/SSD/smm-work/smm1-archive/ghidra (removed).; recomp/generated is a symlink to the main checkout's (untracked, don't add)
