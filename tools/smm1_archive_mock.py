#!/usr/bin/env python3
"""A local stand-in for the SMM1 archive's API (api.bobac-analytics.com/smm1, HerobrineTV's) for tests of the
hub's SMM1 archive feed (core/crates/server/src/smm1_archive.rs). Stdlib only; loopback only.

    tools/smm1_archive_mock.py --port 8679 [--levels DIR] [--builtins DIR] [--down] [--busy-every N]

Courses come from:
  --levels DIR    JSON answers recorded from the real API (*.json: an array of levels or one level; a level's
                  `course_data_sub_ash` is served by /level/<id>?files=1) - real archive courses, no live request;
  --builtins DIR  SMM1's own built-in courses from the player's dump (`<name>.szs` + `<name>_sub.szs`, Yaz0 SARCs
                  holding a .cdt), given made-up clears / attempts spread over the four 100 Mario bands. Never
                  part of the project.
Endpoints, as the real API answers them: /randomLevels?count&minclearrate&maxclearrate&minclears&minattempts
&hascoursefile, /searchRandomLevels/<entry>?..., /level/<id>[?files=1], /totallevels. Control: GET /_mock/down?on=1|0
(answer 503 to everything else), /_mock/stats (requests so far). Set the game's MMK_SMM1_TEST_BASE=http://127.0.0.1:<port>.
"""
import argparse
import base64
import http.server
import json
import random
import struct
import sys
import threading
import urllib.parse
from pathlib import Path

LOCK = threading.Lock()
STATE = {"down": False, "requests": 0, "by_path": {}, "busy_every": 0}
LEVELS = {}  # level id -> level (with course_data_ash, maybe course_data_sub_ash)


def yaz0(data: bytes) -> bytes:
    assert data[:4] == b"Yaz0", "not Yaz0"
    size = struct.unpack(">I", data[4:8])[0]
    out = bytearray()
    i = 16
    while len(out) < size:
        flags = data[i]
        i += 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if flags >> bit & 1:
                out.append(data[i])
                i += 1
            else:
                b1, b2 = data[i], data[i + 1]
                i += 2
                dist = ((b1 & 0xF) << 8 | b2) + 1
                n = b1 >> 4
                if n == 0:
                    n = data[i] + 0x12
                    i += 1
                else:
                    n += 2
                for _ in range(n):
                    out.append(out[-dist])
    return bytes(out)


def sarc_files(data: bytes):
    assert data[:4] == b"SARC", "not SARC"
    bom = data[6:8]
    e = "<" if bom == b"\xff\xfe" else ">"
    data_off = struct.unpack(e + "I", data[0x0C:0x10])[0]
    sfat = 0x14
    count = struct.unpack(e + "H", data[sfat + 6:sfat + 8])[0]
    nodes = sfat + 0x0C
    sfnt = nodes + count * 0x10
    names = sfnt + 8
    for k in range(count):
        attrs, start, end = struct.unpack(e + "III", data[nodes + k * 0x10 + 4:nodes + k * 0x10 + 16])
        name = ""
        if attrs & 0x01000000:
            o = names + (attrs & 0xFFFF) * 4
            name = data[o:data.index(b"\0", o)].decode()
        yield name, data[data_off + start:data_off + end]


def ash0_literal(data: bytes) -> bytes:
    """ASH0 with literals only (each byte a 9-bit code): what mmk_formats::ash0::compress_literal writes."""
    class W:
        def __init__(self):
            self.bits = []

        def put(self, v, n):
            self.bits.extend((v >> i) & 1 for i in range(n - 1, -1, -1))

        def tree(self, depth, leaf_bits, prefix):
            if depth == 0:
                self.put(0, 1)
                self.put(prefix, leaf_bits)
                return
            self.put(1, 1)
            self.tree(depth - 1, leaf_bits, prefix << 1)
            self.tree(depth - 1, leaf_bits, prefix << 1 | 1)

        def bytes(self):
            b = self.bits + [0] * (-len(self.bits) % 8)
            out = bytearray(int("".join(map(str, b[i:i + 8])), 2) for i in range(0, len(b), 8))
            out += b"\0" * (-len(out) % 4)
            return bytes(out)

    s = W()
    s.tree(9, 9, 0)
    for c in data:
        s.put(c, 9)
    d = W()
    d.tree(1, 11, 0)
    sym, dist = s.bytes(), d.bytes()
    return b"ASH0" + struct.pack(">II", len(data), 12 + len(sym)) + sym + dist


def b64(b: bytes) -> str:
    return base64.b64encode(b).decode()


def load_builtins(d: Path, first_id: int):
    rng = random.Random(7)
    # clear rates spread over SMM1's bands: easy, normal, expert, super expert
    rates = [0.8, 0.5, 0.12, 0.02]
    n = 0
    for p in sorted(d.glob("*.szs")):
        if p.stem.endswith("_sub"):
            continue
        cdt = next((b for name, b in sarc_files(yaz0(p.read_bytes())) if name.endswith(".cdt")), None)
        if cdt is None:
            continue
        sub_p = p.with_name(p.stem + "_sub.szs")
        sub = None
        if sub_p.is_file():
            sub = next((b for name, b in sarc_files(yaz0(sub_p.read_bytes())) if name.endswith(".cdt")), None)
        name = cdt[0x28:0x28 + 0x42].decode("utf-16-be", "replace").split("\0")[0] or p.stem
        style = cdt[0x6A:0x6C].decode("ascii", "replace")
        theme = cdt[0x6D]
        attempts = rng.randint(200, 5000)
        clears = max(1, int(attempts * rates[n % 4] * rng.uniform(0.8, 1.2)))
        lid = first_id + n
        sub_objs = struct.unpack(">I", sub[0xEC:0xF0])[0] if sub else 0
        LEVELS[lid] = {
            "levelid": lid, "name": name, "creator": "builtin", "creatorid": 0,
            "clears": clears, "failures": attempts - clears, "total_attempts": attempts,
            "clearrate": clears / attempts, "stars": rng.randint(0, 99), "user_plays": attempts,
            "uploadTime": "2015-09-10T00:00:00Z", "gamestyle": style, "theme": theme,
            "has_course_file": True, "sub_objcount": sub_objs,
            "course_data_ash": b64(ash0_literal(cdt)),
            "course_data_sub_ash": b64(ash0_literal(sub)) if sub else None,
        }
        n += 1
    return n


def load_recorded(d: Path):
    n = 0
    for p in sorted(d.glob("*.json")):
        v = json.loads(p.read_text())
        for lv in v if isinstance(v, list) else [v]:
            if not isinstance(lv, dict) or "levelid" not in lv:
                continue
            lid = int(lv["levelid"])
            have = LEVELS.get(lid, {})
            have.update({k: x for k, x in lv.items() if x is not None or k not in have})
            LEVELS[lid] = have
            n += 1
    return n


def matches(lv, q):
    def num(k, default):
        try:
            return float(q[k][0])
        except (KeyError, ValueError):
            return default
    att = lv.get("total_attempts") or 0
    clr = lv.get("clears") or 0
    rate = 100.0 * clr / att if att else 0.0
    if not num("minclearrate", 0) <= rate <= num("maxclearrate", 100):
        return False
    if clr < num("minclears", 0) or att < num("minattempts", 0):
        return False
    if q.get("hascoursefile", ["0"])[0] == "1" and not lv.get("course_data_ash"):
        return False
    return True


def public(lv, files):
    out = dict(lv)
    if not files:
        out.pop("course_data_sub_ash", None)
    return out


class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def reply(self, code, obj):
        b = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(u.query)
        parts = [p for p in u.path.split("/") if p]
        if parts[:1] == ["_mock"]:
            if parts[1:] == ["down"]:
                STATE["down"] = q.get("on", ["1"])[0] == "1"
            return self.reply(200, STATE)
        with LOCK:
            STATE["requests"] += 1
            key = parts[0] if parts else "/"
            STATE["by_path"][key] = STATE["by_path"].get(key, 0) + 1
            n = STATE["requests"]
        print(f"[mock] #{n} {self.path[:160]} ua={self.headers.get('User-Agent')!r}", flush=True)
        if STATE["down"]:
            return self.reply(503, {"error": "down (mock)"})
        if STATE["busy_every"] and n % STATE["busy_every"] == 0:
            return self.reply(429, {"error": "too many requests (mock)"})
        if parts == ["totallevels"]:
            return self.reply(200, {"TotalLevels": len(LEVELS)})
        if parts[:1] == ["randomLevels"]:
            count = max(1, min(20, int(q.get("count", ["1"])[0])))
            pool = [lv for lv in LEVELS.values() if matches(lv, q)]
            random.shuffle(pool)
            return self.reply(200, [public(lv, False) for lv in pool[:count]])
        if parts[:1] == ["searchRandomLevels"]:
            pool = [lv for lv in LEVELS.values() if matches(lv, q)]
            if not pool:
                return self.reply(200, {"error": "No Random Level Found!"})
            return self.reply(200, [public(random.choice(pool), False)])
        if parts[:1] == ["level"] and len(parts) == 2:
            lv = LEVELS.get(int(parts[1])) if parts[1].isdigit() else None
            if not lv:
                return self.reply(404, {"error": "Level not found"})
            return self.reply(200, public(lv, q.get("files", ["0"])[0] == "1"))  # (an object, as the API)
        self.reply(404, {"error": "not found"})

    def log_message(self, *a):
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, required=True)
    ap.add_argument("--levels", type=Path)
    ap.add_argument("--builtins", type=Path)
    ap.add_argument("--down", action="store_true")
    ap.add_argument("--busy-every", type=int, default=0)
    a = ap.parse_args()
    STATE["down"], STATE["busy_every"] = a.down, a.busy_every
    n = 0
    if a.builtins:
        n += load_builtins(a.builtins, 9_000_001)
    if a.levels:
        n += load_recorded(a.levels)
    print(f"[mock] {len(LEVELS)} levels ({n} loaded)", file=sys.stderr, flush=True)
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", a.port), H)
    print("ready", flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
