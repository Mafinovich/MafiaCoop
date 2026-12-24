"""The saved games of a finished profile into one file, which the mod carries and gives its own profile (profile.cpp).

  pack_saves.py <savegame folder> <profile number> <out: assets/saves.bin>

Only the saves at the start of a chapter: a few hundred bytes to 4 KB each, they open the whole story. Those in the
middle of a mission hold the whole world (8 MB together) and are left out; so is the free ride's own.
Each entry: uint slot, uint size, the file.
"""
import glob, os, struct, sys

folder, profile, out = sys.argv[1], int(sys.argv[2]), sys.argv[3]
packed, count = b'', 0
for path in sorted(glob.glob(os.path.join(folder, f'mafia{profile:03d}.[0-9][0-9][0-9]'))):
    data = open(path, 'rb').read()
    if len(data) < 10000:
        packed += struct.pack('<II', int(path[-3:]), len(data)) + data
        count += 1
open(out, 'wb').write(packed)
print(count, 'saves,', len(packed), 'bytes')
