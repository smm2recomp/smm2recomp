# #160: the Mystery Mushroom costumes leave Story Mode alone - resume note

Branch fix/160-story-no-mystery (worktree worktrees/story-160, from origin/main). No merge / push / GitHub post.

## Story Mode detection
The course's play info `*(*(main+0x2c57d58)+0x30)` (the same object costume.c reads the style from at +0x1c):
+0x10 mode, +0x14 sub. A Story job is mode 2, sub 0x10; sub 0x11 once a job has been retried more than twice
(the assist parts) [obs 0x7101792890, research/specs/story-mode.md §3.1]. native_view.c already names the same values.
The scene change reason for a Story job is 54, cQuestMenuToNormalPlay (the reason enum string at 0x71022e03fb,
counted from cNetworkError = 0; 4 cMyCourseToNormalPlay and 24 cGoalNormalPlay match boot.c), course number
0xB7 + CourseNo (Course/quest_NNN.szs).

## Fix
- games/smm2/mods/costume_rules.h: costume_story_play(mode, sub), costume_pickup_dresses(...) (pure C).
- costume.c: in a Story course the builder loads no costume model (g_course cleared), the pickup hook leaves the Big
  Mushroom's form request alone, a costume still worn from the course before comes off (its goal / down sounds too),
  "Mystery Mushroom costume now" greyed out ("Not in Story Mode"). RECOMP_COSTUME_DEBUG=1 logs the play info at the
  builder.
- Test: make test-costume-rules (in scripts/check.sh).
- Known limit: the item's look comes from the generated M1_Model.pack (a RomFS overlay built once), so in Story the
  Big Mushroom still looks like SMM1's "?" mushroom; it acts as the Big Mushroom.

## Mac test recipe
Scratch data ~/smm-work/story-160/data (costumes=1; extracted / fonts / smm1 linked read-only), build on
/Volumes/SSD/smm-work/story-160/build (game lib 608304bca44f2c4b cloned from netplay-159's), venv with oead +
cryptography at /Volumes/SSD/smm-work/story-160/venv.
- `venv/bin/python -I tools/costume_course.py --romfs <romfs> --table ~/smm-work/keys/smm2_course_table.bin
  --out /Volumes/SSD/smm-work/story-160/moddir --quest 0 --boot /Volumes/SSD/smm-work/story-160/course.dat`
  (then the title_course_data_* files deleted from moddir so the title is the game's).
- ~/smm-work/story-160/scripts/run.sh <tag> <secs> [ENV..]: default reason 4 (My Courses' play) of course.dat;
  `RECOMP_BOOT_KIND=54 RECOMP_BOOT_SLOT=183` plays quest_000 (our course) as a Story job.

- boot.c: RECOMP_BOOT_KIND=54 waits for (and ends with) play mode 0x10, Story's, instead of 7.

## Results (Mac, 2026-12-21, scratch data, muted, hidden)
- Story (kind 54, quest_000 = the test course): builder logs "play mode 2 sub 0x10 (Story Mode)"; form requests
  0 -> 1 (Super Mushroom) and 1 -> 6 (Big Mushroom) pass unchanged, no costume worn; shot at player update 1400 shows
  Big Mario (HUD lives x05: Story's). Shots: /Volumes/SSD/smm-work/story-160/shots/story/.
- My Courses (kind 4, the same course): "sub 0x7"; the Big Mushroom gives costumes (Kuribo, then Block), a Koopa's
  hit takes it off, as before. Shots: shots/mycourse/.
- Course World / 100 Mario not run (need the server / network); the rule changes only subs 0x10 / 0x11, and
  test-costume-rules checks subs 7, 8, 9, 0xa, 0xb, 0xf, 0x14, 0x15..0x19 and test play / title still dress.
- Pack/M1_Model.pack is read once at boot (LARECOMP_LOG_FILES), hence the "?" look stays in Story (see Known limit).

## Status 2026-12-21
- check.sh passed (all gates, incl. test-costume-rules); fix committed on fix/160-story-no-mystery. Next: Adrian merges.

## Left
- Optional follow-up: the Big Mushroom's own look in Story (rewrite the item model's texels per course, as costume.c
  does for the player models, or a second item model name). Not done.
