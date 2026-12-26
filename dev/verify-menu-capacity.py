"""Emulate every relocated script-menu row access against its original.

Each original instruction runs at its image address (base-relative sites with
the base register holding the instance root for the server and the client
bank). Its stub runs through the 5-byte call plus NOP padding that replaces
it. The stub must produce the same row address moved into far storage, and
leave every other register, the flags and the stack above RSP unchanged.
Requires the BO3 diagnostic venv (unicorn).
"""
import random, subprocess
from pathlib import Path
from unicorn import Uc, UC_ARCH_X86, UC_MODE_64
from unicorn.x86_const import *

root = Path(__file__).resolve().parents[1]
exe = root / 'native/build/Release/menu_capacity_test.exe'
IMAGE = 0x140000000
FAR = 0x00007f1200000000
ROOT, MENUS, STRIDE = 0x36051f0, 0x3656b20, 0x45fe00
STUB = IMAGE + 0x40000000
STACK = 0x10000000
GPRS = [UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RBX, UC_X86_REG_RSP, UC_X86_REG_RBP,
        UC_X86_REG_RSI, UC_X86_REG_RDI, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11,
        UC_X86_REG_R12, UC_X86_REG_R13, UC_X86_REG_R14, UC_X86_REG_R15]

def operands(code):
    rex = code[0]
    modrm = code[2]
    target = ((modrm >> 3) & 7) | (8 if rex & 4 else 0)
    base = (modrm & 7) | (8 if rex & 1 else 0)
    return target, base

def run(at, code, stub, regs, eflags, stop):
    mu = Uc(UC_ARCH_X86, UC_MODE_64)
    mu.mem_map(at & ~0xfff, 0x2000)
    mu.mem_map(STACK - 0x10000, 0x20000)
    if stub:
        mu.mem_map(STUB, 0x1000)
        mu.mem_write(STUB, stub)
    mu.mem_write(at, code)
    mu.mem_write(STACK, bytes(random.Random(7).getrandbits(8) for _ in range(0x200)))
    for r, v in zip(GPRS, regs): mu.reg_write(r, v)
    mu.reg_write(UC_X86_REG_RSP, STACK + 0x100)
    mu.reg_write(UC_X86_REG_EFLAGS, eflags)
    mu.emu_start(at, stop, count=32)
    return [mu.reg_read(r) for r in GPRS], mu.reg_read(UC_X86_REG_EFLAGS), bytes(mu.mem_read(STACK + 0x100, 0x100))

lines = [l for l in subprocess.run([str(exe), '--emit'], capture_output=True, text=True, check=True).stdout.split('\n') if l]
rng = random.Random(1)
checked = 0
for line in lines:
    rva, relative, offset, original, stub = line.split()
    rva, relative, offset = int(rva, 16), relative == '1', int(offset, 16)
    original, stub = bytes.fromhex(original), bytes.fromhex(stub)
    at = IMAGE + rva
    target, base = operands(original)
    call = bytes([0xe8]) + (STUB - (at + 5)).to_bytes(4, 'little', signed=True) + b'\x90\x90'
    for bank in ((0,) if relative else (0, 1)):
        for trial in range(8):
            regs = [rng.getrandbits(64) for _ in GPRS]
            if not relative: regs[base] = IMAGE + ROOT + bank * STRIDE
            eflags = 0x202 | rng.choice([0, 0x1, 0x40, 0x80, 0x801, 0x8d5])
            before, flags0, stack0 = run(at, original, None, regs, eflags, at + len(original))
            after, flags1, stack1 = run(at, call, stub, regs, eflags, at + 7)
            expected = before[target] - (IMAGE + MENUS) + FAR
            assert after[target] == expected, (hex(rva), bank, hex(after[target]), hex(expected))
            for i, (a, b) in enumerate(zip(before, after)):
                if i != target: assert a == b, (hex(rva), 'register', i)
            assert flags0 == flags1, (hex(rva), 'flags')
            assert stack0 == stack1, (hex(rva), 'stack above RSP')
            checked += 1
print(f'Menu capacity stubs: {len(lines)} sites, {checked} emulated cases matched (row address moved to far storage; registers, flags, stack kept)')
