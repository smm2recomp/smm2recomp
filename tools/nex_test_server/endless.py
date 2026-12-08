"""SMM2's Endless Challenge and course downloads on the local NEX test server (backend local-nex), so the game's own
Endless requests have answers and a test can see which of them reach "the service" (recomp/docs/course-supply.md,
the leak list: during a 100 Mario run in split mode none of 109-116, 79, 70 or 142 may come here for a hub course).

Layouts from public sources [public: kinnay's NintendoClients, datastore_smm2.py; the wiki's "Data Store Protocol
(SMM 2)"]: EndlessModeStatus {map<u8, EndlessModeConfig>, map<u8, EndlessModeRunState>}, EndlessModePlayInfo
{map<u8, list<EndlessModePlayInfoItem>>}, DataStoreReqGetInfo {url, list<headers>, size, root CA, data id}. A NEX
structure is u8 version + u32 length + its content; a map is u32 count + its pairs; a list is u32 count + its items.

What it keeps (per player id, this run only): each difficulty's run - none (mode 0) or under way (mode 2) with its
lives, clears, coins and score - and the courses cleared in it. The Endless search answers no courses (the test is
about who asks, not about play). A course file asked for by id (PrepareGetObject) comes over this same TLS port, GET
/nex_test/course/<data id>, from --courses (a folder of <data id>.bcd files, the game's 0x5C000 download format).
"""

from __future__ import annotations

import struct
from pathlib import Path

from . import rmc

START_LIVES = (5, 5, 15, 30)  # (SMM2's per difficulty, as OCW's server answers)
FILE_SIZE = 0x5C000


def structure(content: bytes, version: int = 0) -> bytes:
    return struct.pack("<BI", version, len(content)) + content


class Run:
    def __init__(self, difficulty: int) -> None:
        self.mode, self.lives, self.clears, self.coins, self.score = 0, START_LIVES[difficulty], 0, 0, 0
        self.start_lives = START_LIVES[difficulty]
        self.cleared: list[tuple[int, int, int]] = []  # (data id, style, theme)


class Endless:
    def __init__(self, log, courses: Path | None = None) -> None:
        self.log = log
        self.courses = courses
        self.runs: dict[int, list[Run]] = {}  # player id -> one run per difficulty
        self.calls: dict[int, int] = {}       # method -> how many times (the leak test reads the log; this sums it)

    def runs_of(self, pid: int) -> list[Run]:
        if pid not in self.runs:
            self.runs[pid] = [Run(d) for d in range(4)]
        return self.runs[pid]

    def count(self, method: int) -> None:
        self.calls[method] = self.calls.get(method, 0) + 1

    @staticmethod
    def param(req: rmc.Request) -> rmc.Reader:
        r = rmc.Reader(req.params)
        r.struct_header()
        return r

    # -- 108 GetEndlessModeStatus: no runs until one is started here
    def status(self, conn, req: rmc.Request) -> bytes:
        self.count(108)
        runs = self.runs_of(conn.pid or 0)
        configs, states = struct.pack("<I", 4), struct.pack("<I", 4)
        for d, run in enumerate(runs):
            lives = run.lives if run.mode == 2 else run.start_lives
            configs += bytes([d]) + structure(struct.pack("<BBIQQBB", run.mode, run.coins % 100, run.score, 0, 0, lives,
                                                          run.start_lives))
            states += bytes([d]) + structure(struct.pack("<BI", lives, run.clears))
        self.log(f"{conn.name}   GetEndlessModeStatus: " +
                 ", ".join(f"{d}: {'run' if r.mode == 2 else 'none'} {r.lives} lives {r.clears} clears"
                           for d, r in enumerate(runs)))
        return structure(configs + states)

    # -- 115 GetEndlessModePlayInfo: the courses cleared in each run under way
    def play_info(self, conn, req: rmc.Request) -> bytes:
        self.count(115)
        runs = self.runs_of(conn.pid or 0)
        out = struct.pack("<I", 4)
        for d, run in enumerate(runs):
            items = run.cleared if run.mode == 2 else []
            out += bytes([d]) + struct.pack("<I", len(items))
            for seq, (data_id, style, theme) in enumerate(items):
                out += structure(struct.pack("<QBIBB", data_id, 0, seq + 1, style, theme))
        self.log(f"{conn.name}   GetEndlessModePlayInfo: {[len(r.cleared) for r in runs]} clears")
        return structure(out)

    # -- 109 InitEndlessMode (New Game)
    def init(self, conn, req: rmc.Request) -> bytes:
        self.count(109)
        d = self.param(req).u8() & 3
        run = self.runs_of(conn.pid or 0)[d] = Run(d)
        run.mode = 2
        self.log(f"{conn.name}   InitEndlessMode({d}): a new run, {run.lives} lives")
        return b""

    # -- 110 StartEndlessModeCourse
    def start(self, conn, req: rmc.Request) -> bytes:
        self.count(110)
        r = self.param(req)
        d, data_id = r.u8() & 3, r.u64()
        run = self.runs_of(conn.pid or 0)[d]
        self.log(f"{conn.name}   StartEndlessModeCourse({d}, {data_id})")
        return structure(struct.pack("<BI", run.lives, run.clears))

    # -- 111 DominateEndlessModeCourse (a clear)
    def dominate(self, conn, req: rmc.Request) -> bytes:
        self.count(111)
        r = self.param(req)
        d, data_id, lives, coins, score = r.u8() & 3, r.u64(), r.u8(), r.u8(), r.u32()
        run = self.runs_of(conn.pid or 0)[d]
        run.clears += 1
        run.lives, run.coins, run.score = lives, run.coins + coins, run.score + score
        run.cleared.append((data_id, 0, 0))
        self.log(f"{conn.name}   DominateEndlessModeCourse({d}, {data_id}): {run.clears} clears, {run.lives} lives")
        return structure(struct.pack("<BI", run.lives, run.clears))

    # -- 112 PassEndlessModeCourse (a skip), 113 Suspend, 114 Finish (game over)
    def passed(self, conn, req: rmc.Request) -> bytes:
        self.count(112)
        r = self.param(req)
        self.log(f"{conn.name}   PassEndlessModeCourse({r.u8() & 3}, {r.u64()})")
        return b""

    def suspend(self, conn, req: rmc.Request) -> bytes:
        self.count(113)
        self.log(f"{conn.name}   SuspendEndlessModeCourse({self.param(req).u8() & 3})")
        return b""

    def finish(self, conn, req: rmc.Request) -> bytes:
        self.count(114)
        d = self.param(req).u8() & 3
        self.runs_of(conn.pid or 0)[d] = Run(d)
        self.log(f"{conn.name}   FinishEndlessModeCourse({d}): the run is over")
        return b""

    # -- 116 GetEndlessModeRank(u8 difficulty) -> u32
    def rank(self, conn, req: rmc.Request) -> bytes:
        self.count(116)
        self.log(f"{conn.name}   GetEndlessModeRank({req.params[:1].hex()}): 1")
        return struct.pack("<I", 1)

    # -- 79 SearchCoursesEndlessMode: no courses (CourseInfo's full layout isn't written here: the test is about who
    # asks; the game then says no courses were found)
    def search(self, conn, req: rmc.Request) -> bytes:
        self.count(79)
        r = self.param(req)
        option, count, d = r.u32(), r.u32(), r.u8()
        self.log(f"{conn.name}   SearchCoursesEndlessMode(option {option:#x}, {count}, difficulty {d}): no courses")
        return struct.pack("<I", 0)

    # -- 70 GetCourses (list<CourseInfo>, list<Result>): none
    def get_courses(self, conn, req: rmc.Request) -> bytes:
        self.count(70)
        self.log(f"{conn.name}   GetCourses: none")
        return struct.pack("<II", 0, 0)

    # -- 142 ReportFromBugDetection: taken (logged)
    def bug_report(self, conn, req: rmc.Request) -> bytes:
        self.count(142)
        r = self.param(req)
        self.log(f"{conn.name}   ReportFromBugDetection(data id {r.u64() if r.left() >= 8 else '?'})")
        return b""

    # -- 25 PrepareGetObject: a URL on this server (the file route below)
    def prepare_get(self, conn, req: rmc.Request, host: str) -> bytes:
        self.count(25)
        data_id = self.param(req).u64()
        f = self.courses / f"{data_id}.bcd" if self.courses else None
        size = f.stat().st_size if f and f.is_file() else 0
        url = f"https://{host}/nex_test/course/{data_id}"
        self.log(f"{conn.name}   PrepareGetObject({data_id}): {url} ({size} bytes{'' if size else ', not here'})")
        w = rmc.Writer().string(url).u32(0).u32(size).u32(0).u64(data_id)  # url, no headers, size, no CA, id
        return structure(w.bytes())

    def file(self, path: str) -> bytes | None:
        """GET /nex_test/course/<data id>: the course file, or None (404)"""
        part = path.split("?")[0].rstrip("/").split("/")
        if len(part) != 4 or part[1:3] != ["nex_test", "course"] or not part[3].isdigit() or not self.courses:
            return None
        f = self.courses / f"{int(part[3])}.bcd"
        return f.read_bytes() if f.is_file() else None

    def handlers(self, host) -> dict:
        return {
            (0x73, 25): lambda conn, req: self.prepare_get(conn, req, host()),
            (0x73, 70): self.get_courses,
            (0x73, 79): self.search,
            (0x73, 108): self.status,
            (0x73, 109): self.init,
            (0x73, 110): self.start,
            (0x73, 111): self.dominate,
            (0x73, 112): self.passed,
            (0x73, 113): self.suspend,
            (0x73, 114): self.finish,
            (0x73, 115): self.play_info,
            (0x73, 116): self.rank,
            (0x73, 142): self.bug_report,
        }
