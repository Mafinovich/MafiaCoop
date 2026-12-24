"""Print bytes at virtual addresses of a 32-bit PE: peek.py <exe> <va> [<va> ...]"""
import struct, sys

def sections(data):
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    nsec = struct.unpack_from('<H', data, pe + 6)[0]
    optsz = struct.unpack_from('<H', data, pe + 20)[0]
    base = struct.unpack_from('<I', data, pe + 24 + 28)[0]
    off = pe + 24 + optsz
    for i in range(nsec):
        name, vsz, va, rsz, raw = struct.unpack_from('<8sIIII', data, off + i * 40)
        yield name.rstrip(b'\0').decode(), base + va, max(vsz, rsz), raw

def va2off(data, va):
    for name, start, size, raw in sections(data):
        if start <= va < start + size:
            return raw + va - start
    return None

data = open(sys.argv[1], 'rb').read()
for a in sys.argv[2:]:
    va = int(a, 16)
    off = va2off(data, va)
    print(f'{va:08X}:', data[off:off + 12].hex(' ') if off is not None else 'outside image')
