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
- [ ] game run on the Mac with the mock (recorded live answers) -> milestone; then each difficulty + SMM1 card, docs
- Build: exe B=/Volumes/SSD/smm-work/smm1-archive/build/smm2 (make ... EMBED_LIB=<SSD target>/aarch64-apple-darwin/
  release/libmmk_embed.a <B>/smm2recomp); recomp/generated is a symlink to the main checkout's (untracked, don't add)
