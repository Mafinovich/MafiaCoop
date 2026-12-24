"""Disassemble or search a 32-bit PE (needs: pip install capstone)

  disasm.py <exe> dis <va> [max_insns]     disassemble from va until ret/int3 run (default max 400)
  disasm.py <exe> calls <va>               list call sites targeting va (rel32 call/jmp)
  disasm.py <exe> refs <value>             list code places using value as an immediate/displacement
  disasm.py <exe> str <text>               find an ASCII string and the code referencing it
"""
import struct, sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

def sections(data):
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    nsec = struct.unpack_from('<H', data, pe + 6)[0]
    optsz = struct.unpack_from('<H', data, pe + 20)[0]
    base = struct.unpack_from('<I', data, pe + 24 + 28)[0]
    off = pe + 24 + optsz
    for i in range(nsec):
        name, vsz, va, rsz, raw = struct.unpack_from('<8sIIII', data, off + i * 40)
        yield name.rstrip(b'\0').decode(), base + va, min(vsz, rsz) if rsz else vsz, raw

def va2off(data, va):
    for name, start, size, raw in sections(data):
        if start <= va < start + size:
            return raw + va - start
    return None

def code_section(data):
    for name, start, size, raw in sections(data):
        if name == '.text':
            return start, size, raw
    raise SystemExit('no .text')

def dis(data, va, limit):
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    off = va2off(data, va)
    blob = data[off:off + limit * 16]
    n = 0
    for insn in md.disasm(blob, va):
        print(f'{insn.address:08X}: {insn.bytes.hex():<20} {insn.mnemonic} {insn.op_str}')
        n += 1
        if n >= limit or (insn.mnemonic == 'int3'):
            break

def calls(data, target):
    start, size, raw = code_section(data)
    text = data[raw:raw + size]
    for i in range(len(text) - 5):
        op = text[i]
        if op in (0xE8, 0xE9):
            rel = struct.unpack_from('<i', text, i + 1)[0]
            if start + i + 5 + rel == target:
                print(f'{start + i:08X}: {"call" if op == 0xE8 else "jmp"}')

def refs(data, value):
    start, size, raw = code_section(data)
    text = data[raw:raw + size]
    needle = struct.pack('<I', value)
    i = text.find(needle)
    while i >= 0:
        print(f'{start + i:08X}: (operand bytes at)')
        i = text.find(needle, i + 1)

def find_str(data, s):
    needle = s.encode() + b'\0'
    i = data.find(needle)
    while i >= 0:
        for name, start, size, raw in sections(data):
            if raw <= i < raw + size:
                va = start + i - raw
                print(f'string at {va:08X} ({name})')
                refs(data, va)
        i = data.find(needle, i + 1)

data = open(sys.argv[1], 'rb').read()
cmd = sys.argv[2]
if cmd == 'dis':
    dis(data, int(sys.argv[3], 16), int(sys.argv[4]) if len(sys.argv) > 4 else 400)
elif cmd == 'calls':
    calls(data, int(sys.argv[3], 16))
elif cmd == 'refs':
    refs(data, int(sys.argv[3], 16))
elif cmd == 'str':
    find_str(data, sys.argv[3])
