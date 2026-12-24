"""Call sites (rel32 call/jmp) and absolute uses of addresses in a 32-bit PE, nothing to install:

  xref.py <exe> <va> [<va> ...]
"""
import struct, sys

data = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', data, 0x3C)[0]
count, optional = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
base = struct.unpack_from('<I', data, pe + 52)[0]
sections = [struct.unpack_from('<8sIIII', data, pe + 24 + optional + i * 40) for i in range(count)]
targets = {int(a, 16): ([], []) for a in sys.argv[2:]}
for name, vsize, va, rsize, raw in sections:
    size = min(vsize, rsize) if vsize else rsize
    if name.startswith(b'.text'):
        for op in (b'\xe8', b'\xe9'):
            i = data.find(op, raw, raw + size - 4)
            while i >= 0:
                at = base + va + i - raw
                to = (at + 5 + struct.unpack_from('<i', data, i + 1)[0]) & 0xFFFFFFFF
                if to in targets:
                    targets[to][0].append(at)
                i = data.find(op, i + 1, raw + size - 4)
    for target, (_, uses) in targets.items():
        i = data.find(struct.pack('<I', target), raw, raw + size)
        while i >= 0:
            uses.append(base + va + i - raw)
            i = data.find(struct.pack('<I', target), i + 1, raw + size)
for target, (calls, uses) in targets.items():
    print(f"{target:08X}: calls {' '.join(f'{a:08X}' for a in sorted(calls)) or '-'}; uses {' '.join(f'{a:08X}' for a in uses[:12]) or '-'}")
