"""Emulate every far weapon-table stub against its original instruction.

For each verified site in both Steam builds, the original instruction is run
with its displacement retargeted to near storage N, and the generated stub is
run through a 5-byte call with far storage A. Registers, flags, the touched
table memory and the stack above RSP must match (address results may differ
only by A - N). Requires the BO3 diagnostic venv (unicorn).
"""
import random, struct, subprocess, sys
from pathlib import Path
from unicorn import Uc, UC_ARCH_X86, UC_MODE_64
from unicorn.x86_const import *

root = Path(__file__).resolve().parents[1]
exe = root / 'native/build/Release/far_access_test.exe'
lines = subprocess.run([str(exe), '--emit'], capture_output=True, text=True, check=True).stdout.split('\n')
FAR = 0x00007f1200000000
IMAGE = 0x140000000
NEAR = IMAGE + 0x30000000          # near storage, within rel32 of the image
STUB = IMAGE + 0x40000000          # near stub arena
STACK = 0x10000000
BANK_STRIDE = 0x45fe00             # BG-cache server/client bank stride
GPRS = [UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RBX, UC_X86_REG_RSP, UC_X86_REG_RBP,
        UC_X86_REG_RSI, UC_X86_REG_RDI, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11,
        UC_X86_REG_R12, UC_X86_REG_R13, UC_X86_REG_R14, UC_X86_REG_R15]
FLAGS = 0x8d5  # CF PF AF ZF SF OF

def decode(code):
    at = 0
    rex = 0
    if code[at] & 0xf0 == 0x40: rex = code[at]; at += 1
    op = code[at]; at += 1
    modrm = code[at]; at += 1
    mod, reg, rm = modrm >> 6, (modrm >> 3) & 7, modrm & 7
    base = index = None
    if op == 0x81: return op, None, None, 0, (rm | (8 if rex & 1 else 0)), at
    if mod == 0 and rm == 5: return op, None, None, 0, None, at
    if rm == 4:
        sib = code[at]; at += 1
        idx = ((sib >> 3) & 7) | (8 if rex & 2 else 0)
        index = None if idx == 4 else idx
        base = (sib & 7) | (8 if rex & 1 else 0)
        return op, base, index, sib >> 6, None, at
    return op, rm | (8 if rex & 1 else 0), None, 0, None, at

def run(code_at, code, stub, regs, eflags, region, data, stop):
    mu = Uc(UC_ARCH_X86, UC_MODE_64)
    for base, size in ((code_at & ~0xfff, 0x2000), (STACK - 0x10000, 0x20000), (region, 0x400000)):
        mu.mem_map(base, size)
    if stub: mu.mem_map(STUB, 0x1000); mu.mem_write(STUB, stub)
    mu.mem_write(code_at, code)
    mu.mem_write(region, data)
    stack = bytes(random.Random(7).getrandbits(8) for _ in range(0x200))
    mu.mem_write(STACK, stack)
    for r, v in zip(GPRS, regs): mu.reg_write(r, v)
    mu.reg_write(UC_X86_REG_RSP, STACK + 0x100)
    mu.reg_write(UC_X86_REG_EFLAGS, eflags)
    mu.emu_start(code_at, stop, count=64)
    out = [mu.reg_read(r) for r in GPRS]
    return out, mu.reg_read(UC_X86_REG_EFLAGS), bytes(mu.mem_read(region, 0x400000)), bytes(mu.mem_read(STACK + 0x100, 0x100))

checked = 0
rng = random.Random(1234)
for line in filter(None, lines):
    build, rva, size, relative, subtract, offset, original, stub, push = line.split()
    rva, size, relative, subtract, offset = int(rva, 16), int(size), relative == '1', int(subtract, 16), int(offset, 16)
    original, stub = bytes.fromhex(original), bytes.fromhex(stub)
    op, base, index, scale, adjusted, disp_at = decode(original)
    site = IMAGE + rva
    # Storage region pages: map 4 MB around the target in both runs.
    near_target = NEAR + offset
    far_target = FAR + offset
    near_region = near_target & ~0xfff
    far_region = far_target & ~0xfff
    for trial in range(8):
        regs = [rng.getrandbits(64) for _ in GPRS]
        eflags = 0x202 | rng.choice([0, 1, 0x40, 0x80, 0x800, 0x8d5])
        held = IMAGE + subtract
        # Per-bank sites (subtract set) hold root + bank * stride: alternate
        # banks so the stub must keep the live instance, not bank 0.
        live = held + (trial & 1) * BANK_STRIDE if subtract else held
        if base is not None: regs[base] = live
        if adjusted is not None: regs[adjusted] = live
        if index is not None: regs[index] = rng.randrange(0, 0x100)
        # Near version: the same instruction, displacement retargeted to N.
        near = bytearray(original)
        if op == 0x81 or base is not None: disp = near_target - held
        else: disp = near_target - (site + size)
        struct.pack_into('<i', near, disp_at, disp)
        data = rng.randbytes(0x400000)
        n_regs, n_flags, n_mem, n_stack = run(site, bytes(near), None, regs, eflags, near_region, data, site + size)
        call = bytearray(b'\x90' * size)
        call[0] = 0xe8
        struct.pack_into('<i', call, 1, STUB - (site + 5))
        f_regs, f_flags, f_mem, f_stack = run(site, bytes(call), stub, regs, eflags, far_region, data, site + size)
        for i, (a, b) in enumerate(zip(n_regs, f_regs)):
            if a != b and not (a - near_target == b - far_target):
                sys.exit(f'{build} {rva:x}: register {i} differs {a:x} vs {b:x}')
        if (n_flags & FLAGS) != (f_flags & FLAGS): sys.exit(f'{build} {rva:x}: flags differ {n_flags:x} vs {f_flags:x}')
        if n_mem != f_mem: sys.exit(f'{build} {rva:x}: table memory differs')
        if n_stack != f_stack: sys.exit(f'{build} {rva:x}: stack above RSP changed')
        checked += 1
print(f'Far access emulation: {len(list(filter(None, lines)))} site/build pairs x 8 randomized trials ({checked} runs) matched '
      'registers, flags, table memory and caller stack.')
