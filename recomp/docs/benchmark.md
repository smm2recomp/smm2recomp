# Benchmark

`smm2recompBenchmark` plays one test course the same way on every machine and writes a report: the frame rate, the
slowest frames, the shader compiles and the framebuffer copies, for each part of the course, with the machine and the
settings it ran with (#113). A performance report that comes with one describes the same run as every other, so two
machines, or one build before and after a change, can be compared.

## Running it

In a player package (Windows; Linux the same with `./smm2recompBenchmark`), once the game is set up and has run:

```sh
smm2recompBenchmark.exe                      # three runs, the report in benchmark\<date-time>\ in the game's folder
smm2recompBenchmark.exe --runs 5 --out D:\bench --timeout 1200
smm2recompBenchmark.exe --no-pace            # the game kept in its 60 fps mode (LARECOMP_PACE=0)
```

Run it on an idle machine: other programs using the CPU or GPU, builds included, move the numbers a lot.

Close the game first. The game's window opens, plays the course by itself (about a minute at full speed, plus the
start) and closes; then it does it twice more. Leave the window alone meanwhile: a run takes no keyboard or controller
input, but another window over it, or a minimized one, changes what is measured. The report is printed at the end and
written as `benchmark-report.txt` (to read) and `benchmark-report.json`, next to each run's `run<n>/smm2recomp.log`
(the full log) and `run<n>/frames.csv` (every frame); `benchmark-report.zip` holds them all (not the saves) to attach
to an issue. The logs in it are the game's own: they can show folder paths on your computer, and with them your user
name. Look through them before you attach the zip to a public issue.

From a source build: `python3 tools/bench.py --exe build/smm2/smm2recomp` (the same options; the data folder is
found as the game finds it: `LARECOMP_DATA_ROOT`, a starting folder with `extracted/`, or the platform's own).

## What it does

`smm2recompBenchmark` is a small starter (`tools/bench_launcher.c`): the game code library is bound to `smm2recomp.exe`,
so the benchmark plays through it. The starter runs `tools/bench.py` with the package's Python, which:

1. writes the course and its input (`tools/bench_course.py`): `course.dat` (a course file as `RECOMP_BOOT_COURSE`
   boots it), `bench.pad` (a `RECOMP_PAD_SCRIPT` on the player-update clock) and `bench.json` (the course's parts).
   Nothing of the game is in them, and nothing of them is in the repository: the script makes the same bytes every time
   (the report shows their SHA-256);
2. starts the game for each run, with
   - `RECOMP_BOOT_COURSE`, `RECOMP_PAD_SCRIPT`, `RECOMP_PAD_EXIT=1`: from the title straight into the course, played
     by the script (`games/smm2/mods/boot.c`, `runtime/padscript.h`); the run ends with the clear, or, if the course
     was not cleared, when the script ends;
   - `RECOMP_BENCH=run<n>/frames.csv`: the frame record (`runtime/bench.c`, below);
   - `RECOMP_BENCH_RUN=<n>/<runs>`: the window's title says which run it is ("... - benchmark run 1/3"; Vulkan only);
   - `LARECOMP_SAVE_DIR=run<n>/save`: a copy of the player's saves (the player's own are not written), removed
     when the report is written (`--keep-saves` keeps it);
   - `LARECOMP_SETTINGS=run<n>/smm2.ini`, `RECOMP_MOD_INI=run<n>/smm2mods.ini`: copies of the player's settings
     files (of the ones these two already name, when they are set), which the game reads and writes instead; the
     copy of `smm2mods.ini`, which can hold a server's token, is removed with the saves' (`--keep-saves` keeps both);
   - `SMM2_SEED=1`, `SMM2_SEED_ALL=1`: the course's random numbers the same every time;
   - `RECOMP_SKIP_INTRO=1`: no logo animation before the title (the record starts at the course: it changes only the
     load time);
   - with `--no-pace`, `LARECOMP_PACE=0`: the runtime never asks the game for its 30 fps mode (below);
   - `RECOMP_NO_UPDATE_CHECK=1`, `RECOMP_MOD_COURSES=server`, `RECOMP_MOD_SERVER=http://127.0.0.1:9`,
     `RECOMP_MOD_TOKEN=benchmark`, `RECOMP_NET_BACKEND=ours`: no update check, no built-in course server (it would
     start in the player's `server/` folder and, if they chose a course pack, download it), the mod's course server a
     closed loopback port with no account of the player's, and the game's network answered by the mod alone. The
     environment comes before `smm2mods.ini` and the network settings, so the run does not go online whatever they
     say. The mod's notice that its course server isn't responding is not shown in a run (`RECOMP_BENCH`,
     `games/smm2/mods/online_setup.c`). Left out of the run's environment when they are set:
     `LARECOMP_LAN_RELAY`, `LARECOMP_LAN_ROOM`, `LARECOMP_LAN_SLOT` (the virtual LAN), `RECOMP_EMBED_SERVER` (the
     built-in server at boot), `RECOMP_NEXTENDO_SIGN_IN` (the Nextendo sign-in in the browser at start),
     `RECOMP_OCW_CONFIG` and `RECOMP_MOD_PRELOAD_TEST_OCW` (OpenCourse World), which would go online, and
     `RECOMP_NEXTENDO_API` (a local Nextendo test server only);

   and the game's output into `run<n>/smm2recomp.log` (the player's `smm2recomp.log` is left as it was). A run not
   over after `--timeout` seconds (900 by default) is stopped, with every process it started, and the report marks it;
3. writes the report (`tools/bench_report.py`).

The player's settings (`smm2.ini`: resolution, upscaler, anti-aliasing, frame generation, fullscreen) apply as
they are, from the run's copy, and the report lists them. The shader and pipeline caches (`cache/`) are the player's:
a run adds to them, as playing does.

### The frame record (`RECOMP_BENCH`)

`runtime/bench.c`, on only with `RECOMP_BENCH` set: from the course's first player update, every presented frame
(`runtime/nvn/vulkan/device.c`) is kept in memory with its time, the pad script's clock, and the shader compiles,
framebuffer copies and the 30 fps mode so far (`runtime/nvn/vulkan/exec.c renderer_bench_counts`). The title and the
course's loading are not in it. The record is written when the run ends: `boot.c` (the course over) and `padscript.c`
(the script done) call `bench_exit`, which writes it and leaves through `exit()`, so the pipeline cache is saved for
the next run (`device.c quick_exit_handler`; without a record those two end with `_exit()`, as before). A window closed
by hand writes it at exit too.

The file: `key: value` lines (the build, how the run ended, window and internal resolution (the last frame's, and the
setting), the render size over the run (the smallest, the largest and the average: with `resolution = dynamic` it
follows the GPU's load), upscaler, anti-aliasing, frame generation, present mode (the window's: FIFO, and the one asked
for, when the driver doesn't offer that one), frame pacing, the 30 fps switch, the refresh rate of the window's display
(from SDL), the course's start on the wall clock), then
`frame,ns,update,compiles,fbcopies,slow`, one line per frame: `ns` since the present before the first frame, `update`
the script's clock, `compiles` and `fbcopies` since the first frame, `slow` 1 while the runtime asks the game for its
30 fps mode.

## The report

Per part of the course, and for the whole run; with two or more valid runs, first the median of the runs and their
range (the lowest and the highest), then each run's own:

| Column | Meaning |
|---|---|
| frames | frames presented |
| avg fps | the frames / the time they took |
| 1% low | the frame rate of the slowest 1% of frames: 1000 / their average frame time (at least one frame) |
| 0.1% low | the same for the slowest 0.1% |
| p99 ms | the 99th percentile frame time (nearest rank): 99% of frames take at most this |
| slowest ms | the longest frame |
| speed | player updates per second / 60: 100% is the game's full speed, less is slow motion |
| 30 fps | the share of frames while the runtime asks the game for its 30 fps mode (`exec.c vk_pace_frame`) |
| compiles | shader programs and pipelines the renderer built in the part, from the caches or not |
| fbcopy | framebuffer copies (#106) |

**The summary line**, at the top of the report and in the benchmark's output, one line to grep, from the median of
the valid runs (an example of its form, the numbers made up):

```
Benchmark: result course=3dworld version=1 runs=3 run=median avg_fps=50.0 avg_fps_range=46.1-51.3 low1_fps=40.0
  low01_fps=30.0 p99_ms=25.0 max_ms=40.0 load_s=20.0 build=v0.7.16-...   (one line)
```

`course`, `version`: the course; `runs`: the runs; `run`: `median` (of the valid runs, with 2 or more), else the
reference run (the last valid one, `-` if none); then the whole-run avg fps (and, from the median, the range of the
runs' avg fps), 1% low, 0.1% low, p99 and slowest frame, the load time (`load_s`), and the build. `-` where a number is
not known.

**The median and the range**: each number is the median of the valid runs on its own (so a row's numbers can come from
different runs), and the range its lowest and highest. `benchmark-report.json` has them as `median` and `range` (each
with `runs`, `parts`, `whole` and `load_s`), next to each run's own under `runs`; with fewer than two valid runs they
are left out.

**Load time**: from the start of the game (`tools/bench.py`, the wall clock) to the course's first frame (the record's
`course start`), each run its own. The logo animation is skipped (`RECOMP_SKIP_INTRO=1`), so it is the title, the
course's loading and the boot's own steps.

A frame belongs to the part of the update it shows: the parts are ranges of the script's clock (the player's updates,
`bench.json`), the same on every machine whatever its frame rate. The machine: the CPU, which game code it runs (AVX2 or
the baseline: `extracted/smm2game.dll.id`), the GPU, its driver and Vulkan version (from the log), RAM, the OS and the
display's refresh rate (the game window's, from the record; else, on Windows, the main display's). A run that did not
clear the course is marked not valid: its numbers are not comparable. With `resolution = dynamic` the report says so
under the settings: the render size changes with the load, so the frame rates are not of a fixed amount of work.

**Three runs.** The first compiles what the shader and pipeline caches did not have yet (on a machine that has played
the game, little; on a new install or after a driver update, a lot); the others play with it cached. The difference
between the first and the others is what compiling costs. The median of three is not moved by one run that differs (a
first run that compiled a lot, a background task); the range shows how much the runs differ. With `--runs 2` the
median is the average of the two, the first (with its compiles) included. The compiles column
counts the same in all: every program and pipeline the renderer builds, also those it finds in the caches; the cost of
the ones it did not find is in the frame times.

**The 30 fps mode.** On a machine that can't hold 60 fps, the runtime asks the game for its 30 fps mode, which plays
at full speed (`exec.c vk_pace_frame`); a run near the limit switches back and forth, so its runs can differ a lot
(the 30 fps column). To compare two builds, or on such a machine, `--no-pace` (`LARECOMP_PACE=0`, the report's
`30 fps mode switch: off` and `Benchmark options`) keeps the game in its 60 fps mode: every run does the same work, and
a machine that can't keep up shows it in the speed column. More runs (`--runs N`) narrow the median.

## The course

Super Mario 3D World style, made by `tools/bench_course.py`: meshes throughout, a perspective camera and many
framebuffer copies (about 11 a frame, against 1 in the 2-D styles), the style that is hardest on the GPU. The input
holds Right throughout (and Y, to run, in the long part; it jumps near the end, where the goal pole stands on a block):
nothing on the way can hurt the player, so the run does not depend on timing.

| Part | Updates | What |
|---|---|---|
| flat | 0-540 | standing 2 s, then walking on flat ground: the baseline |
| items | 540-720 | 10 coins and a Fire Flower: the first pickups |
| pipe in | 720-890 | into a pipe, the underground sub-area loaded, out of its pipe |
| busy | 890-1640 | a tunnel with 48 enemies (Goombas, Koopas, Ant Troopers) walking on its roof, out of reach (#106) |
| scroll | 1640-2520 | a long run under rows of coins and blocks, the screen scrolling fast (#85) |
| pipe out | 2520-2720 | into a pipe, back to the main area, out of its pipe |
| goal | 2720- | to the goal pole, the clear and the fanfare, to the end of the run |

The ranges were measured on the course with `RECOMP_PLAY_RECORD` (`player.csv`: where the player is at each update),
each the first update past a point, rounded up to 10: the coins' start at 540, the Fire Flower at 714, out of the first
pipe at 883, the tunnel's end at 1638, near the second pipe at 2511, past x 1072 out of it at 2720 (the goal pole at
2957). A new course or input is a new `VERSION` in the script, and the report shows it: numbers from two versions are
not comparable.

## Known limits

- Windows and Linux (Vulkan) only: the Metal renderer (macOS, iOS) does not record frames yet.
- The first run measures what the cache did not have on that machine, not a cold start: the benchmark does not empty
  the player's caches.
- The window's size and the settings change the numbers: compare reports with the same window, resolution and frame
  generation (the report lists them).
- A machine that cannot keep up plays in slow motion (the speed column): the course takes longer, but the parts are the
  same updates.
- Tested on one Windows machine so far.
