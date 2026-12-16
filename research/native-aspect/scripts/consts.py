# Resolves adrp(+add)+ldr s/d/q literal loads in an objdump listing of the SMM2 v3.0.3 ELF; prints pc, addr, kind, value.
import struct, re, sys
E = '/Volumes/SSD/smm-work/extracted/smm2-v303-main.elf'
f = open(E, 'rb').read()
shoff = struct.unpack_from('<Q', f, 0x28)[0]
shentsize, shnum = struct.unpack_from('<HH', f, 0x3a)
secs = []
for i in range(shnum):
    name, typ, flags, addr, off, size = struct.unpack_from('<IIQQQQ', f, shoff + i * shentsize)
    if size and addr:
        secs.append((addr, off, size))


def rd(a, n):
    for addr, off, size in secs:
        if addr <= a < addr + size:
            return f[off + a - addr:off + a - addr + n]
    return None


pages = {}
for line in open(sys.argv[1]):
    m = re.match(r'\s*([0-9a-f]+):\s+(\S+)\s*(.*)', line)
    if not m:
        continue
    pc = int(m.group(1), 16); op = m.group(2); args = m.group(3)
    if op == 'adrp':
        mm = re.match(r'(x\d+), 0x([0-9a-f]+)', args)
        if mm: pages[mm.group(1)] = int(mm.group(2), 16)
        continue
    if op == 'add':
        mm = re.match(r'(x\d+), (x\d+), #0x([0-9a-f]+)$', args)
        if mm and mm.group(2) in pages: pages[mm.group(1)] = pages[mm.group(2)] + int(mm.group(3), 16)
        continue
    if op in ('ldr', 'ldp'):
        mm = re.match(r'([sdq]\d+)(?:, [sdq]\d+)?, \[(x\d+)(?:, #0x([0-9a-f]+))?\]', args)
        if mm and mm.group(2) in pages:
            a = pages[mm.group(2)] + (int(mm.group(3), 16) if mm.group(3) else 0)
            r = mm.group(1)[0]
            b = rd(a, 16)
            if b is None or len(b) < 16: continue
            if r == 's': v = struct.unpack_from('<f', b)[0]
            elif r == 'd': v = struct.unpack_from('<d', b)[0]
            else: v = struct.unpack_from('<4f', b)
            print(f'{pc:x}\t{a:x}\t{r}\t{v}')
