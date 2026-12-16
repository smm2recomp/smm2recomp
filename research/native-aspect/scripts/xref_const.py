# Finds every adrp + ldr (SIMD/FP 32-bit, unsigned offset) that loads a given .rodata address in SMM2 v3.0.3's .text.
# usage: xref_const.py <hexaddr> [...]   (addresses are main offsets, Ghidra 0x71... minus 0x7100000000)
import struct, sys
E = '/Volumes/SSD/smm-work/extracted/smm2-v303-main.elf'
f = open(E, 'rb').read()
TEXT_ADDR, TEXT_OFF, TEXT_SIZE = 0x1a4, 0xa2c, 0x1cb72fc
targets = {int(a, 16) for a in sys.argv[1:]}
n = TEXT_SIZE // 4
words = struct.unpack_from('<%dI' % n, f, TEXT_OFF)
hits = {t: [] for t in targets}
for i, w in enumerate(words):
    if (w & 0x9F000000) != 0x90000000:  # adrp
        continue
    rd = w & 31
    immlo = (w >> 29) & 3; immhi = (w >> 5) & 0x7FFFF
    imm = ((immhi << 2) | immlo)
    if imm & (1 << 20): imm -= 1 << 21
    pc = TEXT_ADDR + i * 4
    page = (pc & ~0xFFF) + (imm << 12)
    for j in range(i + 1, min(i + 40, n)):
        v = words[j]
        # ldr s/d/q (unsigned imm): size bits, 111101 01
        if (v & 0x3FC00000) == 0x3D400000 and ((v >> 5) & 31) == rd:
            size = v >> 30; opc23 = (v >> 23) & 1
            scale = 4 if (size == 2 and not opc23) else 8 if (size == 3 and not opc23) else 16 if (size == 0 and opc23) else None
            if scale is None: continue
            a = page + ((v >> 10) & 0xFFF) * scale
            if a in hits: hits[a].append(TEXT_ADDR + j * 4)
        # rd overwritten by another adrp
        if (v & 0x9F00001F) == (0x90000000 | rd): break
for t in sorted(hits):
    print(f'{t:x}\t{len(hits[t])}\t' + ' '.join(f'{p:x}' for p in hits[t][:400]))
