# #156: a sideways pipe hidden inside a taller pipe (SMM1 overlapping pipes) - resume note

Branch fix/156-hidden-side-pipe (worktree worktrees/pipe-156, from origin/main = v0.8.1). No merge / push / posts.

## Setup (outside git)
- recomp/generated and recomp/build/smm2 are APFS clones of the native-aspect worktree's (then `make gen`, 30 s);
  tools/venv -> main checkout's venv. Build: `cd recomp && make -s GAME=smm2 DATA=../research/pipe-156/data gen`
  then `make -s GAME=smm2 DATA=../research/pipe-156/data -j6 all` (first build recompiled everything: the fresh
  checkout's runtime/cpu.h is newer than the cloned objects).
- Scratch data: research/pipe-156/data (links to the shared extracted exefs/romfs, copies of save/sysdata/cache;
  never the owner's folder). Test courses: `~/smm-work/tools/venv/bin/python -I tools/overlap_pipes_course.py
  --romfs research/pipe-156/data/extracted/romfs --elf /Volumes/SSD/smm-work/extracted/smm2-v303-main.elf
  --layout <L> --out research/pipe-156/data/mod_<L>` (oead is only in ~/smm-work/tools/venv).
- Runs: `research/pipe-156/scripts/run.sh <tag> mod_<layout> <secs> [RECOMP_SMM1_PIPES=1 ...]` (takes / releases a
  game slot, muted, hidden, RECOMP_SMM1_LOG=1). Ghidra dumps: research/pipe-156/d1.

## Cause
- The player's pipe checks (main+0x15e7840) try a side entry only when the wall code the side sensor left is a
  sideways mouth's, 0x116 (player +0x22d8 right / +0x22dc left); an ordinary pipe wall is 0x16. The entrance search
  itself (main+0xe62bb0) is only called after that test. A sideways pipe wholly inside a taller pipe has the tall
  pipe's wall over its mouth, so the code is 0x16 and the search never runs. SMM1's sensors ask the entrance search
  at any pushed wall (no code test).

## Fix
- Four after-instruction hooks on the ldrh of those codes (0x15e7b6c, 0x15e7b7c, 0x15e7bfc, 0x15e7d70): with the
  setting on, a pipe wall (0x16) whose probe point (the game's own: x +- (size table half width + 1), y + sensor
  height) two or more pipes cover reads 0x116; the existing search (16-px box, mouth cast skipped for a covered
  mouth) decides. Setting off: nothing changes (the hook returns at once).
- Rule + geometry in games/smm2/mods/smm1_pipes.h, unit test tools/test_smm1_pipes.c (make test-smm1-pipes, in
  scripts/check.sh). New layouts in tools/overlap_pipes_course.py: wall-plain, wall-r, down, down-b.

## Status
- 2026-12-21: WIP committed (0e676220), rebuilt (make gen + all). Runs (research/pipe-156/scripts/batch1.sh play,
  batch2.sh Course Maker via RECOMP_BOOT_KIND=3 + RECOMP_EDIT_CTL fshot): setting on, wall / wall-r enter the hidden
  sideways pipe and reach the sub area; wall-plain enters on and off; down / down-b draw in placement order and the
  short pipe is entered; side still enters; pushing "same"'s double wall only stops Mario. Off: hooks return at once.
- Up/down report: in play the order is right; the Course Maker's edit view still draws SMM2's order (shorter pipe in
  front) for every layout - the builder hook doesn't run there. Likely what the reporter saw. Not fixed: group z comes
  from placement +0x19c via main+0xdbab80 (38 callers); edit-view numbering not found yet (docs/mods.md).
- Next: check.sh, final commit; report. Follow-up job: the edit view's pipe z.

## Follow-up 2026-12-21: "Course Maker shows SMM1 pipe order" (separate setting, off by default)
- Finding: main+0xdbab80's third argument (placement +0x19c) is the AREA (0/1), not a z. A part's group z (+0x74) is
  copied from the part's z (+0x118, after vtable +0xe0) in main+0xf76f20, run for every part placed / moved / loaded,
  in play and the editor. The edit view never runs the builder's sort hook, so SMM2's numbering shows.
- Change: hook after main+0xf76f78 (str w10, [x8, #0x74]); with smm1_overlap_pipes AND smm1_edit_pipe_order on, a pipe
  part's update renumbers all pipe groups of that area by placement order (pipe_smm1_z in smm1_pipes.h, shared with
  pipes_layer). Setting RECOMP_SMM1_EDIT_PIPE_ORDER / smm1_edit_pipe_order; Mods tab item in settings.c.
- Test: make test-smm1-pipes (test_order). Runs: scripts/batch3.sh <tag> <layout> <off|on|both> (on = pipes only).
- WIP commit 98f97a97; make gen done; next: make all, runs (down, down-b, side: on vs both), docs, check.sh, commit.
- RESULT (stopped, ~3 h): no change to the edit view. Renumbering group +0x74 at main+0xf76f78 works (logged: area 0
  short 4401 / long 4402, kept through editor load), and re-running main+0xf76f20 for pipes whose z changed, and also
  writing part +0x118, and absurd z (100/101): the edit view shot looks the same (short pipe in
  front). BG group list (BG_GROUPS area 0) has long (#218) before short (#219) in "down". main+0xdb7e60 only flags
  edges; main+0xfd3570 / 0xfd2400 (vtable +0xa0 path) are a 16-px spatial grid of groups, not drawing. So the edit
  view's pipe order is not group z / list order; its renderer is still unknown (candidate: the editor's own part
  drawing, smaller on top). Code reverted on fix/156-hidden-side-pipe; experiments kept on branch
  wip/156-edit-pipe-order (98f97a97.. with TEMP logs, separate setting smm1_edit_pipe_order, test_order).
- Next if resumed: find what draws pipes in scene mode 1 (e.g. trace calls of 0x7101c9ccd0 / the tile draw in edit
  mode, or the editor's part renderer) rather than z.
