// (work in progress) native view probe
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mods/mod.h"

static float gf(uint64_t a) { float f; uint32_t w = g32(a); memcpy(&f, &w, 4); return f; }
static bool ok(uint64_t p) { return p >= 0x7000000000ull && p < 0x8000000000ull && !(p & 3); }

void native_view_probe(uint64_t frame) {
    if (!getenv("NATIVE_VIEW_PROBE") || frame % 120) return;
    uint64_t gpm = g64(MAIN_ADDR(0x2c57d58)), inner = ok(gpm) ? g64(gpm + 0x30) : 0;
    char line[2048];
    int o = snprintf(line, sizeof line, "[nvprobe] f%llu gpm-inner:", (unsigned long long)frame);
    if (ok(inner))
        for (int k = 0; k < 0x40; k += 4) o += snprintf(line + o, sizeof line - o, " %x", g32(inner + k));
    uint64_t sc = g64(MAIN_ADDR(0x2a6bcd0));
    o += snprintf(line + o, sizeof line - o, " | playmode %d", ok(sc) ? (int)g32(sc + 0xe0) : -1);
    uint64_t pm = g64(MAIN_ADDR(0x2c19290));
    int np = 0;
    uint64_t p0 = 0;
    if (ok(pm))
        for (int i = 0; i < 4; i++) { uint64_t p = g64(pm + 0x28 + 8 * i); if (p) { np++; if (!p0) p0 = p; } }
    o += snprintf(line + o, sizeof line - o, " | players %d", np);
    LOG("%s\n", line);
    if (ok(p0) && ok(g64(p0 + 0x48)) && ok(g64(g64(p0 + 0x48) + 0x140))) {
        uint64_t a = g64(g64(p0 + 0x48) + 0x140);
        o = snprintf(line, sizeof line, "[nvprobe] area obj %llx:", (unsigned long long)a);
        for (int k = 0; k < 0x80; k += 4) o += snprintf(line + o, sizeof line - o, " %x:%g", k, (double)gf(a + k));
        LOG("%s\n", line);
    }
}
