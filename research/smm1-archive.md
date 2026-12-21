# SMM1 archive course feed ("route A") - resume note

Job (Adrian, 2026-12-21): opt-in 100 Mario course source "SMM2 courses / SMM1 archive / Mix", off by default.
Branch feat/smm1-archive-feed, worktree worktrees/smm1-archive. Background: ~/smm-work/smm1-server-findings.md.
Build dir: CARGO_TARGET_DIR=/Volumes/SSD/smm-work/target-smm1 (remove when done).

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
- TOTAL live so far: 6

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
- [ ] NEXT: Normal / Expert / Super Expert runs + the SMM1 card (real flow, no FLOW_TEST); note courses that play
      differently on SMM2 physics; show the SMM1 code (display_code) on the card - the card shows the 9-char game
      code and a maker name from the game's user list ("sleeper38", not the archive's "Fischihappen"); Mix mode
      test; docs (recomp/docs mods/online + course-supply); check.sh; maybe 1-2 live end-to-end runs (count requests).
- Scratch: /Volumes/SSD/smm-work/smm1-archive/{data,scripts/run.sh,live,build}. run.sh <tag> <secs> [ENV..]
  (INPUT=, SHOT=; mock on :8679 with --levels live/). Reach 100 Mario: INPUT="2500:L:20,2500:R:20,2800:RIGHT:8,
  2900:A:8,3300:DOWN:8,3400:A:8,4600:DOWN:8,4700:RIGHT:8,4800:A:8" + RECOMP_MOD_FLOW_TEST=<d> RECOMP_MOD_AUTOPLAY=jump.
  The machine is slow under load (menu at ~240 s): give runs 360+ s. SSD is nearly full (3.4 GB): the Rust debug
  target was deleted after the milestone (cargo test rebuilds it).
- Build: exe B=/Volumes/SSD/smm-work/smm1-archive/build/smm2 (make ... EMBED_LIB=<SSD target>/aarch64-apple-darwin/
  release/libmmk_embed.a <B>/smm2recomp); recomp/generated is a symlink to the main checkout's (untracked, don't add)
