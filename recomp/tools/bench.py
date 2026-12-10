"""smm2recompBenchmark (recomp/docs/benchmark.md): the same course, played the same way, on any machine, and a report.

    smm2recompBenchmark.exe [--runs N] [--out DIR] [--timeout S] [--no-pace] [--keep-saves]
    python -I tools/bench.py --exe <smm2recomp> [options as above]   (what the .exe runs)

It writes the benchmark's course and input (tools/bench_course.py: nothing of the game), plays it N times (3 by
default: the first compiles the shaders this machine had not compiled yet, the others play with them cached) with
the direct boot and the pad script (RECOMP_BOOT_COURSE, RECOMP_PAD_SCRIPT), each run recording every frame
(RECOMP_BENCH, runtime/bench.c), and writes benchmark-report.txt, .json and .zip (tools/bench_report.py) with each
run's log and frames, into <data folder>/benchmark/<date-time> unless --out says otherwise.

Each run plays on a copy of the saves (LARECOMP_SAVE_DIR), removed with the run's copy of smm2mods.ini when the
report is written (--keep-saves keeps them): the player's own are never written. The settings are the player's own,
from a copy in run<n>/ (LARECOMP_SETTINGS, RECOMP_MOD_INI): the game never writes theirs. The shader and pipeline
caches are the player's (cache/): the runs add to them, as playing does. Nothing goes online: no update check, the
course server a closed loopback port, no account. A run that is not over after --timeout seconds (default 900) is
stopped, with every process it started.
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import bench_course  # noqa: E402
import bench_report  # noqa: E402


def data_root(exe: Path) -> Path:
    """The folder the game keeps its files in (runtime/paths.h, in the same order)."""
    # The same choice as runtime/paths.c rt_paths_init (its log says "[paths] data: ..."): change both together
    env = os.environ.get("LARECOMP_DATA_ROOT")
    if env:
        return Path(env)
    if (Path.cwd() / "extracted").is_dir():
        return Path.cwd()
    if sys.platform == "win32":
        return exe.parent
    if sys.platform == "darwin":
        return Path.home() / "Library/Application Support/org.smcraft.smm2recomp"
    xdg = os.environ.get("XDG_DATA_HOME", "")
    return Path(xdg if xdg.startswith("/") else Path.home() / ".local/share") / exe.stem


def game_running(exe: Path) -> bool:
    if sys.platform != "win32":
        return False
    out = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {exe.name}", "/NH"], capture_output=True, text=True)
    return exe.name.lower() in out.stdout.lower()


def stop(p: subprocess.Popen) -> None:
    """Ends the run and everything it started."""
    if sys.platform == "win32":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)
    else:
        try:
            os.killpg(p.pid, 9)
        except OSError:
            p.kill()
    try:
        p.wait(30)
    except subprocess.TimeoutExpired:
        pass


# Inherited settings left out of a run's environment: those that would take it online - the virtual LAN's relay
# (runtime/net/vlan.c), the built-in server at boot (runtime/net/embed_server.c), the Nextendo sign-in at start (the
# browser: runtime/ui/online_rows.mm), an OpenCourse World config and its preload test (games/smm2/mods/ocw.c) - and
# a local Nextendo test server (RECOMP_NEXTENDO_API takes only a local address): none of them is what a run measures
ONLINE_ENV = ("LARECOMP_LAN_RELAY", "LARECOMP_LAN_ROOM", "LARECOMP_LAN_SLOT", "RECOMP_EMBED_SERVER",
              "RECOMP_NEXTENDO_SIGN_IN", "RECOMP_NEXTENDO_API", "RECOMP_OCW_CONFIG", "RECOMP_MOD_PRELOAD_TEST_OCW")


def run_once(n: int, exe: Path, root: Path, out: Path, timeout: int, pace: bool = True, runs: int = 1) -> dict:
    d = out / f"run{n}"
    d.mkdir(parents=True, exist_ok=True)
    save = d / "save"
    if own_copy(out, root, save):  # (left by an earlier run with --keep-saves: not mixed with this one's)
        shutil.rmtree(save)
    if (root / "save").is_dir():
        shutil.copytree(root / "save", save, dirs_exist_ok=True)
    else:
        save.mkdir(exist_ok=True)
    env = {k: v for k, v in os.environ.items() if k.upper() not in ONLINE_ENV}
    # The settings files, the game's (runtime/settings.c) and the mods' (games/smm2/mods/settings.c): a copy each,
    # which the game reads and writes instead of the player's
    for var, name in (("LARECOMP_SETTINGS", "smm2.ini"), ("RECOMP_MOD_INI", "smm2mods.ini")):
        src = root / (env.get(var) or name)  # (a relative path: from the data folder, the game's starting folder)
        if src.is_file():
            shutil.copy2(src, d / name)
        env[var] = str(d / name)
    env.update({
        "RECOMP_BOOT_COURSE": str(out / "course.dat"),
        "RECOMP_PAD_SCRIPT": str(out / "bench.pad"),
        "RECOMP_PAD_EXIT": "1",
        "RECOMP_BENCH": str(d / "frames.csv"),
        "RECOMP_BENCH_RUN": f"{n}/{runs}",  # (the window's title says which run: runtime/bench.c bench_title)
        "LARECOMP_SAVE_DIR": str(save),
        "RECOMP_NO_UPDATE_CHECK": "1",
        # Nothing goes online, whatever smm2mods.ini / the network settings say: the mod's course server is a closed
        # loopback port with no account of the player's (not the built-in server, which would start in the player's
        # server/ folder and, if they chose a course pack, download it; not a server= of theirs, with their token),
        # and the network backend is "ours", answered by the mod alone (runtime/net/netcfg.c). The environment comes
        # before the ini files (games/smm2/mods/settings.c). The mod's notice that its course server isn't responding
        # is not shown in a run (RECOMP_BENCH: games/smm2/mods/online_setup.c course_source_note).
        "RECOMP_MOD_COURSES": "server",
        "RECOMP_MOD_SERVER": "http://127.0.0.1:9",
        "RECOMP_MOD_TOKEN": "benchmark",
        "RECOMP_NET_BACKEND": "ours",
        "SMM2_SEED": "1",
        "SMM2_SEED_ALL": "1",
        "RECOMP_SKIP_INTRO": "1",  # (the logo animation: not measured, the record starts at the course)
    })
    if not pace:  # --no-pace: the 30 fps mode switch off (runtime/nvn/vulkan/exec.c vk_pace_frame), the work fixed
        env["LARECOMP_PACE"] = "0"
    log = d / "smm2recomp.log"
    t0 = time.monotonic()
    launched = time.time_ns()
    with open(log, "wb") as f:
        p = subprocess.Popen([str(exe)], cwd=root, env=env, stdin=subprocess.DEVNULL, stdout=f,
                             stderr=subprocess.STDOUT, start_new_session=sys.platform != "win32")
        try:
            while True:
                try:
                    code = p.wait(timeout=30)
                    break
                except subprocess.TimeoutExpired:
                    if time.monotonic() - t0 > timeout:
                        print(f"  run {n}: not over after {timeout} s: stopping it")
                        stop(p)
                        code = "timeout"
                        break
                    print(f"  run {n}: {time.monotonic() - t0:.0f} s")
        except KeyboardInterrupt:
            stop(p)
            raise
    secs = round(time.monotonic() - t0, 1)
    print(f"  run {n}: done in {secs} s (exit {code})")
    return {"record": str(d / "frames.csv"), "log": str(log), "exit": code, "seconds": secs, "launched": launched}


def own_copy(out: Path, root: Path, p: Path) -> bool:
    """p is a run's own copy, run<n>/<name> in the benchmark's folder itself (no link or junction on the way), and not
    the player's saves."""
    if not p.exists() or p.is_symlink() or p.parent.is_symlink() or getattr(p.parent, "is_junction", bool)():
        return False
    real = p.resolve()
    return (real.parent.parent == out.resolve() and real.parent.name == p.parent.name and real.name == p.name
            and real != (root / "save").resolve())


def remove_copies(out: Path, root: Path, runs: list[dict]) -> None:
    """Each run's copy of the saves and of smm2mods.ini (it can hold a server's token): not in the report."""
    for r in runs:
        d = Path(r["log"]).parent
        for p in (d / "save", d / "smm2mods.ini"):
            if not own_copy(out, root, p):
                continue
            try:
                shutil.rmtree(p) if p.is_dir() else p.unlink()
            except OSError as e:
                print(f"Could not remove {p} ({e.strerror or e}): delete it by hand if you like.")


def main() -> int:
    ap = argparse.ArgumentParser(prog="smm2recompBenchmark", description=__doc__.split("\n\n")[0])
    ap.add_argument("--exe", type=Path, help="the game (default: smm2recomp[.exe] next to this program's folder)")
    ap.add_argument("--runs", type=int, default=3,
                    help="how many times to play the course (default 3; the report leads with their median)")
    ap.add_argument("--out", type=Path, help="the folder for the report, logs and frames "
                                             "(default: benchmark/<date-time> in the game's data folder)")
    ap.add_argument("--timeout", type=int, default=900,
                    help="seconds a run may take before it is stopped (default 900)")
    ap.add_argument("--no-pace", action="store_true",
                    help="never switch the game to its 30 fps mode (LARECOMP_PACE=0): every run does the same work, "
                         "a slow machine shows in the speed column")
    ap.add_argument("--keep-saves", action="store_true",
                    help="keep each run's copy of the saves and of smm2mods.ini (run<n>/) after the report")
    a = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)  # (progress as it comes, also into a pipe or a file)
    name = "smm2recomp.exe" if sys.platform == "win32" else "smm2recomp"
    exe = (a.exe or Path(__file__).resolve().parent.parent / name).resolve()
    if not exe.is_file():
        print(f"The game is not where it should be: {exe}. Put smm2recompBenchmark next to smm2recomp.")
        return 2
    root = data_root(exe)
    if not (root / "extracted").is_dir():
        print(f"The game is not set up yet (no {root / 'extracted'}): start {exe.name} once, finish its setup screen "
              "until the game runs, then run the benchmark again.")
        return 2
    if game_running(exe):
        print(f"{exe.name} is running: close the game first (the benchmark starts it itself).")
        return 2
    if a.runs < 1:
        print("--runs: 1 or more")
        return 2
    out = (a.out or root / "benchmark" / datetime.datetime.now().strftime("%Y%m%d-%H%M%S")).resolve()
    info = bench_course.write(out)
    print(f"smm2recomp benchmark (course version {info['version']}): {a.runs} run(s), results in {out}")
    print("The game starts, plays the course by itself and closes; leave the window alone until it is done.")
    runs = []
    for n in range(1, a.runs + 1):
        print(f"Run {n} of {a.runs}")
        runs.append(run_once(n, exe, root, out, a.timeout, pace=not a.no_pace, runs=a.runs))
    options = f"--runs {a.runs}" + (" --no-pace" if a.no_pace else "")  # (the ones that change what is measured)
    (out / "runs.json").write_text(json.dumps({"root": str(root), "exe": str(exe), "options": options, "runs": runs},
                                              indent=1) + "\n")
    print()
    print(bench_report.write(out, root, runs, options))
    print(f"Report: {out / 'benchmark-report.txt'} (and benchmark-report.json; logs and frames in run*/)")
    print(f"To report it: drag {out / 'benchmark-report.zip'} into the issue.")
    if not a.keep_saves:
        remove_copies(out, root, runs)
    return 0 if all(r["exit"] == 0 for r in runs) else 1


if __name__ == "__main__":
    sys.exit(main())
