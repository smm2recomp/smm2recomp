"""Tests for the benchmark's course, runs and report (tools/bench_course.py, tools/bench.py, tools/bench_report.py;
docs/benchmark.md).
usage: make test-bench   (python3 tools/test_bench.py)"""

import contextlib
import io
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import bench  # noqa: E402
import bench_course  # noqa: E402
import bench_report  # noqa: E402

MS = 1_000_000


def record(frames, end="cleared", start=None, extra=()):
    """A frame record as runtime/bench.c writes it: frames are (ns, update, compiles, fbcopies, slow); extra: more
    "key: value" lines"""
    lines = ["# test", "version: test", f"end: {end}", "window: 1280x720", *extra]
    if start is not None:
        lines.append(f"course start: {start} (ns since 1970, the wall clock)")
    lines.append("frame,ns,update,compiles,fbcopies,slow")
    lines += [f"{i},{ns},{u},{c},{fb},{int(s)}" for i, (ns, u, c, fb, s) in enumerate(frames)]
    return "\n".join(lines) + "\n"


def write_runs(out, runs, launched=None, options=None):
    """runs: (folder, frames[, end]), each with a log and a save as tools/bench.py leaves them; the report's text and
    data"""
    bench_course.write(out)
    rows = []
    for name, frames, *end in runs:
        (out / name / "save").mkdir(parents=True)
        (out / name / "save" / "save.dat").write_text("a save")
        start = launched + 12_300_000_000 if launched else None
        (out / name / "frames.csv").write_text(record(frames, *end, start=start))
        (out / name / "smm2recomp.log").write_text("[vk] using Test GPU: driver T, id 1, version 1\n")
        rows.append({"record": str(out / name / "frames.csv"), "log": str(out / name / "smm2recomp.log"), "exit": 0,
                     "seconds": 140, "launched": launched})
    text = bench_report.write(out, out, rows, options)
    return text, json.loads((out / "benchmark-report.json").read_text())


class Stats(unittest.TestCase):
    def test_frame_times(self):
        self.assertEqual(bench_report.frame_times([16 * MS, 33 * MS, 50 * MS]), [16.0, 17.0, 17.0])

    def test_one_percent_low(self):
        times = [10.0] * 198 + [40.0, 50.0]  # 200 frames: the slowest 1% is the 2 slowest
        self.assertAlmostEqual(bench_report.one_percent_low(times), 1000 / 45)
        self.assertAlmostEqual(bench_report.one_percent_low([10.0] * 50 + [20.0]), 50.0)  # fewer than 100: the slowest
        self.assertAlmostEqual(bench_report.one_percent_low([10.0] * 101 + [30.0]), 1000 / 20)  # 102: 2 frames
        self.assertEqual(bench_report.one_percent_low([]), 0.0)

    def test_lows_and_p99(self):
        times = [10.0] * 1998 + [40.0, 60.0]  # 2000 frames: the slowest 0.1% is the 2 slowest
        self.assertAlmostEqual(bench_report.slow_low(times, 0.001), 1000 / 50)
        self.assertAlmostEqual(bench_report.slow_low([10.0] * 500 + [25.0], 0.001), 40.0)  # under 1000: 1 frame
        self.assertEqual(bench_report.percentile([float(i) for i in range(1, 101)], 99), 99.0)
        self.assertEqual(bench_report.percentile([float(i) for i in range(1, 201)], 99), 198.0)
        self.assertEqual(bench_report.percentile([5.0], 99), 5.0)
        self.assertEqual(bench_report.percentile([], 99), 0.0)

    def test_stats(self):
        # 60 frames of 1/60 s, one update each, then one frame of 100 ms; 3 compiles, 1 copy, the last 30 frames slow
        frames, ns = [], 0
        for i in range(61):
            ns += 100 * MS if i == 60 else MS * 1000 // 60
            frames.append((ns, i + 1, 3 if i > 10 else 0, 1, i >= 31))
        s = bench_report.stats(frames)
        self.assertEqual(s["frames"], 61)
        self.assertAlmostEqual(s["seconds"], 1.1, places=2)
        self.assertAlmostEqual(s["avg_fps"], 61 / 1.1, places=0)
        self.assertEqual(s["slowest_ms"], 100.0)
        self.assertEqual(s["low_1pct_fps"], 10.0)
        self.assertEqual((s["low_01pct_fps"], s["p99_ms"]), (10.0, 100.0))
        self.assertAlmostEqual(s["speed_pct"], 100 * 61 / 1.1 / 60, places=0)
        self.assertEqual((s["compiles"], s["fbcopies"]), (3, 1))
        self.assertAlmostEqual(s["mode30_pct"], 100 * 30 / 61, places=1)
        # a part: its counts and time from the frame before it
        part = bench_report.stats(frames[30:], frames[29])
        self.assertEqual((part["frames"], part["compiles"], part["fbcopies"]), (31, 0, 0))
        self.assertAlmostEqual(part["seconds"], 30 / 60 + 0.1, places=2)
        self.assertEqual(bench_report.stats([]), {"frames": 0})

    def test_parts(self):
        frames = [(i * MS, u, 0, 0, False) for i, u in enumerate([1, 1, 2, 5, 6, 9, 9, 12])]
        parts = [{"name": "a", "from": 0, "to": 5}, {"name": "b", "from": 5, "to": 9},
                 {"name": "c", "from": 9, "to": 10}]
        got = bench_report.split_parts(frames, parts)
        self.assertEqual([len(fs) for _, fs, _ in got], [3, 2, 3])  # (the last part runs to the end: update 12)
        self.assertIsNone(got[0][2])
        self.assertEqual(got[1][2], frames[2])

    def test_read_record(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "frames.csv"
            p.write_text(record([(5 * MS, 1, 0, 1, True), (9 * MS, 2, 4, 2, False)], end="the input ended", start=123))
            info, frames = bench_report.read_record(p)
            self.assertEqual(info["end"], "the input ended")
            self.assertEqual(info["window"], "1280x720")
            self.assertEqual(info["course start"], "123 (ns since 1970, the wall clock)")
            self.assertEqual([tuple(f)[:5] for f in frames], [(5 * MS, 1, 0, 1, True), (9 * MS, 2, 4, 2, False)])

    def test_report(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d)
            bench_course.write(out)
            frames = [(i * 20 * MS, i, i // 100, i, False) for i in range(1, 3001)]
            (out / "r1.csv").write_text(record(frames))
            (out / "r2.csv").write_text(record(frames[:500], end="the input ended before the course did"))
            log = out / "log.txt"
            log.write_text("[vk] gpu 0: Test GPU (api 1.3.250)\n"
                           "[vk] using Test GPU: driver TestDriver (1.0), id 5, version 0x10\n")
            runs = [{"record": str(out / "r1.csv"), "log": str(log), "exit": 0, "seconds": 70},
                    {"record": str(out / "r2.csv"), "log": str(log), "exit": 0, "seconds": 20},
                    {"record": str(out / "none.csv"), "log": str(log), "exit": "timeout", "seconds": 900}]
            text = bench_report.write(out, out, runs)
            rep = json.loads((out / "benchmark-report.json").read_text())
        self.assertEqual(rep["machine"]["gpu"], "Test GPU")
        self.assertEqual(rep["machine"]["vulkan"], "1.3.250")
        self.assertEqual([r["valid"] for r in rep["runs"]], [True, False, False])
        self.assertEqual(sum(p["frames"] for p in rep["runs"][0]["parts"]), 3000)
        self.assertEqual(rep["runs"][0]["whole"]["avg_fps"], 50.0)
        self.assertEqual(text.count("NOT A VALID RUN"), 2)
        self.assertIn("whole run", text)
        self.assertIn("load time unknown", text)

    def test_report_summary_load_zip(self):
        launched = 1_700_000_000 * 10**9
        frames = [(round((i + 1) * 40 * MS), i + 1, 0, i + 1, False) for i in range(3400)]
        with tempfile.TemporaryDirectory() as d:
            out = Path(d)
            text, rep = write_runs(out, [("run1", frames), ("run2", frames)], launched)
            with zipfile.ZipFile(out / "benchmark-report.zip") as z:
                names = sorted(z.namelist())
        self.assertTrue(rep["summary"].startswith("Benchmark: result course=3dworld version=1 runs=2 run=median "
                                                  "avg_fps=25.0 avg_fps_range=25.0-25.0 low1_fps=25.0 low01_fps=25.0 "
                                                  "p99_ms=40.0 max_ms=40.0 load_s=12.3 "))
        self.assertTrue(rep["summary"].endswith(" build=test"))
        self.assertTrue(text.startswith(rep["summary"] + "\n"))
        self.assertEqual([r["load_s"] for r in rep["runs"]], [12.3, 12.3])
        self.assertIn("loaded in 12.3 s", text)
        self.assertEqual(text.strip().splitlines()[-2:], ["To report it: drag benchmark-report.zip (in this folder) "
                         "into the issue. It holds the logs, which", "can show folder paths and your user name: look "
                         "through them first."])
        self.assertEqual(names, ["bench.json", "benchmark-report.json", "benchmark-report.txt", "run1/frames.csv",
                                 "run1/smm2recomp.log", "run2/frames.csv", "run2/smm2recomp.log"])  # (no saves)

    def test_report_dynamic_resolution_and_display(self):
        frames = [((i + 1) * 20 * MS, i + 1, 0, 0, False) for i in range(3000)]
        extra = ["internal resolution: 1440x810 at the end (setting: dynamic)",
                 "render size: min 960x540, max 1920x1080, average 1500x844 (the frames recorded)",
                 "display refresh: 144 Hz"]
        with tempfile.TemporaryDirectory() as d:
            out = Path(d)
            bench_course.write(out)
            (out / "r.csv").write_text(record(frames, extra=extra))
            (out / "fixed.csv").write_text(record(frames, extra=["internal resolution: 1920x1080 at the end "
                                                                 "(setting: match)"]))
            runs = [{"record": str(out / "r.csv"), "log": str(out / "none.log"), "exit": 0, "seconds": 70}]
            text = bench_report.write(out, out, runs)
            rep = json.loads((out / "benchmark-report.json").read_text())
            fixed = bench_report.text(bench_report.build(out, out, [dict(runs[0], record=str(out / "fixed.csv"))]))
        self.assertEqual(rep["machine"]["display_hz"], 144)
        self.assertNotIn("display refresh", rep["settings"])
        self.assertIn("Display              144 Hz", text)
        self.assertIn("Render size          min 960x540, max 1920x1080, average 1500x844", text)
        self.assertIn("Resolution is dynamic", text)
        self.assertNotIn("Resolution is dynamic", fixed)


    def test_median_and_range(self):
        # 3 valid runs at 20, 25 and 40 ms a frame (50, 40, 25 fps), the middle one with a slow last frame, and a 4th
        # that did not clear the course (left out)
        def frames(ms, last=None):
            fs, ns = [], 0
            for i in range(3400):
                ns += round((last if last and i == 3399 else ms) * MS)
                fs.append((ns, i + 1, 0, 0, False))
            return fs
        with tempfile.TemporaryDirectory() as d:
            out = Path(d)
            text, rep = write_runs(out, [("run1", frames(40)), ("run2", frames(20)), ("run3", frames(25, 100)),
                                         ("run4", frames(20)[:100], "the input ended")], 1_700_000_000 * 10**9)
        med, rng = rep["median"], rep["range"]
        self.assertEqual(med["runs"], [1, 2, 3])
        self.assertEqual(med["whole"]["avg_fps"], 40.0)
        self.assertEqual(rng["whole"]["avg_fps"], [25.0, 50.0])
        self.assertEqual(med["whole"]["slowest_ms"], 40.0)
        self.assertEqual(rng["whole"]["slowest_ms"], [20.0, 100.0])
        self.assertEqual(med["whole"]["p99_ms"], 25.0)
        self.assertEqual(med["load_s"], 12.3)
        self.assertEqual([p["name"] for p in med["parts"]], [p["name"] for p in rep["runs"][0]["parts"]])
        self.assertEqual(rng["parts"][0]["avg_fps"], [25.0, 50.0])
        self.assertEqual(rep["runs"][0]["whole"]["avg_fps"], 25.0)  # (each run's own numbers kept)
        # the report: the summary line from the median, the median and the range first, then each run
        self.assertIn(" run=median avg_fps=40.0 avg_fps_range=25.0-50.0 ", rep["summary"])
        self.assertLess(text.index("Median of runs 1, 2, 3"), text.index("Range of runs 1, 2, 3"))
        self.assertLess(text.index("Range of runs"), text.index("\nRun 1 ("))
        self.assertIn("25.0-50.0", text)
        self.assertIn("load time: median 12.3 s (12.3 - 12.3)", text)
        # 2 runs: the counts the lower middle one (no half frames), the rest the average of the two
        m, _ = bench_report.median_range([{**rep["runs"][0]["whole"], "frames": 3401, "compiles": 3},
                                          {**rep["runs"][1]["whole"], "frames": 3400, "compiles": 4}])
        self.assertEqual((m["frames"], m["compiles"], m["avg_fps"]), (3400, 3, 37.5))
        # a part no valid run has frames in: "-" in both tables
        short = [((i + 1) * 20 * MS, i + 1, 0, 0, False) for i in range(2000)]  # (the input ends before the goal)
        with tempfile.TemporaryDirectory() as d:
            text2, rep2 = write_runs(Path(d), [("run1", short), ("run2", short)])
        self.assertEqual(rep2["median"]["parts"][-1], {"name": "goal"})
        self.assertEqual(rep2["range"]["parts"][-1], {"name": "goal"})
        self.assertEqual(sum(1 for line in text2.splitlines() if line.split()[:1] == ["goal"]), 4)
        # a part no run has frames in: no numbers
        self.assertEqual(bench_report.median_range([{"frames": 0}, {"frames": 0}]), ({}, {}))

    def test_one_run_no_median(self):
        frames = [((i + 1) * 20 * MS, i + 1, 0, 0, False) for i in range(3400)]
        with tempfile.TemporaryDirectory() as d:
            text, rep = write_runs(Path(d), [("run1", frames)])
        self.assertNotIn("median", rep)
        self.assertNotIn("range", rep)
        self.assertIn(" run=1 avg_fps=50.0 low1_fps=", rep["summary"])
        self.assertNotIn("Median", text)


class Runs(unittest.TestCase):
    def run_env(self, root=None, out=None, **kw):
        """The environment run_once starts the game with (the game not started)."""
        seen = {}

        class Game:
            def __init__(self, args, env, **_):
                seen.update(env)

            def wait(self, timeout=None):
                return 0
        real = bench.subprocess.Popen
        bench.subprocess.Popen = Game
        try:
            with tempfile.TemporaryDirectory() as d:
                bench.run_once(1, Path(d) / "smm2recomp.exe", root or Path(d), out or Path(d), 60, **kw)
        finally:
            bench.subprocess.Popen = real
        return seen

    def test_no_pace(self):
        self.assertEqual(self.run_env(pace=False)["LARECOMP_PACE"], "0")
        self.assertEqual(self.run_env().get("LARECOMP_PACE"), bench.os.environ.get("LARECOMP_PACE"))  # (as it was)

    def test_run_in_title(self):
        self.assertEqual(self.run_env(runs=3)["RECOMP_BENCH_RUN"], "1/3")  # (runtime/bench.c bench_title)

    def test_settings_copies(self):
        with tempfile.TemporaryDirectory() as d:
            root, out = Path(d) / "game", Path(d) / "bench"
            root.mkdir()
            (root / "smm2.ini").write_text("resolution = match\n")
            (root / "smm2mods.ini").write_text("server = https://example.invalid\n")
            env = self.run_env(root, out)
            self.assertEqual(env["LARECOMP_SETTINGS"], str(out / "run1" / "smm2.ini"))
            self.assertEqual(env["RECOMP_MOD_INI"], str(out / "run1" / "smm2mods.ini"))
            self.assertEqual((out / "run1" / "smm2.ini").read_text(), "resolution = match\n")
            self.assertEqual((out / "run1" / "smm2mods.ini").read_text(), "server = https://example.invalid\n")
            # none: the game's defaults, and what it writes goes to the run's folder
            (root / "smm2mods.ini").unlink()
            env = self.run_env(root, Path(d) / "bench2")
            self.assertEqual(env["RECOMP_MOD_INI"], str(Path(d) / "bench2" / "run1" / "smm2mods.ini"))
            self.assertFalse((Path(d) / "bench2" / "run1" / "smm2mods.ini").exists())
            # a settings file named in the environment (relative: from the data folder) is the one copied
            (root / "fixed.ini").write_text("resolution = 50%\n")
            real = bench.os.environ.get("LARECOMP_SETTINGS")
            bench.os.environ["LARECOMP_SETTINGS"] = "fixed.ini"
            try:
                env = self.run_env(root, Path(d) / "bench3")
            finally:
                if real is None:
                    del bench.os.environ["LARECOMP_SETTINGS"]
                else:
                    bench.os.environ["LARECOMP_SETTINGS"] = real
            self.assertEqual((Path(d) / "bench3" / "run1" / "smm2.ini").read_text(), "resolution = 50%\n")
            self.assertEqual((root / "smm2.ini").read_text(), "resolution = match\n")

    def test_remove_copies(self):
        with tempfile.TemporaryDirectory() as d:
            out, player = Path(d) / "bench", Path(d) / "game"
            (player / "save").mkdir(parents=True)
            (player / "save" / "save.dat").write_text("the player's")
            (player / "smm2mods.ini").write_text("token = theirs\n")
            runs = []
            for n in (1, 2):
                (out / f"run{n}" / "save").mkdir(parents=True)
                (out / f"run{n}" / "save" / "save.dat").write_text("a copy")
                (out / f"run{n}" / "smm2mods.ini").write_text("token = a copy\n")
                (out / f"run{n}" / "smm2.ini").write_text("")
                (out / f"run{n}" / "frames.csv").write_text("")
                runs.append({"log": str(out / f"run{n}" / "smm2recomp.log")})
            runs.append({"log": str(player / "smm2recomp.log")})  # (not in the benchmark's folder: left alone)
            junction = out / "run3"  # (a junction to the player's folder: left alone)
            made = subprocess.run(["cmd", "/c", "mklink", "/J", str(junction), str(player)], capture_output=True) \
                if sys.platform == "win32" else None
            if made is None or made.returncode:
                try:
                    os.symlink(player, junction, target_is_directory=True)
                except OSError:
                    pass
            runs.append({"log": str(junction / "smm2recomp.log")})
            bench.remove_copies(out, player, runs)
            for n in (1, 2):
                self.assertFalse((out / f"run{n}" / "save").exists() or (out / f"run{n}" / "smm2mods.ini").exists())
                self.assertTrue((out / f"run{n}" / "frames.csv").exists() and (out / f"run{n}" / "smm2.ini").exists())
            self.assertEqual((player / "save" / "save.dat").read_text(), "the player's")
            self.assertEqual((player / "smm2mods.ini").read_text(), "token = theirs\n")
            # the player's own saves, even inside the benchmark's folder: never
            self.assertFalse(bench.own_copy(out, out / "run1", out / "run1" / "save"))
            (out / "run1" / "save").mkdir()
            self.assertFalse(bench.own_copy(out, out / "run1", out / "run1" / "save"))
            self.assertTrue(bench.own_copy(out, player, out / "run1" / "save"))
            if junction.is_symlink():
                junction.unlink()  # (the link only)
            elif junction.exists():
                os.rmdir(junction)  # (the junction only)

    def test_remove_copies_failing(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d)
            (out / "run1" / "save").mkdir(parents=True)
            (out / "run2" / "save").mkdir(parents=True)
            real = bench.shutil.rmtree
            calls = []

            def rmtree(p, *a, **k):
                calls.append(Path(p).parent.name)
                if Path(p).parent.name == "run1":
                    raise PermissionError(13, "in use")
                real(p, *a, **k)
            bench.shutil.rmtree = rmtree
            try:
                with contextlib.redirect_stdout(io.StringIO()) as said:
                    bench.remove_copies(out, out / "game", [{"log": str(out / f"run{n}" / "x.log")} for n in (1, 2)])
            finally:
                bench.shutil.rmtree = real
        self.assertEqual(calls, ["run1", "run2"])  # (the next one all the same)
        self.assertIn("Could not remove", said.getvalue())
        self.assertIn("in use", said.getvalue())

    def test_stale_save_cleared(self):
        with tempfile.TemporaryDirectory() as d:
            root, out = Path(d) / "game", Path(d) / "bench"
            (root / "save").mkdir(parents=True)
            (root / "save" / "new.dat").write_text("now")
            (out / "run1" / "save").mkdir(parents=True)
            (out / "run1" / "save" / "old.dat").write_text("from a --keep-saves run")
            self.run_env(root, out)
            self.assertEqual(sorted(x.name for x in (out / "run1" / "save").iterdir()), ["new.dat"])

    def test_options_in_report(self):
        frames = [((i + 1) * 20 * MS, i + 1, 0, 0, False) for i in range(3400)]
        with tempfile.TemporaryDirectory() as d:
            text, rep = write_runs(Path(d), [("run1", frames)], options="--runs 1 --no-pace")
            plain, _ = write_runs(Path(d) / "plain", [("run1", frames)])
        self.assertEqual(rep["options"], "--runs 1 --no-pace")
        self.assertIn("Settings\n  Benchmark options    --runs 1 --no-pace\n", text)
        self.assertNotIn("Benchmark options", plain)


class Course(unittest.TestCase):
    def test_same_every_time(self):
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            ia, ib = bench_course.write(Path(a)), bench_course.write(Path(b))
            for name in ("course.dat", "bench.pad", "bench.json"):
                self.assertEqual((Path(a) / name).read_bytes(), (Path(b) / name).read_bytes(), name)
        self.assertEqual(ia, ib)

    def test_course_file(self):
        data = bench_course.course_file(bench_course.build())
        self.assertEqual(len(data), 0x10 + 0x5BFC0)
        version, size, zero, crc, magic = struct.unpack_from("<IHHI4s", data)
        self.assertEqual((version, size, zero, magic), (1, 0x10, 0, b"SCDL"))
        self.assertEqual(crc, zlib.crc32(data[0x10:]))
        self.assertEqual(data[0x10 + 0xF1:0x10 + 0xF3], b"3W")
        for off in bench_course.AREA_OFFSETS:
            objects, = struct.unpack_from("<i", data, 0x10 + off + 0x1C)
            ground, = struct.unpack_from("<i", data, 0x10 + off + 0x3C)
            self.assertTrue(0 < objects <= bench_course.OBJECTS_MAX and 0 < ground <= bench_course.GROUND_MAX)

    def test_parts_cover_the_script(self):
        parts = bench_course.PARTS
        self.assertEqual(parts[0][2], 0)
        for (_, _, _, end), (_, _, start, _) in zip(parts, parts[1:]):
            self.assertEqual(end, start)
        self.assertEqual(parts[-1][3], sum(n for n, _ in bench_course.SCRIPT))
        script = bench_course.pad_script().splitlines()
        self.assertEqual(len(script), 1 + len(bench_course.SCRIPT))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]] + [a for a in sys.argv[1:] if a != "-q"], verbosity=1 if "-q" in sys.argv else 2)
