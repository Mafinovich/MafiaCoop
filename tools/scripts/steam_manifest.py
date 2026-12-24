"""Read a Steam depot manifest and compare it with an installed game folder.

Usage:
  steam_manifest.py list   <file.manifest>
  steam_manifest.py verify <file.manifest> <game_dir>   # SHA-1 check of every depot file
  steam_manifest.py copy   <file.manifest> <game_dir> <dest_dir>  # copy only depot files

Paths in a depot are relative to the app's install dir (steamapps/common/<installdir>).
"""
import hashlib
import os
import shutil
import struct
import sys

PAYLOAD_MAGIC = 0x71F617D0


def varint(buf, pos):
    result = shift = 0
    while True:
        b = buf[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        if not b & 0x80:
            return result, pos
        shift += 7


def fields(buf):
    """Yield (field_number, wire_type, value) for one protobuf message."""
    pos = 0
    while pos < len(buf):
        key, pos = varint(buf, pos)
        num, wire = key >> 3, key & 7
        if wire == 0:
            val, pos = varint(buf, pos)
        elif wire == 1:
            val = buf[pos:pos + 8]
            pos += 8
        elif wire == 2:
            ln, pos = varint(buf, pos)
            val = buf[pos:pos + ln]
            pos += ln
        elif wire == 5:
            val = buf[pos:pos + 4]
            pos += 4
        else:
            raise ValueError(f'unsupported wire type {wire}')
        yield num, wire, val


def read_files(path):
    data = open(path, 'rb').read()
    magic, length = struct.unpack_from('<II', data, 0)
    if magic != PAYLOAD_MAGIC:
        raise ValueError('not a decompressed depot manifest (bad payload magic)')
    payload = data[8:8 + length]

    for num, _, mapping in fields(payload):
        if num != 1:
            continue
        entry = {'name': None, 'size': 0, 'flags': 0, 'sha': b''}
        for fnum, _, val in fields(mapping):
            if fnum == 1:
                entry['name'] = val.decode('utf-8').replace('\\', '/')
            elif fnum == 2:
                entry['size'] = val
            elif fnum == 3:
                entry['flags'] = val
            elif fnum == 5:
                entry['sha'] = val
        yield entry


def is_dir(entry):
    return entry['flags'] & 0x40 != 0  # EDepotFileFlag.Directory


def sha1(path):
    h = hashlib.sha1()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.digest()


def main():
    cmd, manifest = sys.argv[1], sys.argv[2]
    files = [e for e in read_files(manifest) if not is_dir(e)]

    if cmd == 'list':
        for e in files:
            print(f"{e['size']:>12}  {e['sha'].hex()}  {e['name']}")
        print(f'{len(files)} files')
    elif cmd == 'verify':
        root = sys.argv[3]
        bad = 0
        for e in files:
            p = os.path.join(root, e['name'])
            if not os.path.isfile(p):
                print(f"MISSING  {e['name']}")
                bad += 1
            elif os.path.getsize(p) != e['size'] or sha1(p) != e['sha']:
                print(f"MODIFIED {e['name']}")
                bad += 1
        print(f'{len(files)} depot files checked, {bad} missing or modified')
    elif cmd == 'copy':
        root, dest = sys.argv[3], sys.argv[4]
        for e in files:
            src = os.path.join(root, e['name'])
            dst = os.path.join(dest, e['name'])
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(src, dst)
        print(f'copied {len(files)} files to {dest}')
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
