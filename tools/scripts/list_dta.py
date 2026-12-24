"""Lists the files inside the game's .dta archives: what a player's game has, not our unpacked MafiaDev.

  python tools/scripts/list_dta.py build/clean_game [part of a name]
"""
import struct
import sys
from pathlib import Path

MASK = 0x3498576239475694
KEYS = {"a0": 0xEC48FE177F3D9B74, "a1": 0x0900210EE7375F59, "a2": 0xB6399E191417D340, "a3": 0x771F3888A94B8D3C,
        "a4": 0x771F3888A94B8D3C, "a5": 0xEA3404204F4BB0C6, "a6": 0x5055DA68728E2DB9, "a7": 0xE266FE62F4F03A72,
        "a8": 0xEC45D8CE6A63FA71, "a9": 0x5B763446959D1117, "aa": 0x67DA216ED4AD90C6, "ab": 0xEC48FE177F3D9B74,
        "ac": 0x771F3888A94B8D3C, "b8": 0xB60F823F79E21CDB}


def decrypt(data, key):
    pad = struct.pack("<Q", key)
    return bytes(b ^ pad[i & 7] for i, b in enumerate(data))


def names(path):
    key = KEYS[path.stem.lower()] ^ MASK
    with path.open("rb") as f:
        assert f.read(4) == b"ISD0", path
        count, offset, size, _ = struct.unpack("<4I", decrypt(f.read(16), key))
        f.seek(offset)
        table = decrypt(f.read(size), key)
        for i in range(count):
            header = struct.unpack_from("<I", table, i * 28 + 4)[0]
            f.seek(header)
            length = struct.unpack_from("<I", decrypt(f.read(32), key), 24)[0] & 0x7FFF
            yield decrypt(f.read(length), key).decode("cp1250", "replace").rstrip("\0")


sys.stdout.reconfigure(encoding="utf-8")
wanted = sys.argv[2].lower() if len(sys.argv) > 2 else ""
for archive in sorted(Path(sys.argv[1]).glob("*.dta"), key=lambda p: p.name.lower()):
    for name in names(archive):
        if wanted in name.lower():
            print(archive.name.lower(), name)
