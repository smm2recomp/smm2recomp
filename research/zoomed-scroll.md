# Wide view Zoomed background: scrolling at the Switch's speed (option A) - branch feat/zoomed-scroll

RESUME NOTE (keep updated)
- Worktree worktrees/zoomed-scroll (from origin/main 1714588d). generated/ and build/ are links to
  /Volumes/SSD/smm-work/zoomed-scroll/{generated,build}; tools/venv links to the main checkout's.
- Scratch data: research/native-aspect/data (copied from worktrees/bg-fill's; NEVER commit, never the owner's).
- Build: `cd recomp && make -s GAME=smm2 DATA=../research/native-aspect/data gen` (new hook points), then
  `make -s GAME=smm2 DATA=../research/native-aspect/data -j8 all`.
- Runs: ~/smm-work/zoomed-scroll/tools/zrun.sh <tag> <course> [ENV..] (takes a game slot; shots in
  ~/smm-work/zoomed-scroll/shots). Shift measuring: tools/shift.py. Ghidra: ~/smm-work/zoomed-scroll/ghq.sh
  (scripts in ghs/, dumps in gh/, gh2/).

## Mechanism (v3.0.3, [obs] = read in the binary)
- The background camera update main+0x132ee70 (also the 3D cameras). Background manager L = *(main+0x2a8d580),
  +0x2c8 = game style (0 SMB1, 1 SMB3, 2 SMW, 3 NSMBU, 4 3D World). Styles 3/4: perspective path. 0..2: the
  2D path at main+0x132fab4..0x132fc34 [obs]:
  - x = view centre x (the play field camera's, +0x220 of the camera object) [SMW: (x - 192) * 0.5 + 192],
    y = view centre y + vertical-area offset (L+0x2d4 set: 2688 - area top or -area bottom) + shake (+0xa0/+0xa4
    of *(main+0x2a72330)+0x28). Stored eye +0x190/+0x194 (z 10000), target +0x19c/+0x1a0 (z 9999).
  - Ortho at L+0x1b8 from the field's +0x178..+0x184 (top, bottom, left, right = view half sizes).
