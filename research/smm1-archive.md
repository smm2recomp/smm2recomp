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

## Live requests (count every one)
- so far: 0

## Status
- [x] worktree, ASH0 decoder (formats/src/ash0.rs), sound_effects port
- [ ] SMM1 code checksum, converter port, archive source, hub wiring, mock, setting/menu, play-test, docs
