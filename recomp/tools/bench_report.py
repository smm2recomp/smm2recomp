"""The benchmark's report (smm2recompBenchmark, recomp/docs/benchmark.md): from each run's frame record (RECOMP_BENCH,
runtime/bench.c) and log, and the course's parts (tools/bench_course.py's bench.json), benchmark-report.txt to read,
benchmark-report.json to process and benchmark-report.zip to attach to an issue. The Python standard library only (it
runs from a player package's python/).

    python -I tools/bench_report.py <benchmark folder>     # (tools/bench.py runs it after the runs)

Per part of the course and for the whole run, each run's own and, with 2 or more valid runs, first the median of
the runs and their range (lowest - highest):
  frames      frames presented
  avg fps     frames / the time they took
  1% low      the frame rate of the slowest 1% of frames (their average frame time; at least one frame)
  0.1% low    the same for the slowest 0.1%
  p99 ms      the 99th percentile frame time (99% of frames take at most this)
  slowest     the longest frame, ms
  speed       the game's own progress against time: player updates per second / 60 (100% = the game's full speed,
              below it the game plays in slow motion)
  30 fps      the share of frames while the runtime asks the game for its 30 fps mode (runtime/nvn/vulkan/exec.c
              vk_pace_frame: frames that don't fit 60 fps)
  compiles    shader programs and pipelines the renderer built while the part played (from the caches or not: a
              slow one shows as a slow frame); fbcopy: framebuffer copies (#106)
"""

from __future__ import annotations

import json
import math
import os
import platform
import re
import statistics
import subprocess
import sys
import zipfile
from pathlib import Path


def read_record(path: Path) -> tuple[dict, list[tuple[int, int, int, int, bool]]]:
    """A run's frame record: its "key: value" lines, and per frame (ns, update, compiles, fbcopies, slow)."""
    info, frames, header = {}, [], True
    for line in path.read_text(errors="replace").splitlines():
        if header:
            if line.startswith("frame,"):
                header = False
            elif ": " in line and not line.startswith("#"):
                k, v = line.split(": ", 1)
                info[k] = v
            continue
        f = line.split(",")
        if len(f) == 6:
            frames.append((int(f[1]), int(f[2]), int(f[3]), int(f[4]), f[5] == "1"))
    return info, frames


def frame_times(ns: list[int]) -> list[float]:
    """Each frame's time in ms (the record's ns are since the present before the first frame)."""
    return [(b - a) / 1e6 for a, b in zip([0] + ns[:-1], ns)]


def slow_low(times_ms: list[float], share: float) -> float:
    """The frame rate of the slowest share of frames: 1000 / their average frame time (at least the slowest one)."""
    if not times_ms:
        return 0.0
    k = max(1, math.ceil(len(times_ms) * share))
    slow = sorted(times_ms, reverse=True)[:k]
    return 1000.0 * k / sum(slow) if sum(slow) > 0 else 0.0


def one_percent_low(times_ms: list[float]) -> float:
    """The frame rate of the slowest 1% of frames (the slowest frame alone when there are fewer than 100)."""
    return slow_low(times_ms, 0.01)


def percentile(times_ms: list[float], p: float) -> float:
    """The p-th percentile frame time (nearest rank: p% of frames take at most this)."""
    if not times_ms:
        return 0.0
    s = sorted(times_ms)
    return s[max(0, math.ceil(len(s) * p / 100) - 1)]


def stats(frames: list[tuple], before: tuple | None = None) -> dict:
    """Numbers for a run of consecutive frames; `before` is the frame before them (counts are cumulative)."""
    if not frames:
        return {"frames": 0}
    ns = [f[0] for f in frames]
    t0 = before[0] if before else 0
    times = frame_times([n - t0 for n in ns])
    total = sum(times)
    u0 = before[1] if before else 0
    c0, fb0 = (before[2], before[3]) if before else (0, 0)
    return {
        "frames": len(frames),
        "seconds": round(total / 1000, 3),
        "avg_fps": round(1000 * len(frames) / total, 1) if total else 0.0,
        "low_1pct_fps": round(one_percent_low(times), 1),
        "low_01pct_fps": round(slow_low(times, 0.001), 1),
        "p99_ms": round(percentile(times, 99), 1),
        "slowest_ms": round(max(times), 1),
        "speed_pct": round(100 * (frames[-1][1] - u0) / (total / 1000) / 60, 1) if total else 0.0,
        "mode30_pct": round(100 * sum(1 for f in frames if f[4]) / len(frames), 1),
        "compiles": frames[-1][2] - c0,
        "fbcopies": frames[-1][3] - fb0,
    }


def split_parts(frames: list[tuple], parts: list[dict]) -> list[tuple[dict, list[tuple], tuple | None]]:
    """The frames of each part (by the update a frame shows: from <= update < to; the last part runs to the end),
    each with the frame before it."""
    out = []
    for i, p in enumerate(parts):
        last = i == len(parts) - 1
        idx = [k for k, f in enumerate(frames) if f[1] >= p["from"] and (last or f[1] < p["to"])]
        out.append((p, [frames[k] for k in idx], frames[idx[0] - 1] if idx and idx[0] > 0 else None))
    return out


# ---- the machine

def cpu_name() -> str:
    try:
        if sys.platform == "win32":
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as k:
                return winreg.QueryValueEx(k, "ProcessorNameString")[0].strip()
        if sys.platform == "darwin":
            return subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True,
                                  text=True).stdout.strip()
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except Exception:
        pass
    return platform.processor() or "unknown"


def ram_gb() -> float | None:
    try:
        if sys.platform == "win32":
            import ctypes

            class MemoryStatus(ctypes.Structure):
                _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong), ("total", ctypes.c_ulonglong),
                            ("avail", ctypes.c_ulonglong), ("page_total", ctypes.c_ulonglong),
                            ("page_avail", ctypes.c_ulonglong), ("virt_total", ctypes.c_ulonglong),
                            ("virt_avail", ctypes.c_ulonglong), ("ext", ctypes.c_ulonglong)]
            m = MemoryStatus()
            m.length = ctypes.sizeof(m)
            if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)):
                return round(m.total / 2**30, 1)
        elif sys.platform == "darwin":
            out = subprocess.run(["sysctl", "-n", "hw.memsize"], capture_output=True, text=True).stdout
            return round(int(out) / 2**30, 1)
        else:
            return round(os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") / 2**30, 1)
    except Exception:
        pass
    return None


def display_hz() -> int | None:
    """The main display's refresh rate (Windows), for a run whose record has none (the game's own: display refresh)."""
    try:
        if sys.platform == "win32":
            import ctypes
            dc = ctypes.windll.user32.GetDC(None)
            hz = ctypes.windll.gdi32.GetDeviceCaps(dc, 116)  # (VREFRESH)
            ctypes.windll.user32.ReleaseDC(None, dc)
            return hz if hz > 1 else None
    except Exception:
        pass
    return None


def os_name() -> str:
    if sys.platform == "win32":
        return f"Windows {platform.version()}"
    if sys.platform == "darwin":
        return f"macOS {platform.mac_ver()[0]}"
    try:
        for line in Path("/etc/os-release").read_text().splitlines():
            if line.startswith("PRETTY_NAME="):
                return f"{line.split('=', 1)[1].strip(chr(34))} (Linux {platform.release()})"
    except OSError:
        pass
    return f"{platform.system()} {platform.release()}"


def gpu_from_log(log: str) -> dict:
    """The GPU the run used, from the runtime's log (runtime/nvn/vulkan/device.c)."""
    out = {}
    m = re.search(r"^\[vk\] using (.+?): driver (.+?), id \d+, version (\S+)$", log, re.M)
    if m:
        out["gpu"], out["driver"], out["driver_version"] = m.group(1), m.group(2), m.group(3)
        api = re.search(r"^\[vk\] gpu \d+: " + re.escape(m.group(1)) + r" \(api ([\d.]+)\)$", log, re.M)
        if api:
            out["vulkan"] = api.group(1)
    return out


def game_code(root: Path) -> str:
    """Which game code the player's set-up library is (extracted/smm2game.*.id: its id and CPU level)."""
    for name in ("smm2game.dll.id", "smm2game.so.id", "smm2game.dylib.id"):
        p = root / "extracted" / name
        if p.exists():
            f = p.read_text().split()
            level = f[1] if len(f) > 1 else "x86-64-v3"
            return {"x86-64-v3": "x86-64-v3 (AVX2)", "x86-64-v2": "x86-64-v2 (baseline, no AVX2)"}.get(level, level)
    return "unknown"


# ---- the report

COLUMNS = [("frames", "frames", "{}"), ("avg_fps", "avg fps", "{:.1f}"), ("low_1pct_fps", "1% low", "{:.1f}"),
           ("low_01pct_fps", "0.1% low", "{:.1f}"), ("p99_ms", "p99 ms", "{:.1f}"),
           ("slowest_ms", "slowest ms", "{:.1f}"), ("speed_pct", "speed", "{:.0f}%"),
           ("mode30_pct", "30 fps", "{:.0f}%"), ("compiles", "compiles", "{}"), ("fbcopies", "fbcopy", "{}")]


def table(rows: list[tuple[str, dict]], columns: list[tuple] = COLUMNS) -> list[str]:
    head = ["part"] + [c[1] for c in columns]
    body = [[name] + ([fmt.format(s[key]) for key, _, fmt in columns] if s.get("frames") else ["-"] * len(columns))
            for name, s in rows]
    widths = [max(len(r[i]) for r in [head] + body) for i in range(len(head))]
    line = lambda r: "  " + "  ".join(c.ljust(widths[0]) if i == 0 else c.rjust(widths[i]) for i, c in enumerate(r))
    return [line(head)] + [line(r) for r in body]


RANGE_COLUMNS = [(key, name, fmt) for key, name, fmt in COLUMNS if key not in ("frames", "compiles", "fbcopies")]


def range_table(rows: list[tuple[str, dict]]) -> list[str]:
    """The ranges ([lowest, highest] per number) as a table like the runs' own."""
    cols = [(key, name, "{}") for key, name, _ in RANGE_COLUMNS]
    cells = [(name, {"frames": "avg_fps" in g, **{key: f"{fmt.format(g[key][0])}-{fmt.format(g[key][1])}"
                                         for key, _, fmt in RANGE_COLUMNS if key in g}}) for name, g in rows]
    return table(cells, cols)


def build(folder: Path, root: Path, runs: list[dict], options: str | None = None) -> dict:
    """The report's data: runs = [{"record": path, "log": path, "exit": code or "timeout", "seconds": wall time,
    "launched": the wall clock in ns when it was started}]; options: the benchmark's own (tools/bench.py)."""
    course = json.loads((folder / "bench.json").read_text())
    machine = {"cpu": cpu_name(), "game_code": game_code(root), "ram_gb": ram_gb(), "os": os_name(),
               "display_hz": display_hz()}
    out_runs, settings, hz_game = [], {}, False
    for n, r in enumerate(runs, 1):
        rec, log = Path(r["record"]), Path(r["log"])
        log_text = log.read_text(errors="replace") if log.exists() else ""
        if not machine.get("gpu"):
            machine.update(gpu_from_log(log_text))
        info, frames = read_record(rec) if rec.exists() else ({}, [])
        if info and not settings:
            settings = {k: v for k, v in info.items()
                        if k not in ("version", "end", "course start", "display refresh")}
            machine["smm2recomp"] = info.get("version", "unknown")
        hz = re.match(r"\d+", info.get("display refresh", ""))
        if hz and not hz_game:  # (the game window's display, from SDL: runtime/bench.c; any OS)
            machine["display_hz"], hz_game = int(hz.group()), True
        ok = info.get("end") == "cleared" and r["exit"] == 0
        start = re.match(r"-?\d+", info.get("course start", ""))
        load = round((int(start.group()) - r["launched"]) / 1e9, 1) if start and r.get("launched") else None
        parts = [{"name": p["name"], **stats(fs, before)} for p, fs, before in split_parts(frames, course["parts"])]
        out_runs.append({"run": n, "exit": r["exit"],
                         "end": info.get("end", "no record (the run did not reach the course, or was stopped)"),
                         "valid": ok, "wall_seconds": r.get("seconds"), "load_s": load, "parts": parts,
                         "whole": stats(frames), "log": log.name, "record": rec.name})
    rep = {"benchmark": course["version"], "course": course.get("name", "course"), "course_sha256": course["sha256"],
           "machine": machine, "settings": settings, "runs": out_runs}
    if options:
        rep["options"] = options
    med, rng = medians(rep)
    if med:
        rep["median"], rep["range"] = med, rng
    rep["summary"] = summary(rep)
    return rep


def reference(rep: dict) -> dict | None:
    """The run the numbers are quoted from: the last valid one (the caches warmest)."""
    valid = [r for r in rep["runs"] if r["valid"]]
    return valid[-1] if valid else None


def median_runs(rep: dict) -> list[dict]:
    """The runs the median is of: the valid ones, when there are 2 or more (else none: the reference run alone)."""
    valid = [r for r in rep["runs"] if r["valid"] and r["whole"].get("frames")]
    return valid if len(valid) >= 2 else []


def median_range(stat_list: list[dict]) -> tuple[dict, dict]:
    """Per number of COLUMNS: the median of the runs' values (for the counts, of an even number of runs, the lower
    middle one: a whole number), and their range [lowest, highest]."""
    med, rng = {}, {}
    for key, _, fmt in COLUMNS:
        v = [s[key] for s in stat_list if s.get("frames")]
        if v:
            med[key] = statistics.median_low(v) if fmt == "{}" else round(statistics.median(v), 1)
            rng[key] = [min(v), max(v)]
    return med, rng


def medians(rep: dict) -> tuple[dict | None, dict | None]:
    """With 2 or more valid runs, "median": each part's and the whole run's numbers, the median of the runs (and the
    load time's), and "range": the lowest and the highest of each."""
    runs = median_runs(rep)
    if not runs:
        return None, None
    med = {"runs": [r["run"] for r in runs], "parts": [], "whole": {}}
    rng = {"runs": med["runs"], "parts": [], "whole": {}}
    for i, p in enumerate(runs[0]["parts"]):
        m, g = median_range([r["parts"][i] for r in runs])
        med["parts"].append({"name": p["name"], **m})
        rng["parts"].append({"name": p["name"], **g})
    med["whole"], rng["whole"] = median_range([r["whole"] for r in runs])
    loads = [r["load_s"] for r in runs if r["load_s"] is not None]
    med["load_s"] = round(statistics.median(loads), 1) if loads else None
    rng["load_s"] = [min(loads), max(loads)] if loads else None
    return med, rng


def summary(rep: dict) -> str:
    """One line to grep (docs/benchmark.md "The summary line"): the median of the valid runs, when there are 2 or more
    (with the range of the avg fps), else the reference run."""
    med = rep.get("median")
    ref = reference(rep)
    src = med or ref
    w = src["whole"] if src else {}
    v = lambda key: "-" if w.get(key) is None else w[key]
    load = "-" if not src or src["load_s"] is None else src["load_s"]
    run = "median" if med else ref["run"] if ref else "-"
    spread = ""
    if med:
        lo, hi = rep["range"]["whole"]["avg_fps"]
        spread = f" avg_fps_range={lo}-{hi}"
    return (f"Benchmark: result course={rep['course']} version={rep['benchmark']} runs={len(rep['runs'])}"
            f" run={run} avg_fps={v('avg_fps')}{spread} low1_fps={v('low_1pct_fps')}"
            f" low01_fps={v('low_01pct_fps')} p99_ms={v('p99_ms')} max_ms={v('slowest_ms')} load_s={load}"
            f" build={rep['machine'].get('smm2recomp', 'unknown')}")


def dynamic(rep: dict) -> bool:
    """The run's resolution setting is dynamic (runtime/nvn/output_scale.c): the render size changes with the load."""
    return rep["settings"].get("internal resolution", "").endswith("(setting: dynamic)")


def text(rep: dict) -> str:
    m = rep["machine"]
    gpu = m.get("gpu", "unknown")
    if m.get("driver"):
        gpu += f", driver {m['driver']} {m.get('driver_version', '')}".rstrip()
    lines = [
        rep["summary"],
        "",
        "smm2recomp benchmark report",
        "===========================",
        f"Benchmark course version {rep['benchmark']} (the same course and input on every machine:"
        f" course.dat {rep['course_sha256']['course.dat'][:16]}, bench.pad {rep['course_sha256']['bench.pad'][:16]})",
        "",
        "Machine",
        f"  CPU                  {m['cpu']}",
        f"  Game code            {m['game_code']}",
        f"  GPU                  {gpu}",
        f"  Vulkan               {m.get('vulkan', 'unknown')}",
        f"  RAM                  {m['ram_gb']} GB" if m.get("ram_gb") else "  RAM                  unknown",
        f"  OS                   {m['os']}",
        f"  Display              {m['display_hz']} Hz" if m.get("display_hz") else "  Display              unknown",
        f"  smm2recomp           {m.get('smm2recomp', 'unknown')}",
        "",
        "Settings",
    ]
    if rep.get("options"):
        lines += [f"  {'Benchmark options':<20} {rep['options']}"]
    lines += [f"  {k[:1].upper() + k[1:]:<20} {v}" for k, v in rep["settings"].items()]
    if dynamic(rep):
        lines += ["  ** Resolution is dynamic: the render size follows the GPU's load (Render size above), so these",
                  "     frame rates are not of a fixed amount of work. To compare, set a fixed resolution. **"]
    if rep.get("median"):
        med, rng = rep["median"], rep["range"]
        runs = ", ".join(map(str, med["runs"]))
        load = f"  load time: median {med['load_s']} s ({rng['load_s'][0]} - {rng['load_s'][1]})" \
            if med["load_s"] is not None else "  load time unknown"
        lines += ["", f"Median of runs {runs} (the valid ones; each run in full below)", load]
        lines += table([(p["name"], p) for p in med["parts"]] + [("whole run", med["whole"])])
        lines += ["", f"Range of runs {runs}: the lowest - the highest"]
        lines += range_table([(p["name"], p) for p in rng["parts"]] + [("whole run", rng["whole"])])
    for r in rep["runs"]:
        what = "the first: what the caches did not have yet is compiled as it comes" if r["run"] == 1 \
            else "with the caches as the runs before it left them"
        lines += ["", f"Run {r['run']} ({what})",
                  f"  ended: {r['end']}, exit {r['exit']}" + ("" if r["valid"] else "  ** NOT A VALID RUN: the course "
                                                               "was not cleared; compare no numbers from it **"),
                  f"  loaded in {r['load_s']} s (the start to the course's first update; the intro skipped)"
                  if r["load_s"] is not None else "  load time unknown"]
        lines += table([(p["name"], p) for p in r["parts"]] + [("whole run", r["whole"])])
    lines += ["",
              "avg fps: frames / their time. 1% low, 0.1% low: the frame rate of the slowest 1%, 0.1% of frames.",
              "p99: 99% of frames take at most this. speed: the game's progress (player updates per second / 60;",
              "100% = full speed, less is slow motion). 30 fps: frames while the runtime asks for the game's 30 fps",
              "mode. compiles: programs and pipelines built. fbcopy: framebuffer copies.",
              *(["Median: each number's median over the valid runs on its own (a row's numbers can come from",
                 "different runs)."] if rep.get("median") else []),
              "Logs: run*/smm2recomp.log; every frame: run*/frames.csv (recomp/docs/benchmark.md).",
              "To report it: drag benchmark-report.zip (in this folder) into the issue. It holds the logs, which",
              "can show folder paths and your user name: look through them first."]
    return "\n".join(lines) + "\n"


def zip_report(folder: Path, runs: list[dict]) -> Path:
    """benchmark-report.zip: the report, the course's parts and each run's log and frames - no saves, nothing of the
    game, no paths of the player's beyond what the logs show."""
    out = folder / "benchmark-report.zip"
    names = ["benchmark-report.txt", "benchmark-report.json", "bench.json"]
    for r in runs:
        for p in (Path(r["log"]), Path(r["record"])):
            if p.exists() and p.is_relative_to(folder):
                names.append(p.relative_to(folder).as_posix())
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name in dict.fromkeys(names):  # (once each)
            if (folder / name).is_file():
                z.write(folder / name, name)
    return out


def write(folder: Path, root: Path, runs: list[dict], options: str | None = None) -> str:
    rep = build(folder, root, runs, options)
    (folder / "benchmark-report.json").write_text(json.dumps(rep, indent=1) + "\n")
    t = text(rep)
    (folder / "benchmark-report.txt").write_text(t, encoding="utf-8")
    zip_report(folder, runs)
    return t


def main() -> int:
    folder = Path(sys.argv[1])
    runs = json.loads((folder / "runs.json").read_text())
    print(write(folder, Path(runs["root"]), runs["runs"], runs.get("options")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
