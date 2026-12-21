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
- (fill in: run results on / off)
