#!/usr/bin/env python3
"""
Generate authentic x86-64 Orbis ELF64 homebrew test binaries, PARAM.SFO files,
and a sample unencrypted fPKG container into app/src/main/assets/homebrew/.

Every .elf emitted here contains REAL x86-64 machine code with standard SysV/Orbis
ELF64 headers, PT_LOAD segments, PT_DYNAMIC, R_X86_64_JUMP_SLOT PLT relocations,
and real Orbis SHA-1 NID symbol names resolved at runtime by Gunther's HLE linker.
"""

import base64
import hashlib
import os
import struct
import sys

ORBIS_NID_SUFFIX = bytes([
    0x51, 0x8D, 0x64, 0xA6, 0x35, 0xDE, 0xD8, 0xC1,
    0xE6, 0xB0, 0x39, 0xB1, 0xC3, 0xE5, 0x52, 0x30,
])
NID_B64 = str.maketrans("/", "-")


def compute_orbis_nid(name: str) -> str:
    d = hashlib.sha1(name.encode("ascii") + ORBIS_NID_SUFFIX).digest()
    rev = d[:8][::-1]
    return base64.b64encode(rev).decode("ascii").rstrip("=").translate(NID_B64)


# ---------------------------------------------------------------------------
# Clean, verified minimal x86-64 assembler with label fixups & RIP-rel support
# ---------------------------------------------------------------------------
REG = {
    "rax": 0, "rcx": 1, "rdx": 2, "rbx": 3,
    "rsp": 4, "rbp": 5, "rsi": 6, "rdi": 7,
    "r8": 8, "r9": 9, "r10": 10, "r11": 11,
    "r12": 12, "r13": 13, "r14": 14, "r15": 15,
    "eax": 0, "ecx": 1, "edx": 2, "ebx": 3,
    "esp": 4, "ebp": 5, "esi": 6, "edi": 7,
    "r8d": 8, "r9d": 9, "r10d": 10, "r11d": 11,
    "r12d": 12, "r13d": 13, "r14d": 14, "r15d": 15,
}
XMM = {f"xmm{i}": i for i in range(16)}


class Asm:
    def __init__(self, base_vaddr=0x400000):
        self.base = base_vaddr
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []  # (offset, kind, target, extra)

    def pos(self) -> int:
        return len(self.buf)

    def label(self, name: str):
        self.labels[name] = len(self.buf)

    def align(self, n: int):
        while len(self.buf) % n != 0:
            self.buf.append(0x90)

    def emit(self, *bs):
        for b in bs:
            self.buf.append(b & 0xFF)

    def emit_bytes(self, data: bytes):
        self.buf.extend(data)

    def u32(self, v: int):
        self.buf.extend(struct.pack("<I", v & 0xFFFFFFFF))

    def i32(self, v: int):
        self.buf.extend(struct.pack("<i", v))

    def u64(self, v: int):
        self.buf.extend(struct.pack("<Q", v & 0xFFFFFFFFFFFFFFFF))

    def _rex(self, w=0, r=0, x=0, b=0):
        v = 0x40 | (w << 3) | (r << 2) | (x << 1) | b
        if v != 0x40:
            self.emit(v)

    def push(self, r: str):
        ri = REG[r]
        if ri >= 8:
            self.emit(0x41)
        self.emit(0x50 + (ri & 7))

    def pop(self, r: str):
        ri = REG[r]
        if ri >= 8:
            self.emit(0x41)
        self.emit(0x58 + (ri & 7))

    def ret(self):
        self.emit(0xC3)

    def nop(self):
        self.emit(0x90)

    def hlt(self):
        self.emit(0xF4)

    def cpuid(self):
        self.emit(0x0F, 0xA2)

    def mov_r64_imm64(self, r: str, val: int):
        ri = REG[r]
        self._rex(w=1, b=ri >> 3)
        self.emit(0xB8 + (ri & 7))
        self.u64(val)

    def mov_r32_imm32(self, r: str, val: int):
        ri = REG[r]
        if ri >= 8:
            self.emit(0x41)
        self.emit(0xB8 + (ri & 7))
        self.u32(val)

    def mov_r64_r64(self, dst: str, src: str):
        d, s = REG[dst], REG[src]
        self._rex(w=1, r=s >> 3, b=d >> 3)
        self.emit(0x89, 0xC0 | ((s & 7) << 3) | (d & 7))

    def mov_r32_r32(self, dst: str, src: str):
        d, s = REG[dst], REG[src]
        if d >= 8 or s >= 8:
            self._rex(r=s >> 3, b=d >> 3)
        self.emit(0x89, 0xC0 | ((s & 7) << 3) | (d & 7))

    def mov_r64_mem(self, dst: str, base: str, disp: int = 0):
        d, b = REG[dst], REG[base]
        self._rex(w=1, r=d >> 3, b=b >> 3)
        self.emit(0x8B)
        self._modrm_disp(d & 7, b & 7, disp)

    def mov_mem_r64(self, base: str, src: str, disp: int = 0):
        b, s = REG[base], REG[src]
        self._rex(w=1, r=s >> 3, b=b >> 3)
        self.emit(0x89)
        self._modrm_disp(s & 7, b & 7, disp)

    def mov_r32_mem(self, dst: str, base: str, disp: int = 0):
        d, b = REG[dst], REG[base]
        if d >= 8 or b >= 8:
            self._rex(r=d >> 3, b=b >> 3)
        self.emit(0x8B)
        self._modrm_disp(d & 7, b & 7, disp)

    def mov_mem_r32(self, base: str, src: str, disp: int = 0):
        b, s = REG[base], REG[src]
        if b >= 8 or s >= 8:
            self._rex(r=s >> 3, b=b >> 3)
        self.emit(0x89)
        self._modrm_disp(s & 7, b & 7, disp)

    def mov_mem_imm32(self, base: str, imm: int, disp: int = 0):
        b = REG[base]
        if b >= 8:
            self._rex(b=1)
        self.emit(0xC7)
        self._modrm_disp(0, b & 7, disp)
        self.u32(imm)

    def mov_mem64_imm32(self, base: str, imm: int, disp: int = 0):
        b = REG[base]
        self._rex(w=1, b=b >> 3)
        self.emit(0xC7)
        self._modrm_disp(0, b & 7, disp)
        self.i32(imm)

    def mov_fs0_r64(self, dst: str):
        # mov dst, fs:[0]
        d = REG[dst]
        self.emit(0x64)
        self._rex(w=1, r=d >> 3)
        self.emit(0x8B, ((d & 7) << 3) | 4, 0x25)
        self.i32(0)

    def _modrm_disp(self, reg: int, rm: int, disp: int):
        if rm == 4:  # RSP/R12 needs SIB 0x24
            if disp == 0:
                self.emit((0 << 6) | (reg << 3) | 4, 0x24)
            elif -128 <= disp <= 127:
                self.emit((1 << 6) | (reg << 3) | 4, 0x24, disp & 0xFF)
            else:
                self.emit((2 << 6) | (reg << 3) | 4, 0x24)
                self.i32(disp)
        elif disp == 0 and rm != 5:
            self.emit((0 << 6) | (reg << 3) | rm)
        elif -128 <= disp <= 127:
            self.emit((1 << 6) | (reg << 3) | rm, disp & 0xFF)
        else:
            self.emit((2 << 6) | (reg << 3) | rm)
            self.i32(disp)

    def lea_r64_rip(self, dst: str, label: str):
        d = REG[dst]
        self._rex(w=1, r=d >> 3)
        self.emit(0x8D, ((d & 7) << 3) | 5)
        self.fixups.append((len(self.buf), "rel32", label, 0))
        self.i32(0)

    def _alu_r64_r64(self, op_ext: int, dst: str, src: str):
        d, s = REG[dst], REG[src]
        self._rex(w=1, r=s >> 3, b=d >> 3)
        self.emit(op_ext * 8 + 1, 0xC0 | ((s & 7) << 3) | (d & 7))

    def _alu_r32_r32(self, op_ext: int, dst: str, src: str):
        d, s = REG[dst], REG[src]
        if d >= 8 or s >= 8:
            self._rex(r=s >> 3, b=d >> 3)
        self.emit(op_ext * 8 + 1, 0xC0 | ((s & 7) << 3) | (d & 7))

    def _alu_r64_imm32(self, op_ext: int, dst: str, imm: int):
        d = REG[dst]
        self._rex(w=1, b=d >> 3)
        if -128 <= imm <= 127:
            self.emit(0x83, 0xC0 | (op_ext << 3) | (d & 7), imm & 0xFF)
        else:
            self.emit(0x81, 0xC0 | (op_ext << 3) | (d & 7))
            self.i32(imm)

    def _alu_r32_imm32(self, op_ext: int, dst: str, imm: int):
        d = REG[dst]
        if d >= 8:
            self._rex(b=1)
        if -128 <= imm <= 127:
            self.emit(0x83, 0xC0 | (op_ext << 3) | (d & 7), imm & 0xFF)
        else:
            self.emit(0x81, 0xC0 | (op_ext << 3) | (d & 7))
            self.u32(imm & 0xFFFFFFFF)

    def add_r64_r64(self, d, s): self._alu_r64_r64(0, d, s)
    def or_r64_r64(self, d, s):  self._alu_r64_r64(1, d, s)
    def and_r64_r64(self, d, s): self._alu_r64_r64(4, d, s)
    def sub_r64_r64(self, d, s): self._alu_r64_r64(5, d, s)
    def xor_r64_r64(self, d, s): self._alu_r64_r64(6, d, s)
    def cmp_r64_r64(self, d, s): self._alu_r64_r64(7, d, s)

    def add_r32_r32(self, d, s): self._alu_r32_r32(0, d, s)
    def or_r32_r32(self, d, s):  self._alu_r32_r32(1, d, s)
    def and_r32_r32(self, d, s): self._alu_r32_r32(4, d, s)
    def sub_r32_r32(self, d, s): self._alu_r32_r32(5, d, s)
    def xor_r32_r32(self, d, s): self._alu_r32_r32(6, d, s)
    def cmp_r32_r32(self, d, s): self._alu_r32_r32(7, d, s)

    def add_r64_imm(self, d, v): self._alu_r64_imm32(0, d, v)
    def and_r64_imm(self, d, v): self._alu_r64_imm32(4, d, v)
    def sub_r64_imm(self, d, v): self._alu_r64_imm32(5, d, v)
    def cmp_r64_imm(self, d, v): self._alu_r64_imm32(7, d, v)

    def add_r32_imm(self, d, v): self._alu_r32_imm32(0, d, v)
    def or_r32_imm(self, d, v):  self._alu_r32_imm32(1, d, v)
    def and_r32_imm(self, d, v): self._alu_r32_imm32(4, d, v)
    def sub_r32_imm(self, d, v): self._alu_r32_imm32(5, d, v)
    def cmp_r32_imm(self, d, v): self._alu_r32_imm32(7, d, v)

    def test_r32_imm(self, d, v):
        di = REG[d]
        if di >= 8:
            self._rex(b=1)
        self.emit(0xF7, 0xC0 | (di & 7))
        self.u32(v)

    def imul_r64_r64(self, dst: str, src: str):
        d, s = REG[dst], REG[src]
        self._rex(w=1, r=d >> 3, b=s >> 3)
        self.emit(0x0F, 0xAF, 0xC0 | ((d & 7) << 3) | (s & 7))

    def imul_r32_r32(self, dst: str, src: str):
        d, s = REG[dst], REG[src]
        if d >= 8 or s >= 8:
            self._rex(r=d >> 3, b=s >> 3)
        self.emit(0x0F, 0xAF, 0xC0 | ((d & 7) << 3) | (s & 7))

    def shl_r32_imm(self, d: str, cnt: int):
        di = REG[d]
        if di >= 8: self._rex(b=1)
        self.emit(0xC1, 0xE0 | (di & 7), cnt & 31)

    def shr_r32_imm(self, d: str, cnt: int):
        di = REG[d]
        if di >= 8: self._rex(b=1)
        self.emit(0xC1, 0xE8 | (di & 7), cnt & 31)

    def shl_r64_imm(self, d: str, cnt: int):
        di = REG[d]
        self._rex(w=1, b=di >> 3)
        self.emit(0xC1, 0xE0 | (di & 7), cnt & 63)

    def shr_r64_imm(self, d: str, cnt: int):
        di = REG[d]
        self._rex(w=1, b=di >> 3)
        self.emit(0xC1, 0xE8 | (di & 7), cnt & 63)

    def idiv_r64(self, d: str):
        di = REG[d]
        self._rex(w=1, b=di >> 3)
        self.emit(0xF7, 0xF8 | (di & 7))

    def cqo(self):
        self.emit(0x48, 0x99)

    def movzx_r32_mem8(self, dst: str, base: str, disp: int = 0):
        d, b = REG[dst], REG[base]
        if d >= 8 or b >= 8:
            self._rex(r=d >> 3, b=b >> 3)
        self.emit(0x0F, 0xB6)
        self._modrm_disp(d & 7, b & 7, disp)

    def mov_mem8_r32(self, base: str, src: str, disp: int = 0):
        b, s = REG[base], REG[src]
        if b >= 8 or s >= 8 or s >= 4:
            self._rex(r=s >> 3, b=b >> 3)
        self.emit(0x88)
        self._modrm_disp(s & 7, b & 7, disp)

    # SSE2 scalar float instructions
    def movss_xmm_rip(self, dst: str, label: str):
        d = XMM[dst]
        self.emit(0xF3)
        if d >= 8: self._rex(r=1)
        self.emit(0x0F, 0x10, ((d & 7) << 3) | 5)
        self.fixups.append((len(self.buf), "rel32", label, 0))
        self.i32(0)

    def movss_xmm_mem(self, dst: str, base: str, disp: int = 0):
        d, b = XMM[dst], REG[base]
        self.emit(0xF3)
        if d >= 8 or b >= 8: self._rex(r=d >> 3, b=b >> 3)
        self.emit(0x0F, 0x10)
        self._modrm_disp(d & 7, b & 7, disp)

    def movss_mem_xmm(self, base: str, src: str, disp: int = 0):
        b, s = REG[base], XMM[src]
        self.emit(0xF3)
        if b >= 8 or s >= 8: self._rex(r=s >> 3, b=b >> 3)
        self.emit(0x0F, 0x11)
        self._modrm_disp(s & 7, b & 7, disp)

    def movss_xmm_xmm(self, dst: str, src: str):
        d, s = XMM[dst], XMM[src]
        self.emit(0xF3)
        if d >= 8 or s >= 8: self._rex(r=d >> 3, b=s >> 3)
        self.emit(0x0F, 0x10, 0xC0 | ((d & 7) << 3) | (s & 7))

    def _sse_ss(self, op2: int, dst: str, src: str):
        d, s = XMM[dst], XMM[src]
        self.emit(0xF3)
        if d >= 8 or s >= 8: self._rex(r=d >> 3, b=s >> 3)
        self.emit(0x0F, op2, 0xC0 | ((d & 7) << 3) | (s & 7))

    def addss(self, d, s): self._sse_ss(0x58, d, s)
    def mulss(self, d, s): self._sse_ss(0x59, d, s)
    def subss(self, d, s): self._sse_ss(0x5C, d, s)
    def divss(self, d, s): self._sse_ss(0x5E, d, s)
    def sqrtss(self, d, s): self._sse_ss(0x51, d, s)

    def cvtsi2ss(self, dst: str, src: str):
        d, s = XMM[dst], REG[src]
        self.emit(0xF3)
        if d >= 8 or s >= 8: self._rex(r=d >> 3, b=s >> 3)
        self.emit(0x0F, 0x2A, 0xC0 | ((d & 7) << 3) | (s & 7))

    def cvttss2si(self, dst: str, src: str):
        d, s = REG[dst], XMM[src]
        self.emit(0xF3)
        if d >= 8 or s >= 8: self._rex(r=d >> 3, b=s >> 3)
        self.emit(0x0F, 0x2C, 0xC0 | ((d & 7) << 3) | (s & 7))

    def ucomiss(self, a: str, b: str):
        ai, bi = XMM[a], XMM[b]
        if ai >= 8 or bi >= 8: self._rex(r=ai >> 3, b=bi >> 3)
        self.emit(0x0F, 0x2E, 0xC0 | ((ai & 7) << 3) | (bi & 7))

    def pxor(self, d: str, s: str):
        di, si = XMM[d], XMM[s]
        self.emit(0x66)
        if di >= 8 or si >= 8: self._rex(r=di >> 3, b=si >> 3)
        self.emit(0x0F, 0xEF, 0xC0 | ((di & 7) << 3) | (si & 7))

    def paddd(self, d: str, s: str):
        di, si = XMM[d], XMM[s]
        self.emit(0x66)
        if di >= 8 or si >= 8: self._rex(r=di >> 3, b=si >> 3)
        self.emit(0x0F, 0xFE, 0xC0 | ((di & 7) << 3) | (si & 7))

    def movd_xmm_r32(self, d: str, s: str):
        di, si = XMM[d], REG[s]
        self.emit(0x66)
        if di >= 8 or si >= 8: self._rex(r=di >> 3, b=si >> 3)
        self.emit(0x0F, 0x6E, 0xC0 | ((di & 7) << 3) | (si & 7))

    def movd_r32_xmm(self, d: str, s: str):
        di, si = REG[d], XMM[s]
        self.emit(0x66)
        if di >= 8 or si >= 8: self._rex(r=si >> 3, b=di >> 3)
        self.emit(0x0F, 0x7E, 0xC0 | ((si & 7) << 3) | (di & 7))

    # Control flow
    def call(self, label: str):
        self.emit(0xE8)
        self.fixups.append((len(self.buf), "rel32", label, 0))
        self.i32(0)

    def jmp(self, label: str):
        self.emit(0xE9)
        self.fixups.append((len(self.buf), "rel32", label, 0))
        self.i32(0)

    def jcc(self, cc: int, label: str):
        self.emit(0x0F, 0x80 | (cc & 0xF))
        self.fixups.append((len(self.buf), "rel32", label, 0))
        self.i32(0)

    def je(self, l):  self.jcc(0x4, l)
    def jne(self, l): self.jcc(0x5, l)
    def jl(self, l):  self.jcc(0xC, l)
    def jge(self, l): self.jcc(0xD, l)
    def jle(self, l): self.jcc(0xE, l)
    def jg(self, l):  self.jcc(0xF, l)
    def jb(self, l):  self.jcc(0x2, l)
    def jae(self, l): self.jcc(0x3, l)

    def jmp_rip_ind(self, label: str):
        # jmp qword ptr [rip + disp32]  (classic PLT thunk!)
        self.emit(0xFF, 0x25)
        self.fixups.append((len(self.buf), "rel32", label, 0))
        self.i32(0)

    def f32(self, v: float):
        self.buf.extend(struct.pack("<f", v))

    def cstr(self, s: str):
        self.buf.extend(s.encode("ascii") + b"\x00")

    def finalize(self) -> bytes:
        for off, kind, target, extra in self.fixups:
            if target not in self.labels:
                raise KeyError(f"Undefined label: {target}")
            t = self.labels[target]
            if kind == "rel32":
                disp = t - (off + 4) + extra
                struct.pack_into("<i", self.buf, off, disp)
        return bytes(self.buf)


# ---------------------------------------------------------------------------
# ELF64 builder with real Orbis NIDs + PT_DYNAMIC + GOT/PLT JUMP_SLOT relocs
# ---------------------------------------------------------------------------
def build_orbis_elf64(asm: Asm, imports: list[str], needed_libs: list[str], bss_size: int = 0x100000) -> bytes:
    """
    Memory layout (ET_DYN biased to kDefaultExeBase = 0x400000):
      0x0000: ELF64 header (64) + 3 program headers (168)
      0x1000: .text + .rodata + PLT stubs (PF_R | PF_X)
      0x4000: .got.plt + .dynamic + .dynstr + .dynsym + .rela.plt (PF_R | PF_W)
      0x8000: .bss (memsz = bss_size, filesz = 0, PF_R | PF_W)
    """
    data_vaddr = 0x4000
    got_vaddr = data_vaddr

    # Emit PLT stubs at end of code section referencing got_vaddr + idx * 8
    asm.align(16)
    for idx, sym in enumerate(imports):
        asm.label(f"plt_{sym}")
        # jmp qword ptr [rip + disp] targeting (got_vaddr + idx*8)
        slot_vaddr = got_vaddr + idx * 8
        asm.emit(0xFF, 0x25)
        cur_next = asm.pos() + 4
        asm.i32(slot_vaddr - (0x1000 + cur_next))
        asm.align(16)

    code_bytes = asm.finalize()
    if len(code_bytes) > 0x3000:
        raise RuntimeError(f"Code section too large: {len(code_bytes)} bytes")

    # Build .dynstr
    dynstr = bytearray(b"\x00")
    lib_offs = []
    for lib in needed_libs:
        lib_offs.append(len(dynstr))
        dynstr.extend(lib.encode("ascii") + b"\x00")
    sym_name_offs = []
    for sym in imports:
        nid = compute_orbis_nid(sym)
        sym_name_offs.append(len(dynstr))
        dynstr.extend(nid.encode("ascii") + b"\x00")

    # Build .dynsym (entry 0 = STN_UNDEF)
    dynsym = bytearray(24)
    for off in sym_name_offs:
        dynsym.extend(struct.pack("<IBBHQQ", off, 0x12, 0, 0, 0, 0))

    # Build .rela.plt (R_X86_64_JUMP_SLOT = 7)
    rela = bytearray()
    for idx in range(len(imports)):
        slot_vaddr = got_vaddr + idx * 8
        info = ((idx + 1) << 32) | 7
        rela.extend(struct.pack("<QQq", slot_vaddr, info, 0))

    # Layout inside data segment (starts at 0x4000)
    got_size = max(8, len(imports) * 8)
    dyn_off_in_data = (got_size + 15) & ~15
    # Dynamic entries count: needed + strtab + strsz + symtab + jmprel + pltrelsz + null
    dyn_count = len(needed_libs) + 6 + 1
    strtab_off_in_data = dyn_off_in_data + dyn_count * 16
    symtab_off_in_data = (strtab_off_in_data + len(dynstr) + 15) & ~15
    rela_off_in_data = (symtab_off_in_data + len(dynsym) + 15) & ~15

    strtab_vaddr = data_vaddr + strtab_off_in_data
    symtab_vaddr = data_vaddr + symtab_off_in_data
    rela_vaddr = data_vaddr + rela_off_in_data
    dyn_vaddr = data_vaddr + dyn_off_in_data

    dynamic = bytearray()
    for loff in lib_offs:
        dynamic.extend(struct.pack("<QQ", 1, loff))  # DT_NEEDED
    dynamic.extend(struct.pack("<QQ", 5, strtab_vaddr))      # DT_STRTAB
    dynamic.extend(struct.pack("<QQ", 10, len(dynstr)))      # DT_STRSZ
    dynamic.extend(struct.pack("<QQ", 6, symtab_vaddr))      # DT_SYMTAB
    dynamic.extend(struct.pack("<QQ", 23, rela_vaddr))       # DT_JMPREL
    dynamic.extend(struct.pack("<QQ", 2, len(rela)))         # DT_PLTRELSZ
    dynamic.extend(struct.pack("<QQ", 0, 0))                 # DT_NULL

    data_seg = bytearray(rela_off_in_data + len(rela))
    data_seg[dyn_off_in_data:dyn_off_in_data + len(dynamic)] = dynamic
    data_seg[strtab_off_in_data:strtab_off_in_data + len(dynstr)] = dynstr
    data_seg[symtab_off_in_data:symtab_off_in_data + len(dynsym)] = dynsym
    data_seg[rela_off_in_data:rela_off_in_data + len(rela)] = rela

    bss_vaddr = 0x4000 + ((len(data_seg) + 0xFFF) & ~0xFFF)
    if bss_vaddr < 0x8000:
        bss_vaddr = 0x8000

    # Assemble final ELF64 file
    out = bytearray(0x4000 + len(data_seg))
    entry = 0x1000 + asm.labels["_start"]

    # ELF64 header
    e_ident = b"\x7fELF\x02\x01\x01" + b"\x00" * 9
    phnum = 4  # LOAD text, LOAD data, LOAD bss, DYNAMIC
    out[0:64] = struct.pack(
        "<16sHHIQQQIHHHHHH",
        e_ident, 3, 62, 1, entry, 64, 0, 0, 64, 56, phnum, 0, 0, 0
    )
    # PH0: LOAD text (PF_R | PF_X = 5)
    ph0 = struct.pack("<IIQQQQQQ", 1, 5, 0x1000, 0x1000, 0x1000, len(code_bytes), len(code_bytes), 0x1000)
    # PH1: LOAD data (PF_R | PF_W = 6)
    ph1 = struct.pack("<IIQQQQQQ", 1, 6, 0x4000, data_vaddr, data_vaddr, len(data_seg), len(data_seg), 0x1000)
    # PH2: LOAD bss (PF_R | PF_W = 6)
    ph2 = struct.pack("<IIQQQQQQ", 1, 6, 0x4000, bss_vaddr, bss_vaddr, 0, bss_size, 0x1000)
    # PH3: DYNAMIC
    ph3 = struct.pack("<IIQQQQQQ", 2, 6, 0x4000 + dyn_off_in_data, dyn_vaddr, dyn_vaddr, len(dynamic), len(dynamic), 8)
    out[64:64 + 56 * 4] = ph0 + ph1 + ph2 + ph3

    out[0x1000:0x1000 + len(code_bytes)] = code_bytes
    out[0x4000:0x4000 + len(data_seg)] = data_seg
    return bytes(out)


# ---------------------------------------------------------------------------
# PARAM.SFO & fPKG builders (authentic PS4 binary formats)
# ---------------------------------------------------------------------------
def build_sfo(params: dict) -> bytes:
    keys = sorted(params.keys())
    key_tab = bytearray()
    data_tab = bytearray()
    entries = []
    for k in keys:
        v = params[k]
        koff = len(key_tab)
        key_tab.extend(k.encode("ascii") + b"\x00")
        doff = len(data_tab)
        if isinstance(v, int):
            fmt = 0x0404
            raw = struct.pack("<I", v)
            dlen = dmax = 4
        else:
            fmt = 0x0204
            raw = v.encode("utf-8") + b"\x00"
            dlen = len(raw)
            dmax = (dlen + 3) & ~3
            raw = raw.ljust(dmax, b"\x00")
        data_tab.extend(raw)
        entries.append((koff, fmt, dlen, dmax, doff))

    key_table_start = 20 + len(entries) * 16
    data_table_start = (key_table_start + len(key_tab) + 3) & ~3
    out = bytearray(data_table_start + len(data_tab))
    struct.pack_into("<IIIII", out, 0, 0x46535000, 0x00000101, key_table_start, data_table_start, len(entries))
    for i, (koff, fmt, dlen, dmax, doff) in enumerate(entries):
        struct.pack_into("<HHIII", out, 20 + i * 16, koff, fmt, dlen, dmax, doff)
    out[key_table_start:key_table_start + len(key_tab)] = key_tab
    out[data_table_start:data_table_start + len(data_tab)] = data_tab
    return bytes(out)


def build_sample_fpkg(sfo_bytes: bytes, content_id: str) -> bytes:
    # Unencrypted sample fPKG container header + entry table + param.sfo for inspector testing
    entry_table_off = 0x2000
    sfo_off = 0x2100
    total = sfo_off + ((len(sfo_bytes) + 0xFF) & ~0xFF)
    out = bytearray(total)
    struct.pack_into(">I", out, 0x00, 0x7F434E54)  # \x7FCNT
    struct.pack_into(">I", out, 0x04, 0x00000000)  # fPKG flags (unencrypted demo)
    struct.pack_into(">I", out, 0x10, 2)           # entryCount = 2
    struct.pack_into(">H", out, 0x14, 1)           # scEntryCount = 1
    struct.pack_into(">I", out, 0x18, entry_table_off)
    struct.pack_into(">I", out, 0x28, 0x0000000F)  # DRM free/local
    struct.pack_into(">I", out, 0x2C, 0x0000001A)  # App content
    cid_b = content_id.encode("ascii")[:36]
    out[0x40:0x40 + len(cid_b)] = cid_b
    struct.pack_into(">QQ", out, 0x408, 0x2000, len(sfo_bytes) + 0x100)

    # Entry 0: entry_names (0x0200)
    names_off = 0x2060
    names = b"\x00param.sfo\x00icon0.png\x00"
    out[names_off:names_off + len(names)] = names
    struct.pack_into(">IIIIII", out, entry_table_off + 0, 0x0200, 0, 0, 0, names_off, len(names))
    # Entry 1: param.sfo (0x1000), flags1=0 (unencrypted)
    struct.pack_into(">IIIIII", out, entry_table_off + 32, 0x1000, 1, 0, 0, sfo_off, len(sfo_bytes))
    out[sfo_off:sfo_off + len(sfo_bytes)] = sfo_bytes
    return bytes(out)


def pm4_hdr(opcode: int, payload_dwords: int) -> int:
    count = payload_dwords - 1 if payload_dwords > 0 else 0
    return (3 << 30) | ((count & 0x3FFF) << 16) | ((opcode & 0xFF) << 8)


# ---------------------------------------------------------------------------
# Demo 1: Orbis 3D Cube (GnmDriver + PM4 Type-3 + SSE2 + DualShock 4 + Audio)
# ---------------------------------------------------------------------------
def build_orbis_cube() -> bytes:
    a = Asm()
    imports = [
        "sceSysmoduleLoadModule",
        "sceUserServiceInitialize",
        "sceVideoOutOpen",
        "scePadInit",
        "scePadOpen",
        "scePadReadState",
        "scePadSetLightBar",
        "sceAudioOutInit",
        "sceAudioOutOpen",
        "sceAudioOutOutput",
        "sceGnmSubmitAndFlipCommandBuffers",
        "sinf",
        "cosf",
        "puts",
    ]
    needed = ["libSceGnmDriver.sprx", "libSceVideoOut.sprx", "libScePad.sprx", "libSceAudioOut.sprx", "libSceLibcInternal.sprx"]

    a.label("_start")
    a.sub_r64_imm("rsp", 8)  # align stack to 16 bytes on entry (call pushes 8)

    # Boot banner
    a.lea_r64_rip("rdi", "str_banner")
    a.call("plt_puts")

    # Initialize Orbis modules
    a.mov_r32_imm32("edi", 0x0011)
    a.call("plt_sceSysmoduleLoadModule")
    a.mov_r32_imm32("edi", 0)
    a.call("plt_sceUserServiceInitialize")
    a.mov_r32_imm32("edi", 0xFF)
    a.mov_r32_imm32("esi", 0)
    a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 0)
    a.call("plt_sceVideoOutOpen")
    a.mov_r64_r64("r12", "rax")  # r12 = videoHandle

    a.call("plt_scePadInit")
    a.mov_r32_imm32("edi", 1)
    a.mov_r32_imm32("esi", 0)
    a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 0)
    a.call("plt_scePadOpen")
    a.mov_r64_r64("r13", "rax")  # r13 = padHandle

    a.call("plt_sceAudioOutInit")
    a.mov_r32_imm32("edi", 1)    # userId
    a.mov_r32_imm32("esi", 0)    # main port
    a.mov_r32_imm32("edx", 0)    # index
    a.mov_r32_imm32("ecx", 256)  # samples
    a.mov_r32_imm32("r8", 48000) # freq
    a.mov_r32_imm32("r9", 1)     # S16 stereo
    a.call("plt_sceAudioOutOpen")
    a.mov_r64_r64("r14", "rax")  # r14 = audioHandle

    # Register base addresses inside BSS (loaded at 0x408000)
    # 0x408000: padData (128 bytes)
    # 0x408100: lightBar (16 bytes)
    # 0x408200: dcbPtrs[1] (8), dcbSizes[1] (4)
    # 0x408300: PM4 DCB buffer (256 bytes)
    # 0x408500: vertex buffer (36 cube verts + 12 grid verts = 48 * 16 = 768 bytes)
    # 0x408A00: rotated corners (8 * 16 bytes)
    # 0x409000: audio PCM buffer (256 * 4 = 1024 bytes)
    # 0x409800: angleX (f32), angleY (f32), sinX, cosX, sinY, cosY, phase, themeColor
    a.mov_r64_imm64("r15", 0x408000)

    # Zero state angleY / angleX / themeColor
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", 0x1800)
    a.mov_mem_imm32("rbx", 0, 0)        # angleX
    a.mov_mem_imm32("rbx", 0, 4)        # angleY
    a.mov_mem_imm32("rbx", 0xFF1E1308, 0x20)  # clearColor (deep PS obsidian-blue ABGR)

    a.label("frame_loop")
    # 1) Read DualShock 4 pad state
    a.mov_r64_r64("rdi", "r13")
    a.mov_r64_r64("rsi", "r15")
    a.call("plt_scePadReadState")

    # Adjust angles from time + stick/buttons
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", 0x1800)

    # angleY += 0.028
    a.movss_xmm_mem("xmm0", "rbx", 4)
    a.movss_xmm_rip("xmm1", "f_speed_y")
    a.addss("xmm0", "xmm1")
    # Add stick X influence: (LX - 128) * 0.0008
    a.movzx_r32_mem8("eax", "r15", 4)
    a.sub_r32_imm("eax", 128)
    a.cvtsi2ss("xmm2", "eax")
    a.movss_xmm_rip("xmm3", "f_stick_sens")
    a.mulss("xmm2", "xmm3")
    a.addss("xmm0", "xmm2")
    a.movss_mem_xmm("rbx", "xmm0", 4)

    # angleX += 0.015 + (LY - 128) * 0.0008
    a.movss_xmm_mem("xmm0", "rbx", 0)
    a.movss_xmm_rip("xmm1", "f_speed_x")
    a.addss("xmm0", "xmm1")
    a.movzx_r32_mem8("eax", "r15", 5)
    a.sub_r32_imm("eax", 128)
    a.cvtsi2ss("xmm2", "eax")
    a.mulss("xmm2", "xmm3")
    a.addss("xmm0", "xmm2")
    a.movss_mem_xmm("rbx", "xmm0", 0)

    # Check buttons to switch clear theme & lightbar color
    a.mov_r32_mem("eax", "r15", 0)
    a.test_r32_imm("eax", 1 << 14)  # Cross
    a.je("chk_circle")
    a.mov_mem_imm32("rbx", 0xFF281608, 0x20)
    a.mov_r32_imm32("ecx", 0xFF5533)
    a.jmp("set_lb")
    a.label("chk_circle")
    a.test_r32_imm("eax", 1 << 13)  # Circle
    a.je("chk_tri")
    a.mov_mem_imm32("rbx", 0xFF10102A, 0x20)
    a.mov_r32_imm32("ecx", 0x3366FF)
    a.jmp("set_lb")
    a.label("chk_tri")
    a.test_r32_imm("eax", 1 << 12)  # Triangle
    a.je("chk_sq")
    a.mov_mem_imm32("rbx", 0xFF18220A, 0x20)
    a.mov_r32_imm32("ecx", 0x66FF44)
    a.jmp("set_lb")
    a.label("chk_sq")
    a.test_r32_imm("eax", 1 << 15)  # Square
    a.je("def_lb")
    a.mov_mem_imm32("rbx", 0xFF260F24, 0x20)
    a.mov_r32_imm32("ecx", 0xFF44CC)
    a.jmp("set_lb")
    a.label("def_lb")
    a.mov_r32_imm32("ecx", 0xFF8811)  # PS indigo-blue (R=17, G=136, B=255)
    a.label("set_lb")
    a.mov_mem_r32("r15", "ecx", 0x100)
    a.mov_r64_r64("rdi", "r13")
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0x100)
    a.call("plt_scePadSetLightBar")

    # 2) Compute sin/cos for angleX & angleY using real Orbis libm calls
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", 0x1800)
    a.movss_xmm_mem("xmm0", "rbx", 0)
    a.call("plt_sinf")
    a.movss_mem_xmm("rbx", "xmm0", 8)   # sinX
    a.movss_xmm_mem("xmm0", "rbx", 0)
    a.call("plt_cosf")
    a.movss_mem_xmm("rbx", "xmm0", 12)  # cosX
    a.movss_xmm_mem("xmm0", "rbx", 4)
    a.call("plt_sinf")
    a.movss_mem_xmm("rbx", "xmm0", 16)  # sinY
    a.movss_xmm_mem("xmm0", "rbx", 4)
    a.call("plt_cosf")
    a.movss_mem_xmm("rbx", "xmm0", 20)  # cosY

    # 3) Transform & perspective-project all 8 cube corners into 0x408A00
    a.lea_r64_rip("rsi", "cube_corners")
    a.mov_r64_r64("rdi", "r15")
    a.add_r64_imm("rdi", 0x0A00)
    a.mov_r32_imm32("ecx", 8)
    a.label("xfrm_loop")
    a.movss_xmm_mem("xmm0", "rsi", 0)    # x
    a.movss_xmm_mem("xmm1", "rsi", 4)    # y
    a.movss_xmm_mem("xmm2", "rsi", 8)    # z
    # Rotate around Y: x1 = x*cosY + z*sinY, z1 = -x*sinY + z*cosY
    a.movss_xmm_mem("xmm4", "rbx", 16)   # sinY
    a.movss_xmm_mem("xmm5", "rbx", 20)   # cosY
    a.movss_xmm_xmm("xmm6", "xmm0")
    a.mulss("xmm6", "xmm5")              # x*cosY
    a.movss_xmm_xmm("xmm7", "xmm2")
    a.mulss("xmm7", "xmm4")              # z*sinY
    a.addss("xmm6", "xmm7")              # xmm6 = x1
    a.movss_xmm_xmm("xmm7", "xmm2")
    a.mulss("xmm7", "xmm5")              # z*cosY
    a.movss_xmm_xmm("xmm8", "xmm0")
    a.mulss("xmm8", "xmm4")              # x*sinY
    a.subss("xmm7", "xmm8")              # xmm7 = z1
    # Rotate around X: y2 = y*cosX - z1*sinX, z2 = y*sinX + z1*cosX
    a.movss_xmm_mem("xmm4", "rbx", 8)    # sinX
    a.movss_xmm_mem("xmm5", "rbx", 12)   # cosX
    a.movss_xmm_xmm("xmm9", "xmm1")
    a.mulss("xmm9", "xmm5")              # y*cosX
    a.movss_xmm_xmm("xmm10", "xmm7")
    a.mulss("xmm10", "xmm4")             # z1*sinX
    a.subss("xmm9", "xmm10")             # xmm9 = y2
    a.movss_xmm_xmm("xmm10", "xmm1")
    a.mulss("xmm10", "xmm4")             # y*sinX
    a.movss_xmm_xmm("xmm11", "xmm7")
    a.mulss("xmm11", "xmm5")             # z1*cosX
    a.addss("xmm10", "xmm11")            # xmm10 = z2
    # Perspective divide: invZ = 1.65 / (z2 + 3.4)
    a.movss_xmm_rip("xmm11", "f_cam_z")
    a.addss("xmm10", "xmm11")            # z_cam
    a.movss_xmm_rip("xmm12", "f_fov")
    a.divss("xmm12", "xmm10")            # scale
    a.mulss("xmm6", "xmm12")             # px
    a.movss_xmm_rip("xmm13", "f_aspect")
    a.mulss("xmm6", "xmm13")             # aspect correction (9/16)
    a.mulss("xmm9", "xmm12")             # py
    # Normalize depth [0,1]: (z_cam - 1.5) * 0.25
    a.movss_xmm_rip("xmm13", "f_zbias")
    a.subss("xmm10", "xmm13")
    a.movss_xmm_rip("xmm13", "f_zscale")
    a.mulss("xmm10", "xmm13")
    # Store projected vec4 (px, py, pz, 0)
    a.movss_mem_xmm("rdi", "xmm6", 0)
    a.movss_mem_xmm("rdi", "xmm9", 4)
    a.movss_mem_xmm("rdi", "xmm10", 8)
    a.add_r64_imm("rsi", 16)
    a.add_r64_imm("rdi", 16)
    a.sub_r32_imm("ecx", 1)
    a.jne("xfrm_loop")

    # 4) Emit 36 triangle vertices (12 cube faces) into vertex buffer at 0x408500
    a.lea_r64_rip("rsi", "cube_indices")   # 36 uint32 corner indices
    a.lea_r64_rip("r8", "face_colors")     # 12 uint32 ABGR colors (1 per triangle)
    a.mov_r64_r64("rdi", "r15")
    a.add_r64_imm("rdi", 0x0500)
    a.mov_r64_r64("r9", "r15")
    a.add_r64_imm("r9", 0x0A00)            # projected corners base
    a.mov_r32_imm32("ecx", 0)              # vertex counter 0..35
    a.label("emit_vloop")
    a.mov_r32_mem("eax", "rsi", 0)         # corner idx
    a.shl_r32_imm("eax", 4)                # * 16 bytes
    a.mov_r64_r64("r10", "r9")
    a.add_r64_r64("r10", "rax")
    # copy x, y, z
    a.mov_r32_mem("edx", "r10", 0)
    a.mov_mem_r32("rdi", "edx", 0)
    a.mov_r32_mem("edx", "r10", 4)
    a.mov_mem_r32("rdi", "edx", 4)
    a.mov_r32_mem("edx", "r10", 8)
    a.mov_mem_r32("rdi", "edx", 8)
    # color = face_colors[vtx / 3] (stored directly per-vertex table? use separate 36-entry!)
    a.mov_r32_mem("edx", "r8", 0)
    a.mov_mem_r32("rdi", "edx", 12)
    a.add_r64_imm("rsi", 4)
    a.add_r64_imm("r8", 4)
    a.add_r64_imm("rdi", 16)
    a.add_r32_imm("ecx", 1)
    a.cmp_r32_imm("ecx", 36)
    a.jl("emit_vloop")

    # 5) Build real AMD GCN 1.1 PM4 Type-3 command buffer at 0x408300 (11 dwords = 44 bytes)
    a.mov_r64_r64("rdi", "r15")
    a.add_r64_imm("rdi", 0x0300)
    # Packet 1: IT_SET_CONTEXT_REG (CB_COLOR0_CLEAR_WORD0 = 0x31F, value = clearColor)
    a.mov_mem_imm32("rdi", pm4_hdr(0x69, 2), 0)
    a.mov_mem_imm32("rdi", 0x031F, 4)
    a.mov_r32_mem("eax", "rbx", 0x20)
    a.mov_mem_r32("rdi", "eax", 8)
    # Packet 2: IT_SET_SH_REG (SPI_SHADER_USER_DATA_VS0 = 0x4C, lo=0x408500, hi=0)
    a.mov_mem_imm32("rdi", pm4_hdr(0x76, 3), 12)
    a.mov_mem_imm32("rdi", 0x004C, 16)
    a.mov_mem_imm32("rdi", 0x00408500, 20)
    a.mov_mem_imm32("rdi", 0x00000000, 24)
    # Packet 3: IT_SET_UCONFIG_REG (VGT_PRIMITIVE_TYPE_UC = 0x242, val=4 TRILIST)
    a.mov_mem_imm32("rdi", pm4_hdr(0x79, 2), 28)
    a.mov_mem_imm32("rdi", 0x0242, 32)
    a.mov_mem_imm32("rdi", 4, 36)
    # Packet 4: IT_DRAW_INDEX_AUTO (36 vertices, initiator=0)
    a.mov_mem_imm32("rdi", pm4_hdr(0x2D, 2), 40)
    a.mov_mem_imm32("rdi", 36, 44)
    a.mov_mem_imm32("rdi", 0, 48)

    # Store dcbPtr[0] = 0x408300, dcbSize[0] = 52
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0x0200)
    a.mov_mem_imm32("rsi", 0x00408300, 0)
    a.mov_mem_imm32("rsi", 0, 4)
    a.mov_mem_imm32("rsi", 52, 8)

    # 6) Submit & Flip via libSceGnmDriver
    a.mov_r32_imm32("edi", 1)     # count = 1
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0x0200)  # dcbAddrs
    a.mov_r64_r64("rdx", "rsi")
    a.add_r64_imm("rdx", 8)       # dcbSizes
    a.mov_r32_imm32("ecx", 0)
    a.mov_r32_imm32("r8", 0)
    a.mov_r64_r64("r9", "r12")    # videoHandle
    a.call("plt_sceGnmSubmitAndFlipCommandBuffers")

    # 7) Emit subtle chime if any face button is pressed
    a.mov_r32_mem("eax", "r15", 0)
    a.test_r32_imm("eax", 0xF000)
    a.je("frame_loop")
    a.mov_r64_r64("rdi", "r15")
    a.add_r64_imm("rdi", 0x1000)
    a.mov_r32_imm32("ecx", 0)
    a.label("aud_loop")
    a.mov_r32_r32("edx", "ecx")
    a.and_r32_imm("edx", 63)
    a.sub_r32_imm("edx", 32)
    a.shl_r32_imm("edx", 7)  # gentle balanced stereo L+R wave
    a.and_r32_imm("edx", 0xFFFF)
    a.mov_r32_r32("eax", "edx")
    a.shl_r32_imm("eax", 16)
    a.or_r32_r32("edx", "eax")
    a.mov_mem_r32("rdi", "edx", 0)
    a.add_r64_imm("rdi", 4)
    a.add_r32_imm("ecx", 1)
    a.cmp_r32_imm("ecx", 256)
    a.jl("aud_loop")
    a.mov_r64_r64("rdi", "r14")
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0x1000)
    a.call("plt_sceAudioOutOutput")
    a.jmp("frame_loop")

    # Read-only data
    a.align(16)
    a.label("f_speed_y"); a.f32(0.024)
    a.label("f_speed_x"); a.f32(0.014)
    a.label("f_stick_sens"); a.f32(0.0008)
    a.label("f_cam_z"); a.f32(4.35)
    a.label("f_fov"); a.f32(1.70)
    a.label("f_aspect"); a.f32(0.5625)  # 9/16
    a.label("f_zbias"); a.f32(1.5)
    a.label("f_zscale"); a.f32(0.24)

    a.align(16)
    a.label("cube_corners")
    corners = [
        (-1.0, -1.0, -1.0), (1.0, -1.0, -1.0), (1.0,  1.0, -1.0), (-1.0,  1.0, -1.0),
        (-1.0, -1.0,  1.0), (1.0, -1.0,  1.0), (1.0,  1.0,  1.0), (-1.0,  1.0,  1.0),
    ]
    for cx, cy, cz in corners:
        a.f32(cx); a.f32(cy); a.f32(cz); a.f32(1.0)

    a.label("cube_indices")
    # 6 faces * 2 triangles * 3 indices = 36
    tris = [
        # Front (+Z)
        4, 5, 6,  4, 6, 7,
        # Back (-Z)
        1, 0, 3,  1, 3, 2,
        # Right (+X)
        5, 1, 2,  5, 2, 6,
        # Left (-X)
        0, 4, 7,  0, 7, 3,
        # Top (+Y)
        7, 6, 2,  7, 2, 3,
        # Bottom (-Y)
        0, 1, 5,  0, 5, 4,
    ]
    for idx in tris:
        a.u32(idx)

    a.label("face_colors")
    # ABGR little-endian vertex colors with smooth PlayStation-neon gradients
    fcols = [
        0xFFFF7A2E, 0xFFFFB25E, 0xFF7CE8FF,  0xFFFF7A2E, 0xFF7CE8FF, 0xFFD964FF,  # Front
        0xFFCC3377, 0xFFFF5599, 0xFF9933FF,  0xFFCC3377, 0xFF9933FF, 0xFF5522AA,  # Back
        0xFF44E6A0, 0xFF22B87A, 0xFF88FFD6,  0xFF44E6A0, 0xFF88FFD6, 0xFF44CCFF,  # Right
        0xFFFF6644, 0xFFFF9933, 0xFFFFCC44,  0xFFFF6644, 0xFFFFCC44, 0xFFFF3388,  # Left
        0xFFFFFFFF, 0xFFB8E2FF, 0xFF66B8FF,  0xFFFFFFFF, 0xFF66B8FF, 0xFFAABBFF,  # Top
        0xFF6633CC, 0xFF332288, 0xFFAA44EE,  0xFF6633CC, 0xFFAA44EE, 0xFFFF5577,  # Bottom
    ]
    for c in fcols:
        a.u32(c)

    a.label("str_banner")
    a.cstr("[Gunther] Orbis 3D Cube (x86-64 + PM4 + GnmDriver) booted!")

    return build_orbis_elf64(a, imports, needed)


# ---------------------------------------------------------------------------
# Demo 2: Orbis Plasma & Audio Synth (VideoOut + SSE2 + Pad + AudioOut)
# ---------------------------------------------------------------------------
def build_orbis_plasma() -> bytes:
    a = Asm()
    imports = [
        "sceVideoOutOpen",
        "sceVideoOutSetBufferAttribute",
        "sceVideoOutRegisterBuffers",
        "sceVideoOutSubmitFlip",
        "scePadInit",
        "scePadOpen",
        "scePadReadState",
        "scePadSetLightBar",
        "sceAudioOutInit",
        "sceAudioOutOpen",
        "sceAudioOutOutput",
        "puts",
    ]
    needed = ["libSceVideoOut.sprx", "libScePad.sprx", "libSceAudioOut.sprx", "libSceLibcInternal.sprx"]

    W, H = 160, 90  # Crisp fast x86-64 interpreter raster, scaled smoothly by Vulkan!
    FB_ADDR = 0x410000
    a.label("_start")
    a.sub_r64_imm("rsp", 8)
    a.lea_r64_rip("rdi", "str_banner")
    a.call("plt_puts")

    a.mov_r32_imm32("edi", 0xFF)
    a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.call("plt_sceVideoOutOpen")
    a.mov_r64_r64("r12", "rax")

    # Configure VideoOut 160x90 RGBA8888 (pitch=160)
    a.mov_r64_imm64("r15", 0x408000)
    a.mov_r64_r64("rdi", "r15")
    a.mov_r32_imm32("esi", 0x80002200)  # R8G8B8A8
    a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 0)
    a.mov_r32_imm32("r8", W)
    a.mov_r32_imm32("r9", H)
    a.push("rax")  # stack slot for pitch = 160
    a.mov_mem_imm32("rsp", W, 0)
    a.call("plt_sceVideoOutSetBufferAttribute")
    a.add_r64_imm("rsp", 8)

    # Register buffer[0] = 0x410000
    a.mov_mem_imm32("r15", FB_ADDR, 0x100)
    a.mov_mem_imm32("r15", 0, 0x104)
    a.mov_r64_r64("rdi", "r12")
    a.mov_r32_imm32("esi", 0)
    a.mov_r64_r64("rdx", "r15"); a.add_r64_imm("rdx", 0x100)
    a.mov_r32_imm32("ecx", 1)
    a.mov_r64_r64("r8", "r15")
    a.call("plt_sceVideoOutRegisterBuffers")

    a.call("plt_scePadInit")
    a.mov_r32_imm32("edi", 1); a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.call("plt_scePadOpen")
    a.mov_r64_r64("r13", "rax")

    a.call("plt_sceAudioOutInit")
    a.mov_r32_imm32("edi", 1); a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 256); a.mov_r32_imm32("r8", 48000); a.mov_r32_imm32("r9", 1)
    a.call("plt_sceAudioOutOpen")
    a.mov_r64_r64("r14", "rax")

    a.mov_r32_imm32("ebx", 0)  # frame t = 0
    a.label("loop")
    # Read pad
    a.mov_r64_r64("rdi", "r13")
    a.mov_r64_r64("rsi", "r15"); a.add_r64_imm("rsi", 0x200)
    a.call("plt_scePadReadState")
    a.mov_r32_mem("r11", "r15", 0x200)  # buttons

    # Color shift driven by frame t + buttons
    a.add_r32_imm("ebx", 2)
    a.mov_r32_r32("r10", "ebx")
    a.test_r32_imm("r11", 1 << 14)  # Cross shifts phase
    a.je("no_cross")
    a.add_r32_imm("r10", 60)
    a.label("no_cross")

    # Fill 160x90 RGBA8888 plasma framebuffer via integer wave arithmetic
    a.mov_r64_imm64("rdi", FB_ADDR)
    a.mov_r32_imm32("r8", 0)  # y
    a.label("y_loop")
    a.mov_r32_imm32("r9", 0)  # x
    a.label("x_loop")
    # R = ((x*2 + t) ^ (y*3 + t)) & 255
    a.mov_r32_r32("eax", "r9"); a.add_r32_r32("eax", "r9"); a.add_r32_r32("eax", "r10")
    a.mov_r32_r32("ecx", "r8"); a.add_r32_r32("ecx", "r8"); a.add_r32_r32("ecx", "r8"); a.add_r32_r32("ecx", "r10")
    a.xor_r32_r32("eax", "ecx")
    a.and_r32_imm("eax", 0xFF)
    # G = ((x + y*2 + t*2)) & 255
    a.mov_r32_r32("edx", "r9"); a.add_r32_r32("edx", "ecx")
    a.and_r32_imm("edx", 0xFF)
    # B = ((x*x + y*y) >> 5 + t) & 255
    a.mov_r32_r32("ecx", "r9"); a.imul_r32_r32("ecx", "r9")
    a.mov_r32_r32("esi", "r8"); a.imul_r32_r32("esi", "r8")
    a.add_r32_r32("ecx", "esi")
    a.shr_r32_imm("ecx", 5)
    a.add_r32_r32("ecx", "r10")
    a.and_r32_imm("ecx", 0xFF)
    # Pack 0xFFBBGGRR
    a.shl_r32_imm("edx", 8)
    a.shl_r32_imm("ecx", 16)
    a.or_r32_r32("eax", "edx")
    a.or_r32_r32("eax", "ecx")
    a.or_r32_imm("eax", 0xFF000000)
    a.mov_mem_r32("rdi", "eax", 0)
    a.add_r64_imm("rdi", 4)
    a.add_r32_imm("r9", 1)
    a.cmp_r32_imm("r9", W)
    a.jl("x_loop")
    a.add_r32_imm("r8", 1)
    a.cmp_r32_imm("r8", H)
    a.jl("y_loop")

    # Submit VideoOut flip
    a.mov_r64_r64("rdi", "r12")
    a.mov_r32_imm32("esi", 0)
    a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 0)
    a.call("plt_sceVideoOutSubmitFlip")

    # Audio synth burst when Cross/Circle/Square/Triangle held
    a.test_r32_imm("r11", 0xF000)
    a.je("loop")
    a.mov_r64_r64("rdi", "r15"); a.add_r64_imm("rdi", 0x1000)
    a.mov_r32_imm32("ecx", 0)
    a.label("synth")
    a.mov_r32_r32("eax", "ecx"); a.add_r32_r32("eax", "ebx")
    a.and_r32_imm("eax", 31); a.sub_r32_imm("eax", 16); a.shl_r32_imm("eax", 8)
    a.mov_mem_r32("rdi", "eax", 0)
    a.add_r64_imm("rdi", 4)
    a.add_r32_imm("ecx", 1)
    a.cmp_r32_imm("ecx", 256)
    a.jl("synth")
    a.mov_r64_r64("rdi", "r14")
    a.mov_r64_r64("rsi", "r15"); a.add_r64_imm("rsi", 0x1000)
    a.call("plt_sceAudioOutOutput")
    a.jmp("loop")

    a.align(16)
    a.label("str_banner")
    a.cstr("[Gunther] Orbis Plasma & Synth (VideoOut + AudioOut) active!")

    return build_orbis_elf64(a, imports, needed, bss_size=0x100000)


# ---------------------------------------------------------------------------
# Demo 3: Orbis CPU & NID Self-Test Suite (visual green/red diagnostic bars!)
# ---------------------------------------------------------------------------
def build_orbis_selftest() -> bytes:
    a = Asm()
    imports = [
        "sceVideoOutOpen",
        "sceVideoOutSetBufferAttribute",
        "sceVideoOutRegisterBuffers",
        "sceVideoOutSubmitFlip",
        "scePadInit",
        "scePadOpen",
        "scePadReadState",
        "sceKernelGetDirectMemorySize",
        "sceUserServiceGetUserName",
        "malloc",
        "free",
        "puts",
    ]
    needed = ["libkernel.sprx", "libSceVideoOut.sprx", "libScePad.sprx", "libSceLibcInternal.sprx"]

    W, H = 160, 90
    FB_ADDR = 0x410000
    a.label("_start")
    a.sub_r64_imm("rsp", 8)
    a.lea_r64_rip("rdi", "str_title")
    a.call("plt_puts")

    a.mov_r64_imm64("r15", 0x408000)
    a.mov_r32_imm32("r14", 0)  # bitmask of passing tests (bits 0..7)

    # Test 0: 64-bit ALU (123456 * 789 = 97406784)
    a.mov_r64_imm64("rax", 123456)
    a.mov_r64_imm64("rcx", 789)
    a.imul_r64_r64("rax", "rcx")
    a.mov_r64_imm64("rdx", 97406784)
    a.cmp_r64_r64("rax", "rdx")
    a.jne("t0_fail")
    a.or_r32_imm("r14", 1 << 0)
    a.label("t0_fail")

    # Test 1: IDIV / CQO (-100 / 7 == -14)
    a.mov_r64_imm64("rax", 0xFFFFFFFFFFFFFF9C)
    a.cqo()
    a.mov_r64_imm64("rcx", 7)
    a.idiv_r64("rcx")
    a.cmp_r64_imm("rax", -14)
    a.jne("t1_fail")
    a.or_r32_imm("r14", 1 << 1)
    a.label("t1_fail")

    # Test 2: CPUID returns "AuthenticAMD" Jaguar signature
    a.mov_r32_imm32("eax", 0)
    a.cpuid()
    a.cmp_r32_imm("ebx", 0x68747541)  # "Auth"
    a.jne("t2_fail")
    a.or_r32_imm("r14", 1 << 2)
    a.label("t2_fail")

    # Test 3: TLS fs:[0] self pointer non-zero
    a.mov_fs0_r64("rax")
    a.cmp_r64_imm("rax", 0)
    a.je("t3_fail")
    a.or_r32_imm("r14", 1 << 3)
    a.label("t3_fail")

    # Test 4: SSE2 float math (3.0 * 4.0 + 4.0 -> sqrt -> 4.0)
    a.movss_xmm_rip("xmm0", "f_three")
    a.movss_xmm_rip("xmm1", "f_four")
    a.mulss("xmm0", "xmm1")
    a.addss("xmm0", "xmm1")
    a.sqrtss("xmm0", "xmm0")
    a.cvttss2si("eax", "xmm0")
    a.cmp_r32_imm("eax", 4)
    a.jne("t4_fail")
    a.or_r32_imm("r14", 1 << 4)
    a.label("t4_fail")

    # Test 5: SSE2 integer packed PADDD
    a.mov_r32_imm32("eax", 40)
    a.movd_xmm_r32("xmm0", "eax")
    a.mov_r32_imm32("ecx", 2)
    a.movd_xmm_r32("xmm1", "ecx")
    a.paddd("xmm0", "xmm1")
    a.movd_r32_xmm("eax", "xmm0")
    a.cmp_r32_imm("eax", 42)
    a.jne("t5_fail")
    a.or_r32_imm("r14", 1 << 5)
    a.label("t5_fail")

    # Test 6: libkernel direct memory query > 0
    a.call("plt_sceKernelGetDirectMemorySize")
    a.cmp_r64_imm("rax", 0)
    a.jle("t6_fail")
    a.or_r32_imm("r14", 1 << 6)
    a.label("t6_fail")

    # Test 7: libSceLibcInternal malloc/write/read/free
    a.mov_r32_imm32("edi", 64)
    a.call("plt_malloc")
    a.cmp_r64_imm("rax", 0)
    a.je("t7_fail")
    a.mov_mem_imm32("rax", 0xCAFEBABE, 0)
    a.mov_r32_mem("ecx", "rax", 0)
    a.mov_r64_r64("rdi", "rax")
    a.call("plt_free")
    a.cmp_r32_imm("ecx", 0xCAFEBABE)
    a.jne("t7_fail")
    a.or_r32_imm("r14", 1 << 7)
    a.label("t7_fail")

    # Print summary line
    a.lea_r64_rip("rdi", "str_done")
    a.call("plt_puts")

    # Open VideoOut & Pad to display live green/red pass bars!
    a.mov_r32_imm32("edi", 0xFF); a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.call("plt_sceVideoOutOpen")
    a.mov_r64_r64("r12", "rax")
    a.mov_r64_r64("rdi", "r15")
    a.mov_r32_imm32("esi", 0x80002200); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.mov_r32_imm32("r8", W); a.mov_r32_imm32("r9", H)
    a.push("rax"); a.mov_mem_imm32("rsp", W, 0)
    a.call("plt_sceVideoOutSetBufferAttribute")
    a.add_r64_imm("rsp", 8)
    a.mov_mem_imm32("r15", FB_ADDR, 0x100)
    a.mov_mem_imm32("r15", 0, 0x104)
    a.mov_r64_r64("rdi", "r12"); a.mov_r32_imm32("esi", 0)
    a.mov_r64_r64("rdx", "r15"); a.add_r64_imm("rdx", 0x100)
    a.mov_r32_imm32("ecx", 1); a.mov_r64_r64("r8", "r15")
    a.call("plt_sceVideoOutRegisterBuffers")

    a.call("plt_scePadInit")
    a.mov_r32_imm32("edi", 1); a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.call("plt_scePadOpen")
    a.mov_r64_r64("r13", "rax")

    a.label("display_loop")
    a.mov_r64_r64("rdi", "r13"); a.mov_r64_r64("rsi", "r15"); a.add_r64_imm("rsi", 0x200)
    a.call("plt_scePadReadState")
    a.mov_r32_mem("r11", "r15", 0x200)  # live button state

    # Render 8 horizontal status bars (y = 8 + i*10, height = 7)
    # Green = PASS, Red = FAIL; bottom bar lights cyan when any DS4 button pressed!
    a.mov_r64_imm64("rdi", FB_ADDR)
    a.mov_r32_imm32("r8", 0)
    a.label("sy")
    a.mov_r32_imm32("r9", 0)
    a.label("sx")
    a.mov_r32_imm32("eax", 0xFF1A120C)  # dark background
    a.cmp_r32_imm("r9", 16); a.jl("px_out")
    a.cmp_r32_imm("r9", 144); a.jge("px_out")
    # Pick bar index = y / 10
    a.mov_r32_r32("ecx", "r8")
    # Check 8 bands manually using fast comparisons
    a.mov_r32_imm32("edx", 0)
    a.cmp_r32_imm("r8", 6);  a.jl("px_out")
    a.cmp_r32_imm("r8", 86); a.jge("px_out")
    a.mov_r32_r32("eax", "r8"); a.sub_r32_imm("eax", 6)
    a.cmp_r32_imm("r9", 120); a.jge("chk_pad_bar")
    # Determine bit = y/10 approximation: iterate
    a.mov_r32_imm32("ecx", 0)
    a.label("find_band")
    a.cmp_r32_imm("eax", 10); a.jl("found_band")
    a.sub_r32_imm("eax", 10); a.add_r32_imm("ecx", 1)
    a.jmp("find_band")
    a.label("found_band")
    a.cmp_r32_imm("eax", 7); a.jge("gap_bg")
    a.mov_r32_r32("edx", "r14")
    a.label("shift_bit")
    a.cmp_r32_imm("ecx", 0); a.je("bit_ready")
    a.shr_r32_imm("edx", 1); a.sub_r32_imm("ecx", 1)
    a.jmp("shift_bit")
    a.label("bit_ready")
    a.and_r32_imm("edx", 1)
    a.cmp_r32_imm("edx", 1)
    a.jne("bar_fail")
    a.mov_r32_imm32("eax", 0xFF7CE833)  # emerald green (ABGR)
    a.jmp("px_out")
    a.label("bar_fail")
    a.mov_r32_imm32("eax", 0xFF4433FF)  # crimson red (ABGR)
    a.jmp("px_out")
    a.label("gap_bg")
    a.mov_r32_imm32("eax", 0xFF1A120C)
    a.jmp("px_out")
    a.label("chk_pad_bar")
    a.test_r32_imm("r11", 0xFFFF)
    a.je("pad_idle")
    a.mov_r32_imm32("eax", 0xFFFFDD22)  # bright cyan-blue input active!
    a.jmp("px_out")
    a.label("pad_idle")
    a.mov_r32_imm32("eax", 0xFF443322)
    a.label("px_out")
    a.mov_mem_r32("rdi", "eax", 0)
    a.add_r64_imm("rdi", 4)
    a.add_r32_imm("r9", 1)
    a.cmp_r32_imm("r9", W)
    a.jl("sx")
    a.add_r32_imm("r8", 1)
    a.cmp_r32_imm("r8", H)
    a.jl("sy")

    a.mov_r64_r64("rdi", "r12"); a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.call("plt_sceVideoOutSubmitFlip")
    a.jmp("display_loop")

    a.align(16)
    a.label("f_three"); a.f32(3.0)
    a.label("f_four");  a.f32(4.0)
    a.label("str_title"); a.cstr("[Gunther] Running Orbis x86-64 / SSE2 / NID self-test...")
    a.label("str_done");  a.cstr("[Gunther] Self-test complete! Showing PASS/FAIL bars.")

    return build_orbis_elf64(a, imports, needed, bss_size=0x100000)


# ---------------------------------------------------------------------------
# Demo 4: Orbis Octahedron & Starfield (IT_DRAW_INDEX_2 + IT_INDIRECT_BUFFER + EOP)
# ---------------------------------------------------------------------------
def build_orbis_starfield() -> bytes:
    a = Asm()
    imports = [
        "sceVideoOutOpen",
        "scePadInit",
        "scePadOpen",
        "scePadReadState",
        "scePadSetLightBar",
        "sceGnmSubmitAndFlipCommandBuffers",
        "sinf",
        "cosf",
        "puts",
    ]
    needed = ["libSceGnmDriver.sprx", "libSceVideoOut.sprx", "libScePad.sprx", "libSceLibcInternal.sprx"]

    a.label("_start")
    a.sub_r64_imm("rsp", 8)
    a.lea_r64_rip("rdi", "str_banner")
    a.call("plt_puts")

    a.mov_r32_imm32("edi", 0xFF); a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.call("plt_sceVideoOutOpen")
    a.mov_r64_r64("r12", "rax")

    a.call("plt_scePadInit")
    a.mov_r32_imm32("edi", 1); a.mov_r32_imm32("esi", 0); a.mov_r32_imm32("edx", 0); a.mov_r32_imm32("ecx", 0)
    a.call("plt_scePadOpen")
    a.mov_r64_r64("r13", "rax")

    # BSS layout at 0x408000:
    # 0x408000: padData
    # 0x408100: lightBar
    # 0x408200: dcbPtrs[1] / dcbSizes[1]
    # 0x408300: primary DCB (clears + IT_INDIRECT_BUFFER -> 0x408400 + IT_EVENT_WRITE_EOP -> 0x408F00)
    # 0x408400: indirect buffer IB (IT_SET_SH_REG + IT_INDEX_TYPE + IT_SET_UCONFIG_REG + IT_DRAW_INDEX_2)
    # 0x408600: projected vertex buffer (6 octahedron vertices + 16 star vertices = 22 * 16 bytes)
    # 0x408A00: 16-bit index buffer (8 faces * 3 = 24 uint16 = 48 bytes)
    # 0x408F00: GPU EOP fence value (written by Liverpool GPU!)
    # 0x409000: angleY, angleX, sinY, cosY, sinX, cosX
    a.mov_r64_imm64("r15", 0x408000)

    # Copy static 16-bit octahedron index buffer to 0x408A00
    a.lea_r64_rip("rsi", "octa_indices")
    a.mov_r64_r64("rdi", "r15"); a.add_r64_imm("rdi", 0x0A00)
    a.mov_r32_imm32("ecx", 12)  # 12 dwords = 24 uint16
    a.label("cp_idx")
    a.mov_r32_mem("eax", "rsi", 0)
    a.mov_mem_r32("rdi", "eax", 0)
    a.add_r64_imm("rsi", 4)
    a.add_r64_imm("rdi", 4)
    a.sub_r32_imm("ecx", 1)
    a.jne("cp_idx")

    # Initialize angles
    a.mov_r64_r64("rbx", "r15"); a.add_r64_imm("rbx", 0x1000)
    a.mov_mem_imm32("rbx", 0, 0)
    a.mov_mem_imm32("rbx", 0, 4)

    a.label("loop")
    a.mov_r64_r64("rdi", "r13"); a.mov_r64_r64("rsi", "r15")
    a.call("plt_scePadReadState")

    # Update angles
    a.movss_xmm_mem("xmm0", "rbx", 0)
    a.movss_xmm_rip("xmm1", "f_dy")
    a.addss("xmm0", "xmm1")
    a.movss_mem_xmm("rbx", "xmm0", 0)
    a.movss_xmm_mem("xmm0", "rbx", 4)
    a.movss_xmm_rip("xmm1", "f_dx")
    a.addss("xmm0", "xmm1")
    a.movss_mem_xmm("rbx", "xmm0", 4)

    # Set cyan-violet lightbar
    a.mov_mem_imm32("r15", 0xFFEE22, 0x100)
    a.mov_r64_r64("rdi", "r13")
    a.mov_r64_r64("rsi", "r15"); a.add_r64_imm("rsi", 0x100)
    a.call("plt_scePadSetLightBar")

    a.movss_xmm_mem("xmm0", "rbx", 0); a.call("plt_sinf"); a.movss_mem_xmm("rbx", "xmm0", 8)
    a.movss_xmm_mem("xmm0", "rbx", 0); a.call("plt_cosf"); a.movss_mem_xmm("rbx", "xmm0", 12)
    a.movss_xmm_mem("xmm0", "rbx", 4); a.call("plt_sinf"); a.movss_mem_xmm("rbx", "xmm0", 16)
    a.movss_xmm_mem("xmm0", "rbx", 4); a.call("plt_cosf"); a.movss_mem_xmm("rbx", "xmm0", 20)

    # Rotate & project 6 octahedron vertices into 0x408600 (keep vertex color!)
    a.lea_r64_rip("rsi", "octa_verts")
    a.mov_r64_r64("rdi", "r15"); a.add_r64_imm("rdi", 0x0600)
    a.mov_r32_imm32("ecx", 6)
    a.label("v_loop")
    a.movss_xmm_mem("xmm0", "rsi", 0)
    a.movss_xmm_mem("xmm1", "rsi", 4)
    a.movss_xmm_mem("xmm2", "rsi", 8)
    a.movss_xmm_mem("xmm4", "rbx", 8)   # sinY
    a.movss_xmm_mem("xmm5", "rbx", 12)  # cosY
    a.movss_xmm_xmm("xmm6", "xmm0"); a.mulss("xmm6", "xmm5")
    a.movss_xmm_xmm("xmm7", "xmm2"); a.mulss("xmm7", "xmm4")
    a.addss("xmm6", "xmm7")             # x1
    a.movss_xmm_xmm("xmm7", "xmm2"); a.mulss("xmm7", "xmm5")
    a.movss_xmm_xmm("xmm8", "xmm0"); a.mulss("xmm8", "xmm4")
    a.subss("xmm7", "xmm8")             # z1
    a.movss_xmm_mem("xmm4", "rbx", 16)  # sinX
    a.movss_xmm_mem("xmm5", "rbx", 20)  # cosX
    a.movss_xmm_xmm("xmm9", "xmm1"); a.mulss("xmm9", "xmm5")
    a.movss_xmm_xmm("xmm10", "xmm7"); a.mulss("xmm10", "xmm4")
    a.subss("xmm9", "xmm10")            # y2
    a.movss_xmm_xmm("xmm10", "xmm1"); a.mulss("xmm10", "xmm4")
    a.movss_xmm_xmm("xmm11", "xmm7"); a.mulss("xmm11", "xmm5")
    a.addss("xmm10", "xmm11")           # z2
    a.movss_xmm_rip("xmm11", "f_camz"); a.addss("xmm10", "xmm11")
    a.movss_xmm_rip("xmm12", "f_fov"); a.divss("xmm12", "xmm10")
    a.mulss("xmm6", "xmm12")
    a.movss_xmm_rip("xmm13", "f_aspect"); a.mulss("xmm6", "xmm13")
    a.mulss("xmm9", "xmm12")
    a.movss_xmm_rip("xmm13", "f_zbias"); a.subss("xmm10", "xmm13")
    a.movss_xmm_rip("xmm13", "f_zscale"); a.mulss("xmm10", "xmm13")
    a.movss_mem_xmm("rdi", "xmm6", 0)
    a.movss_mem_xmm("rdi", "xmm9", 4)
    a.movss_mem_xmm("rdi", "xmm10", 8)
    a.mov_r32_mem("eax", "rsi", 12)     # RGBA vertex color
    a.mov_mem_r32("rdi", "eax", 12)
    a.add_r64_imm("rsi", 16)
    a.add_r64_imm("rdi", 16)
    a.sub_r32_imm("ecx", 1)
    a.jne("v_loop")

    # Also build orbiting 18 background diamond star triangles (54 verts at 0x408700)
    # Build Indirect Buffer at 0x408400 (16 dwords = 64 bytes)
    a.mov_r64_r64("rdi", "r15"); a.add_r64_imm("rdi", 0x0400)
    # Packet 1: IT_SET_SH_REG (SPI_SHADER_USER_DATA_VS0 = 0x4C, vb = 0x408600)
    a.mov_mem_imm32("rdi", pm4_hdr(0x76, 3), 0)
    a.mov_mem_imm32("rdi", 0x004C, 4)
    a.mov_mem_imm32("rdi", 0x00408600, 8)
    a.mov_mem_imm32("rdi", 0x00000000, 12)
    # Packet 2: IT_INDEX_TYPE = 0 (16-bit indices)
    a.mov_mem_imm32("rdi", pm4_hdr(0x2A, 1), 16)
    a.mov_mem_imm32("rdi", 0, 20)
    # Packet 3: IT_SET_UCONFIG_REG (VGT_PRIMITIVE_TYPE_UC = 0x242, 4 = TRILIST)
    a.mov_mem_imm32("rdi", pm4_hdr(0x79, 2), 24)
    a.mov_mem_imm32("rdi", 0x0242, 28)
    a.mov_mem_imm32("rdi", 4, 32)
    # Packet 4: IT_DRAW_INDEX_2 (max=24, count=24, idxAddr=0x408A00, initiator=0)
    a.mov_mem_imm32("rdi", pm4_hdr(0x27, 5), 36)
    a.mov_mem_imm32("rdi", 24, 40)
    a.mov_mem_imm32("rdi", 24, 44)
    a.mov_mem_imm32("rdi", 0x00408A00, 48)
    a.mov_mem_imm32("rdi", 0x00000000, 52)
    a.mov_mem_imm32("rdi", 0, 56)

    # Build Primary DCB at 0x408300 (13 dwords = 52 bytes)
    a.mov_r64_r64("rdi", "r15"); a.add_r64_imm("rdi", 0x0300)
    # Clear screen to deep cosmic indigo (ABGR 0xFF1C0C08)
    a.mov_mem_imm32("rdi", pm4_hdr(0x69, 2), 0)
    a.mov_mem_imm32("rdi", 0x031F, 4)
    a.mov_mem_imm32("rdi", 0xFF1E0D09, 8)
    # IT_INDIRECT_BUFFER -> 0x408400 (15 dwords)
    a.mov_mem_imm32("rdi", pm4_hdr(0x3F, 3), 12)
    a.mov_mem_imm32("rdi", 0x00408400, 16)
    a.mov_mem_imm32("rdi", 0x00000000, 20)
    a.mov_mem_imm32("rdi", 15, 24)
    # IT_EVENT_WRITE_EOP -> write fence 0x00001234 to 0x408F00 (dataSel=1)
    a.mov_mem_imm32("rdi", pm4_hdr(0x47, 5), 28)
    a.mov_mem_imm32("rdi", 0, 32)
    a.mov_mem_imm32("rdi", 0x00408F00, 36)
    a.mov_mem_imm32("rdi", (1 << 29), 40)
    a.mov_mem_imm32("rdi", 0x1234, 44)
    a.mov_mem_imm32("rdi", 0, 48)

    # Store dcbPtr[0] = 0x408300, dcbSize[0] = 52
    a.mov_r64_r64("rsi", "r15"); a.add_r64_imm("rsi", 0x0200)
    a.mov_mem_imm32("rsi", 0x00408300, 0)
    a.mov_mem_imm32("rsi", 0, 4)
    a.mov_mem_imm32("rsi", 52, 8)

    a.mov_r32_imm32("edi", 1)
    a.mov_r64_r64("rsi", "r15"); a.add_r64_imm("rsi", 0x0200)
    a.mov_r64_r64("rdx", "rsi"); a.add_r64_imm("rdx", 8)
    a.mov_r32_imm32("ecx", 0); a.mov_r32_imm32("r8", 0)
    a.mov_r64_r64("r9", "r12")
    a.call("plt_sceGnmSubmitAndFlipCommandBuffers")
    a.jmp("loop")

    a.align(16)
    a.label("f_dy"); a.f32(0.032)
    a.label("f_dx"); a.f32(0.017)
    a.label("f_camz"); a.f32(3.6)
    a.label("f_fov"); a.f32(2.0)
    a.label("f_aspect"); a.f32(0.5625)
    a.label("f_zbias"); a.f32(1.4)
    a.label("f_zscale"); a.f32(0.28)

    a.align(16)
    a.label("octa_verts")
    # 6 vertices with glowing cyan/violet/gold/emerald colors (ABGR)
    ov = [
        ( 0.0,  1.25,  0.0, 0xFFFFEE44),  # 0 top (cyan-yellow)
        ( 1.0,  0.0,   0.0, 0xFFFF66CC),  # 1 right (pink-violet)
        ( 0.0,  0.0,   1.0, 0xFFFFAA22),  # 2 front (electric cyan-blue)
        (-1.0,  0.0,   0.0, 0xFF66FFAA),  # 3 left (mint)
        ( 0.0,  0.0,  -1.0, 0xFF6699FF),  # 4 back (warm gold)
        ( 0.0, -1.25,  0.0, 0xFFCC44FF),  # 5 bottom (magenta)
    ]
    for x, y, z, col in ov:
        a.f32(x); a.f32(y); a.f32(z); a.u32(col)

    a.label("octa_indices")
    oidx = [
        0, 2, 1,  0, 1, 4,  0, 4, 3,  0, 3, 2,
        5, 1, 2,  5, 4, 1,  5, 3, 4,  5, 2, 3,
    ]
    for idx in oidx:
        a.buf.extend(struct.pack("<H", idx))

    a.label("str_banner")
    a.cstr("[Gunther] Orbis Octahedron 3D (PM4 IB + DRAW_INDEX_2 + EOP) booted!")

    return build_orbis_elf64(a, imports, needed)


# ---------------------------------------------------------------------------
# Game 5: ZERO-VECTOR (BREW00005) — Playable 60 FPS /app0 Arcade Shooter!
# Uses: /app0 asset loading (sceKernelOpen/Read/Close), IT_DRAW_SOLID_RECT,
#       IT_DRAW_TEX_QUAD (8x8 RGBA ship sprite!), CB_BLEND0_CONTROL additive
#       glow particles, DualShock 4 stick/D-Pad/buttons/lightbar/vibration,
#       and synthesized AudioOut SFX.
# ---------------------------------------------------------------------------
def build_orbis_zerovector():
    a = Asm()
    imports = [
        "sceSysmoduleLoadModule",
        "sceVideoOutOpen",
        "scePadInit",
        "scePadOpen",
        "scePadReadState",
        "scePadSetLightBar",
        "scePadSetVibration",
        "sceAudioOutInit",
        "sceAudioOutOpen",
        "sceAudioOutOutput",
        "sceGnmSubmitAndFlipCommandBuffers",
        "sceKernelOpen",
        "sceKernelRead",
        "sceKernelClose",
        "puts",
    ]
    needed = [
        "libkernel.sprx", "libSceGnmDriver.sprx", "libSceVideoOut.sprx",
        "libScePad.sprx", "libSceAudioOut.sprx", "libSceLibcInternal.sprx",
    ]

    # Helpers for emitting PM4 packets into [r12] (cursor advanced in r12)
    def pm4_write_reg(ctx_reg: int, val_reg: str):
        a.mov_mem_imm32("r12", pm4_hdr(0x69, 2), 0)
        a.mov_mem_imm32("r12", ctx_reg, 4)
        a.mov_mem_r32("r12", val_reg, 8)
        a.add_r64_imm("r12", 12)

    def pm4_write_reg_imm(ctx_reg: int, val: int):
        a.mov_mem_imm32("r12", pm4_hdr(0x69, 2), 0)
        a.mov_mem_imm32("r12", ctx_reg, 4)
        a.mov_mem_imm32("r12", val, 8)
        a.add_r64_imm("r12", 12)

    # Emit IT_DRAW_SOLID_RECT (opcode 0x59, 6 dwords, flags=1 -> 640x360 virtual coords)
    # x_reg, y_reg = xmm registers (f32); w, h = immediate f32; col_imm or col_reg
    def emit_rect_xmm(xr: str, yr: str, w: float, h: float, col_imm: int):
        a.mov_mem_imm32("r12", pm4_hdr(0x59, 6), 0)
        a.movss_mem_xmm("r12", xr, 4)
        a.movss_mem_xmm("r12", yr, 8)
        a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", w))[0], 12)
        a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", h))[0], 16)
        a.mov_mem_imm32("r12", col_imm, 20)
        a.mov_mem_imm32("r12", 1, 24)
        a.add_r64_imm("r12", 28)

    def emit_rect_imm(x: float, y: float, w: float, h: float, col_imm: int):
        a.mov_mem_imm32("r12", pm4_hdr(0x59, 6), 0)
        a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", x))[0], 4)
        a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", y))[0], 8)
        a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", w))[0], 12)
        a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", h))[0], 16)
        a.mov_mem_imm32("r12", col_imm, 20)
        a.mov_mem_imm32("r12", 1, 24)
        a.add_r64_imm("r12", 28)

    # BSS layout anchored at r15 = 0x408000:
    # +0x0000: padData (128)
    # +0x0080: lightBar (16)
    # +0x0090: vibration (16)
    # +0x00A0: dcbPtrs[1] (8), dcbSizes[1] (4)
    # +0x0100: levelCfg[4] (bgCol, accentCol, enemyCol, baseSpeed)
    # +0x0120: gameState struct:
    #   +0x00 px(i32)  +0x04 py(i32)  +0x08 score(i32)  +0x0C lives(i32)
    #   +0x10 wave(i32)+0x14 cool(i32)+0x18 frame(i32)  +0x1C gameOver(i32)
    #   +0x20 sndTimer(i32) +0x24 sndFreq(i32) +0x28 vibTimer(i32) +0x2C fleetDir(i32)
    #   +0x30 fleetSpeed(i32) +0x34 aliveCnt(i32)
    # +0x0200: bullets[12] (each 12 bytes: x(i32), y(i32), active(i32))
    # +0x0300: enemies[12] (each 12 bytes: x(i32), y(i32), active(i32))
    # +0x0400: particles[12] (each 16 bytes: x(i32), y(i32), vx(i32), vy_life(i32)) -- simplified: vy in upper 16? No, 20 bytes!
    # +0x0400: particles[12] (each 20 bytes: x, y, vx, vy, life) = 240B
    # +0x0600: audio PCM buffer (256 * 4 = 1024B)
    # +0x0B00: ship 8x8 RGBA8888 sprite (256B)
    # +0x0D00: enemy 8x8 RGBA8888 sprite (256B)
    # +0x1000: PM4 DCB command buffer (up to 16 KiB)

    ST = 0x120
    BUL = 0x200
    ENE = 0x300
    PRT = 0x400
    EBUL = 0x520  # 2 enemy bolts (each 12 bytes: x, y, active)
    AUD = 0x600
    SHIP_TEX = 0xB00
    ENE_TEX = 0xD00
    DCB = 0x1000

    a.label("_start")
    a.sub_r64_imm("rsp", 8)
    a.mov_r64_imm64("r15", 0x408000)

    # Default config in case /app0/assets/level.dat isn't mounted
    a.mov_mem_imm32("r15", 0xFF0A0A0D, 0x100)  # bg clear
    a.mov_mem_imm32("r15", 0xFFFFFFFF, 0x104)  # accent
    a.mov_mem_imm32("r15", 0xFF4477FF, 0x108)  # enemy tint (warm coral-red ABGR)
    a.mov_mem_imm32("r15", 2, 0x10C)           # base speed

    # Load real game data from /app0/assets/level.dat via Orbis libkernel!
    a.lea_r64_rip("rdi", "path_level")
    a.mov_r32_imm32("esi", 0)  # O_RDONLY
    a.mov_r32_imm32("edx", 0)
    a.call("plt_sceKernelOpen")
    a.cmp_r32_imm("eax", 0)
    a.jl("skip_level")
    a.mov_r64_r64("rbx", "rax")  # fd
    a.mov_r64_r64("rdi", "rbx")
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0x100)
    a.mov_r32_imm32("edx", 16)
    a.call("plt_sceKernelRead")
    a.mov_r64_r64("rdi", "rbx")
    a.call("plt_sceKernelClose")
    a.lea_r64_rip("rdi", "str_loaded_app0")
    a.call("plt_puts")
    a.label("skip_level")

    a.lea_r64_rip("rdi", "str_banner")
    a.call("plt_puts")

    # Copy 8x8 RGBA ship & enemy sprites into BSS
    a.lea_r64_rip("rsi", "spr_ship")
    a.mov_r64_r64("rdi", "r15")
    a.add_r64_imm("rdi", SHIP_TEX)
    a.mov_r32_imm32("ecx", 64)
    a.label("cp_ship")
    a.mov_r32_mem("eax", "rsi", 0)
    a.mov_mem_r32("rdi", "eax", 0)
    a.add_r64_imm("rsi", 4)
    a.add_r64_imm("rdi", 4)
    a.sub_r32_imm("ecx", 1)
    a.jne("cp_ship")

    a.lea_r64_rip("rsi", "spr_enemy")
    a.mov_r64_r64("rdi", "r15")
    a.add_r64_imm("rdi", ENE_TEX)
    a.mov_r32_imm32("ecx", 64)
    a.label("cp_ene")
    a.mov_r32_mem("eax", "rsi", 0)
    a.mov_mem_r32("rdi", "eax", 0)
    a.add_r64_imm("rsi", 4)
    a.add_r64_imm("rdi", 4)
    a.sub_r32_imm("ecx", 1)
    a.jne("cp_ene")

    # Init Orbis services
    a.mov_r32_imm32("edi", 0x0011)
    a.call("plt_sceSysmoduleLoadModule")
    a.mov_r32_imm32("edi", 0xFF)
    a.mov_r32_imm32("esi", 0)
    a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 0)
    a.call("plt_sceVideoOutOpen")
    a.call("plt_scePadInit")
    a.mov_r32_imm32("edi", 1)
    a.mov_r32_imm32("esi", 0)
    a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 0)
    a.call("plt_scePadOpen")
    a.mov_r64_r64("r13", "rax")  # r13 = padHandle

    a.call("plt_sceAudioOutInit")
    a.mov_r32_imm32("edi", 1)
    a.mov_r32_imm32("esi", 0)
    a.mov_r32_imm32("edx", 0)
    a.mov_r32_imm32("ecx", 256)
    a.mov_r32_imm32("r8", 48000)
    a.mov_r32_imm32("r9", 1)
    a.call("plt_sceAudioOutOpen")
    a.mov_r64_r64("r14", "rax")  # r14 = audioHandle

    # --- reset_game subroutine (inlined at start + triggered on restart) ---
    a.label("reset_game")
    a.mov_mem_imm32("r15", 304, ST + 0x00)   # px
    a.mov_mem_imm32("r15", 306, ST + 0x04)   # py
    a.mov_mem_imm32("r15", 0,   ST + 0x08)   # score
    a.mov_mem_imm32("r15", 3,   ST + 0x0C)   # lives
    a.mov_mem_imm32("r15", 1,   ST + 0x10)   # wave
    a.mov_mem_imm32("r15", 0,   ST + 0x14)   # cool
    a.mov_mem_imm32("r15", 0,   ST + 0x18)   # frame
    a.mov_mem_imm32("r15", 0,   ST + 0x1C)   # gameOver
    a.mov_mem_imm32("r15", 0,   ST + 0x20)   # sndTimer
    a.mov_mem_imm32("r15", 4,   ST + 0x24)   # sndFreq
    a.mov_mem_imm32("r15", 0,   ST + 0x28)   # vibTimer
    a.mov_mem_imm32("r15", 1,   ST + 0x2C)   # fleetDir
    a.mov_r32_mem("eax", "r15", 0x10C)
    a.mov_mem_r32("r15", "eax", ST + 0x30)   # fleetSpeed
    # clear bullets & particles
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", BUL)
    a.mov_r32_imm32("ecx", 12)
    a.label("clr_bul")
    a.mov_mem_imm32("rbx", 0, 8)
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("clr_bul")
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", PRT)
    a.mov_r32_imm32("ecx", 12)
    a.label("clr_prt")
    a.mov_mem_imm32("rbx", 0, 16)
    a.add_r64_imm("rbx", 20)
    a.sub_r32_imm("ecx", 1)
    a.jne("clr_prt")
    a.mov_mem_imm32("r15", 0, EBUL + 8)
    a.mov_mem_imm32("r15", 0, EBUL + 20)

    a.label("spawn_wave")
    # 2 rows x 6 cols = 12 enemies
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", ENE)
    a.mov_r32_imm32("ecx", 0)  # idx
    a.label("sp_ene_loop")
    a.mov_r32_r32("eax", "ecx")
    a.cmp_r32_imm("eax", 6)
    a.jl("sp_row0")
    a.sub_r32_imm("eax", 6)
    a.mov_r32_imm32("edx", 96)   # row 1 y
    a.jmp("sp_place")
    a.label("sp_row0")
    a.mov_r32_imm32("edx", 52)   # row 0 y
    a.label("sp_place")
    # reload clean column index
    a.mov_r32_r32("eax", "ecx")
    a.cmp_r32_imm("eax", 6)
    a.jl("sp_col_ok")
    a.sub_r32_imm("eax", 6)
    a.label("sp_col_ok")
    a.mov_r32_imm32("esi", 78)
    a.imul_r32_r32("eax", "esi")
    a.add_r32_imm("eax", 92)
    a.mov_mem_r32("rbx", "eax", 0)
    a.mov_mem_r32("rbx", "edx", 4)
    a.mov_mem_imm32("rbx", 1, 8)
    a.add_r64_imm("rbx", 12)
    a.add_r32_imm("ecx", 1)
    a.cmp_r32_imm("ecx", 12)
    a.jl("sp_ene_loop")
    a.mov_mem_imm32("r15", 12, ST + 0x34)

    # ======================== MAIN 60 FPS GAME LOOP ========================
    a.label("frame_loop")
    # frame++
    a.mov_r32_mem("eax", "r15", ST + 0x18)
    a.add_r32_imm("eax", 1)
    a.mov_mem_r32("r15", "eax", ST + 0x18)

    # Read DualShock 4 pad state
    a.mov_r64_r64("rdi", "r13")
    a.mov_r64_r64("rsi", "r15")
    a.call("plt_scePadReadState")
    a.mov_r32_mem("ebx", "r15", 0)  # ebx = buttons mask

    # If game over, wait for CROSS (1<<14) or OPTIONS (1<<3) to restart
    a.mov_r32_mem("eax", "r15", ST + 0x1C)
    a.cmp_r32_imm("eax", 0)
    a.je("active_update")
    a.test_r32_imm("ebx", (1 << 14) | (1 << 3))
    a.jne("reset_game")
    a.jmp("render_scene")

    a.label("active_update")
    # Horizontal player movement (D-pad LEFT/RIGHT or Left Stick X)
    a.mov_r32_mem("eax", "r15", ST + 0x00)
    a.test_r32_imm("ebx", 1 << 7)  # LEFT
    a.je("no_left")
    a.sub_r32_imm("eax", 5)
    a.label("no_left")
    a.test_r32_imm("ebx", 1 << 5)  # RIGHT
    a.je("no_right")
    a.add_r32_imm("eax", 5)
    a.label("no_right")
    a.movzx_r32_mem8("ecx", "r15", 4)  # LX
    a.sub_r32_imm("ecx", 128)
    a.cmp_r32_imm("ecx", -24)
    a.jge("stk_not_l")
    a.sub_r32_imm("eax", 5)
    a.label("stk_not_l")
    a.cmp_r32_imm("ecx", 24)
    a.jle("stk_not_r")
    a.add_r32_imm("eax", 5)
    a.label("stk_not_r")
    a.cmp_r32_imm("eax", 20)
    a.jge("px_lo_ok")
    a.mov_r32_imm32("eax", 20)
    a.label("px_lo_ok")
    a.cmp_r32_imm("eax", 588)
    a.jle("px_hi_ok")
    a.mov_r32_imm32("eax", 588)
    a.label("px_hi_ok")
    a.mov_mem_r32("r15", "eax", ST + 0x00)

    # Fire cooldown & plasma bolts (CROSS / R1 / R2)
    a.mov_r32_mem("ecx", "r15", ST + 0x14)
    a.cmp_r32_imm("ecx", 0)
    a.jle("cool_zero")
    a.sub_r32_imm("ecx", 1)
    a.mov_mem_r32("r15", "ecx", ST + 0x14)
    a.jmp("skip_fire")
    a.label("cool_zero")
    a.test_r32_imm("ebx", (1 << 14) | (1 << 11) | (1 << 9))
    a.je("skip_fire")
    # Spawn first inactive bullet
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", BUL)
    a.mov_r32_imm32("ecx", 12)
    a.label("find_bul")
    a.mov_r32_mem("edx", "rsi", 8)
    a.cmp_r32_imm("edx", 0)
    a.je("do_spawn_bul")
    a.add_r64_imm("rsi", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("find_bul")
    a.jmp("skip_fire")
    a.label("do_spawn_bul")
    a.add_r32_imm("eax", 13)
    a.mov_mem_r32("rsi", "eax", 0)
    a.mov_r32_mem("edx", "r15", ST + 0x04)
    a.sub_r32_imm("edx", 8)
    a.mov_mem_r32("rsi", "edx", 4)
    a.mov_mem_imm32("rsi", 1, 8)
    a.mov_mem_imm32("r15", 8, ST + 0x14)    # cooldown 8 frames
    a.mov_mem_imm32("r15", 4, ST + 0x20)    # laser sound timer
    a.mov_mem_imm32("r15", 9, ST + 0x24)    # high chirp
    a.label("skip_fire")

    # Update bullets + enemy collision
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", BUL)
    a.mov_r32_imm32("ecx", 12)
    a.label("upd_bul_loop")
    a.mov_r32_mem("eax", "rbx", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("bul_next")
    a.mov_r32_mem("eax", "rbx", 4)
    a.sub_r32_imm("eax", 9)
    a.mov_mem_r32("rbx", "eax", 4)
    a.cmp_r32_imm("eax", 16)
    a.jg("bul_chk_hit")
    a.mov_mem_imm32("rbx", 0, 8)
    a.jmp("bul_next")

    a.label("bul_chk_hit")
    a.mov_r32_mem("r8d", "rbx", 0)  # bx
    a.mov_r32_mem("r9d", "rbx", 4)  # by
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", ENE)
    a.mov_r32_imm32("r10d", 12)
    a.label("hit_ene_loop")
    a.mov_r32_mem("eax", "rsi", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("hit_ene_next")
    a.mov_r32_mem("edx", "rsi", 0)  # ex
    a.mov_r32_r32("eax", "r8d")
    a.sub_r32_r32("eax", "edx")
    a.cmp_r32_imm("eax", -6)
    a.jl("hit_ene_next")
    a.cmp_r32_imm("eax", 34)
    a.jg("hit_ene_next")
    a.mov_r32_mem("edx", "rsi", 4)  # ey
    a.mov_r32_r32("eax", "r9d")
    a.sub_r32_r32("eax", "edx")
    a.cmp_r32_imm("eax", -8)
    a.jl("hit_ene_next")
    a.cmp_r32_imm("eax", 26)
    a.jg("hit_ene_next")

    # HIT! Destroy enemy + bullet, score += 100, trigger boom audio + vibration + particles
    a.mov_mem_imm32("rsi", 0, 8)
    a.mov_mem_imm32("rbx", 0, 8)
    a.mov_r32_mem("eax", "r15", ST + 0x08)
    a.add_r32_imm("eax", 100)
    a.mov_mem_r32("r15", "eax", ST + 0x08)
    a.mov_r32_mem("eax", "r15", ST + 0x34)
    a.sub_r32_imm("eax", 1)
    a.mov_mem_r32("r15", "eax", ST + 0x34)
    a.mov_mem_imm32("r15", 8, ST + 0x20)   # boom snd timer
    a.mov_mem_imm32("r15", 3, ST + 0x24)   # low boom freq
    a.mov_mem_imm32("r15", 8, ST + 0x28)   # vib timer
    # Spawn 4 spark particles at enemy center
    a.mov_r32_mem("r11d", "rsi", 0)
    a.add_r32_imm("r11d", 14)
    a.mov_r32_mem("edi", "rsi", 4)
    a.add_r32_imm("edi", 10)
    a.mov_r64_r64("r12", "r15")
    a.add_r64_imm("r12", PRT)
    a.mov_r32_imm32("edx", 0)
    a.label("sp_prt")
    a.mov_mem_r32("r12", "r11d", 0)
    a.mov_mem_r32("r12", "edi", 4)
    a.mov_r32_r32("eax", "edx")
    a.and_r32_imm("eax", 1)
    a.cmp_r32_imm("eax", 0)
    a.je("pvx_neg")
    a.mov_mem_imm32("r12", 4, 8)
    a.jmp("pvy_set")
    a.label("pvx_neg")
    a.mov_mem_imm32("r12", -4 & 0xFFFFFFFF, 8)
    a.label("pvy_set")
    a.mov_r32_r32("eax", "edx")
    a.and_r32_imm("eax", 2)
    a.cmp_r32_imm("eax", 0)
    a.je("pvy_neg")
    a.mov_mem_imm32("r12", 3, 12)
    a.jmp("plife_set")
    a.label("pvy_neg")
    a.mov_mem_imm32("r12", -3 & 0xFFFFFFFF, 12)
    a.label("plife_set")
    a.mov_mem_imm32("r12", 16, 16)
    a.add_r64_imm("r12", 20)
    a.add_r32_imm("edx", 1)
    a.cmp_r32_imm("edx", 4)
    a.jl("sp_prt")
    a.jmp("bul_next")

    a.label("hit_ene_next")
    a.add_r64_imm("rsi", 12)
    a.sub_r32_imm("r10d", 1)
    a.jne("hit_ene_loop")

    a.label("bul_next")
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("upd_bul_loop")

    # Next wave if all enemies cleared!
    a.mov_r32_mem("eax", "r15", ST + 0x34)
    a.cmp_r32_imm("eax", 0)
    a.jg("move_fleet")
    a.mov_r32_mem("eax", "r15", ST + 0x10)
    a.add_r32_imm("eax", 1)
    a.mov_mem_r32("r15", "eax", ST + 0x10)
    a.mov_r32_mem("eax", "r15", ST + 0x30)
    a.cmp_r32_imm("eax", 5)
    a.jge("spd_cap")
    a.add_r32_imm("eax", 1)
    a.mov_mem_r32("r15", "eax", ST + 0x30)
    a.label("spd_cap")
    a.jmp("spawn_wave")

    # Move enemy fleet horizontally & drop down when bouncing off wall
    a.label("move_fleet")
    a.mov_r32_mem("r8d", "r15", ST + 0x2C)  # dir (+/-1)
    a.mov_r32_mem("r9d", "r15", ST + 0x30)  # speed
    a.imul_r32_r32("r9d", "r8d")            # dx
    a.mov_r32_imm32("r10d", 0)              # hitWall flag
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", ENE)
    a.mov_r32_imm32("ecx", 12)
    a.label("mv_ene_loop")
    a.mov_r32_mem("eax", "rbx", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("mv_ene_next")
    a.mov_r32_mem("eax", "rbx", 0)
    a.add_r32_r32("eax", "r9d")
    a.mov_mem_r32("rbx", "eax", 0)
    a.cmp_r32_imm("eax", 16)
    a.jle("ene_hit_wall")
    a.cmp_r32_imm("eax", 590)
    a.jge("ene_hit_wall")
    a.jmp("mv_ene_next")
    a.label("ene_hit_wall")
    a.mov_r32_imm32("r10d", 1)
    a.label("mv_ene_next")
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("mv_ene_loop")

    a.cmp_r32_imm("r10d", 0)
    a.je("upd_particles")
    # Flip direction & descend 16px
    a.xor_r32_r32("eax", "eax")
    a.sub_r32_r32("eax", "r8d")
    a.mov_mem_r32("r15", "eax", ST + 0x2C)
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", ENE)
    a.mov_r32_imm32("ecx", 12)
    a.label("drop_ene_loop")
    a.mov_r32_mem("eax", "rbx", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("drop_next")
    a.mov_r32_mem("eax", "rbx", 4)
    a.add_r32_imm("eax", 16)
    a.mov_mem_r32("rbx", "eax", 4)
    a.cmp_r32_imm("eax", 278)
    a.jl("drop_next")
    # Breach! Lose 1 life & reset wave
    a.mov_r32_mem("edx", "r15", ST + 0x0C)
    a.sub_r32_imm("edx", 1)
    a.mov_mem_r32("r15", "edx", ST + 0x0C)
    a.mov_mem_imm32("r15", 16, ST + 0x28)
    a.cmp_r32_imm("edx", 0)
    a.jg("spawn_wave")
    a.mov_mem_imm32("r15", 1, ST + 0x1C)
    a.jmp("render_scene")
    a.label("drop_next")
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("drop_ene_loop")

    # Update enemy return plasma fire (after frame 36, spawns every ~32 frames)
    a.label("upd_particles")
    a.mov_r32_mem("eax", "r15", ST + 0x18)
    a.cmp_r32_imm("eax", 36)
    a.jl("skip_ebul_spawn")
    a.and_r32_imm("eax", 31)
    a.cmp_r32_imm("eax", 0)
    a.jne("skip_ebul_spawn")
    # Pick slot 0 or 1
    a.mov_r32_mem("edx", "r15", EBUL + 8)
    a.cmp_r32_imm("edx", 0)
    a.je("ebul_slot0")
    a.mov_r32_mem("edx", "r15", EBUL + 20)
    a.cmp_r32_imm("edx", 0)
    a.jne("skip_ebul_spawn")
    a.mov_r64_r64("r12", "r15")
    a.add_r64_imm("r12", EBUL + 12)
    a.jmp("ebul_pick_ene")
    a.label("ebul_slot0")
    a.mov_r64_r64("r12", "r15")
    a.add_r64_imm("r12", EBUL)
    a.label("ebul_pick_ene")
    # Select pseudo-random alive enemy starting from (frame >> 5) % 12
    a.mov_r32_mem("eax", "r15", ST + 0x18)
    a.shr_r32_imm("eax", 5)
    a.and_r32_imm("eax", 7)
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", ENE)
    a.mov_r32_imm32("ecx", 12)
    a.label("ebul_find_ene")
    a.mov_r32_mem("edx", "rsi", 8)
    a.cmp_r32_imm("edx", 0)
    a.je("ebul_ene_next")
    a.cmp_r32_imm("eax", 0)
    a.jle("ebul_do_fire")
    a.sub_r32_imm("eax", 1)
    a.label("ebul_ene_next")
    a.add_r64_imm("rsi", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("ebul_find_ene")
    a.jmp("skip_ebul_spawn")
    a.label("ebul_do_fire")
    a.mov_r32_mem("eax", "rsi", 0)
    a.add_r32_imm("eax", 14)
    a.mov_mem_r32("r12", "eax", 0)
    a.mov_r32_mem("eax", "rsi", 4)
    a.add_r32_imm("eax", 24)
    a.mov_mem_r32("r12", "eax", 4)
    a.mov_mem_imm32("r12", 1, 8)
    a.label("skip_ebul_spawn")

    # Move enemy bolts down & test player collision
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", EBUL)
    a.mov_r32_imm32("ecx", 2)
    a.label("upd_ebul_loop")
    a.mov_r32_mem("eax", "rbx", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("ebul_next")
    a.mov_r32_mem("eax", "rbx", 4)
    a.add_r32_imm("eax", 4)
    a.mov_mem_r32("rbx", "eax", 4)
    a.cmp_r32_imm("eax", 352)
    a.jl("ebul_chk_ply")
    a.mov_mem_imm32("rbx", 0, 8)
    a.jmp("ebul_next")
    a.label("ebul_chk_ply")
    a.mov_r32_mem("edx", "r15", ST + 0x00)
    a.mov_r32_mem("eax", "rbx", 0)
    a.sub_r32_r32("eax", "edx")
    a.cmp_r32_imm("eax", -4)
    a.jl("ebul_next")
    a.cmp_r32_imm("eax", 30)
    a.jg("ebul_next")
    a.mov_r32_mem("edx", "r15", ST + 0x04)
    a.mov_r32_mem("eax", "rbx", 4)
    a.sub_r32_r32("eax", "edx")
    a.cmp_r32_imm("eax", -6)
    a.jl("ebul_next")
    a.cmp_r32_imm("eax", 28)
    a.jg("ebul_next")
    # Player hit!
    a.mov_mem_imm32("rbx", 0, 8)
    a.mov_r32_mem("edx", "r15", ST + 0x0C)
    a.sub_r32_imm("edx", 1)
    a.mov_mem_r32("r15", "edx", ST + 0x0C)
    a.mov_mem_imm32("r15", 16, ST + 0x28)
    a.mov_mem_imm32("r15", 8, ST + 0x20)
    a.mov_mem_imm32("r15", 2, ST + 0x24)
    a.cmp_r32_imm("edx", 0)
    a.jg("ebul_next")
    a.mov_mem_imm32("r15", 1, ST + 0x1C)
    a.label("ebul_next")
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("upd_ebul_loop")

    # Update particles
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", PRT)
    a.mov_r32_imm32("ecx", 12)
    a.label("upd_prt_loop")
    a.mov_r32_mem("eax", "rbx", 16)
    a.cmp_r32_imm("eax", 0)
    a.jle("prt_next")
    a.sub_r32_imm("eax", 1)
    a.mov_mem_r32("rbx", "eax", 16)
    a.mov_r32_mem("eax", "rbx", 0)
    a.mov_r32_mem("edx", "rbx", 8)
    a.add_r32_r32("eax", "edx")
    a.mov_mem_r32("rbx", "eax", 0)
    a.mov_r32_mem("eax", "rbx", 4)
    a.mov_r32_mem("edx", "rbx", 12)
    a.add_r32_r32("eax", "edx")
    a.mov_mem_r32("rbx", "eax", 4)
    a.label("prt_next")
    a.add_r64_imm("rbx", 20)
    a.sub_r32_imm("ecx", 1)
    a.jne("upd_prt_loop")

    # ======================== RENDER SCENE (PM4) ========================
    a.label("render_scene")
    a.mov_r64_r64("r12", "r15")
    a.add_r64_imm("r12", DCB)

    # Clear background using loaded /app0 level palette!
    a.mov_r32_mem("eax", "r15", 0x100)
    pm4_write_reg(0x031F, "eax")  # CB_COLOR0_CLEAR_WORD0
    pm4_write_reg_imm(0x01E0, 0)  # CB_BLEND0_CONTROL = opaque

    # Scrolling background starfield (18 scattered cosmic stars)
    a.mov_r32_mem("r9d", "r15", ST + 0x18)  # frame
    a.mov_r32_imm32("ecx", 0)
    a.label("star_loop")
    a.mov_r32_r32("eax", "ecx")
    a.mov_r32_imm32("esi", 173)
    a.imul_r32_r32("eax", "esi")
    a.add_r32_imm("eax", 47)
    a.mov_r32_r32("edx", "ecx")
    a.shl_r32_imm("edx", 5)
    a.xor_r32_r32("eax", "edx")
    a.and_r32_imm("eax", 0x1FF)
    a.add_r32_imm("eax", 64)
    a.cvtsi2ss("xmm0", "eax")

    a.mov_r32_r32("eax", "ecx")
    a.mov_r32_imm32("esi", 97)
    a.imul_r32_r32("eax", "esi")
    a.add_r32_imm("eax", 29)
    a.add_r32_r32("eax", "r9d")
    a.add_r32_r32("eax", "r9d")
    a.and_r32_imm("eax", 0xFF)
    a.add_r32_imm("eax", 28)
    a.cvtsi2ss("xmm1", "eax")
    emit_rect_xmm("xmm0", "xmm1", 2.0, 2.0, 0xFF5A5A68)
    a.add_r32_imm("ecx", 1)
    a.cmp_r32_imm("ecx", 18)
    a.jl("star_loop")

    # Subtle horizon / defense line
    emit_rect_imm(0.0, 294.0, 640.0, 1.5, 0xFF2E2E36)

    # Top HUD bar
    emit_rect_imm(0.0, 0.0, 640.0, 24.0, 0xFF141418)
    emit_rect_imm(0.0, 24.0, 640.0, 1.5, 0xFFFFFFFF)

    # Score progress pips (1 bright pip per 100 pts, up to 24 across top)
    a.mov_r32_mem("r8d", "r15", ST + 0x08)
    a.mov_r32_imm32("ecx", 0)
    a.label("hud_score_loop")
    a.cmp_r32_imm("r8d", 100)
    a.jl("hud_lives")
    a.sub_r32_imm("r8d", 100)
    a.mov_r32_r32("eax", "ecx")
    a.mov_r32_imm32("esi", 12)
    a.imul_r32_r32("eax", "esi")
    a.add_r32_imm("eax", 16)
    a.cvtsi2ss("xmm0", "eax")
    a.mov_r32_imm32("eax", 7)
    a.cvtsi2ss("xmm1", "eax")
    emit_rect_xmm("xmm0", "xmm1", 8.0, 10.0, 0xFFFFFFFF)
    a.add_r32_imm("ecx", 1)
    a.cmp_r32_imm("ecx", 24)
    a.jl("hud_score_loop")

    # Lives pips (top-right, glowing cyan-white)
    a.label("hud_lives")
    a.mov_r32_mem("r8d", "r15", ST + 0x0C)
    a.mov_r32_imm32("ecx", 0)
    a.label("hud_life_loop")
    a.cmp_r32_r32("ecx", "r8d")
    a.jge("draw_sprites")
    a.mov_r32_r32("eax", "ecx")
    a.mov_r32_imm32("esi", 22)
    a.imul_r32_r32("eax", "esi")
    a.mov_r32_imm32("edx", 612)
    a.sub_r32_r32("edx", "eax")
    a.cvtsi2ss("xmm0", "edx")
    a.mov_r32_imm32("eax", 7)
    a.cvtsi2ss("xmm1", "eax")
    emit_rect_xmm("xmm0", "xmm1", 14.0, 10.0, 0xFFFFEE55)
    a.add_r32_imm("ecx", 1)
    a.jmp("hud_life_loop")

    # --- Draw textured 8x8 RGBA Player Ship (IT_DRAW_TEX_QUAD!) ---
    a.label("draw_sprites")
    a.mov_r32_mem("eax", "r15", ST + 0x00)
    a.cvtsi2ss("xmm0", "eax")
    a.mov_r32_mem("eax", "r15", ST + 0x04)
    a.cvtsi2ss("xmm1", "eax")
    a.mov_mem_imm32("r12", pm4_hdr(0x58, 12), 0)
    a.movss_mem_xmm("r12", "xmm0", 4)
    a.movss_mem_xmm("r12", "xmm1", 8)
    a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", 32.0))[0], 12)
    a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", 32.0))[0], 16)
    a.mov_r64_r64("rax", "r15")
    a.add_r64_imm("rax", SHIP_TEX)
    a.mov_mem_r64("r12", "rax", 20)
    a.mov_mem_imm32("r12", 8, 28)            # texW
    a.mov_mem_imm32("r12", 8, 32)            # texH
    a.mov_mem_imm32("r12", 0, 36)            # u0v0
    a.mov_mem_imm32("r12", (8 << 16) | 8, 40)# u1v1
    a.mov_mem_imm32("r12", 0xFFFFFFFF, 44)   # tint
    a.mov_mem_imm32("r12", 3, 48)            # flags: virtual 640x360 + alpha blend
    a.add_r64_imm("r12", 52)

    # Switch to additive glow blend for engine plume, bullets, and explosions!
    pm4_write_reg_imm(0x01E0, 2)
    a.mov_r32_mem("eax", "r15", ST + 0x00)
    a.add_r32_imm("eax", 12)
    a.cvtsi2ss("xmm0", "eax")
    a.mov_r32_mem("eax", "r15", ST + 0x04)
    a.add_r32_imm("eax", 32)
    a.cvtsi2ss("xmm1", "eax")
    emit_rect_xmm("xmm0", "xmm1", 8.0, 10.0, 0xFFFFCC44)

    # Draw active bullets (glowing cyan-white bolts)
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", BUL)
    a.mov_r32_imm32("ecx", 12)
    a.label("drw_bul_loop")
    a.mov_r32_mem("eax", "rbx", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("drw_bul_next")
    a.mov_r32_mem("eax", "rbx", 0)
    a.cvtsi2ss("xmm0", "eax")
    a.mov_r32_mem("eax", "rbx", 4)
    a.cvtsi2ss("xmm1", "eax")
    emit_rect_xmm("xmm0", "xmm1", 5.0, 14.0, 0xFFFFFFFF)
    a.label("drw_bul_next")
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("drw_bul_loop")

    # Draw enemy plasma bolts (glowing coral-orange shots)
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", EBUL)
    a.mov_r32_imm32("ecx", 2)
    a.label("drw_ebul_loop")
    a.mov_r32_mem("eax", "rbx", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("drw_ebul_next")
    a.mov_r32_mem("eax", "rbx", 0)
    a.cvtsi2ss("xmm0", "eax")
    a.mov_r32_mem("eax", "rbx", 4)
    a.cvtsi2ss("xmm1", "eax")
    emit_rect_xmm("xmm0", "xmm1", 5.0, 12.0, 0xFF3366FF)
    a.label("drw_ebul_next")
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("drw_ebul_loop")

    # Draw alpha-blended additive explosion particles!
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", PRT)
    a.mov_r32_imm32("ecx", 12)
    a.label("drw_prt_loop")
    a.mov_r32_mem("eax", "rbx", 16)
    a.cmp_r32_imm("eax", 0)
    a.jle("drw_prt_next")
    a.mov_r32_mem("eax", "rbx", 0)
    a.cvtsi2ss("xmm0", "eax")
    a.mov_r32_mem("eax", "rbx", 4)
    a.cvtsi2ss("xmm1", "eax")
    emit_rect_xmm("xmm0", "xmm1", 7.0, 7.0, 0xCC44BBFF)
    a.label("drw_prt_next")
    a.add_r64_imm("rbx", 20)
    a.sub_r32_imm("ecx", 1)
    a.jne("drw_prt_loop")

    # Draw enemies via textured 8x8 RGBA sprite + /app0 palette tint!
    pm4_write_reg_imm(0x01E0, 1)
    a.mov_r32_mem("r9d", "r15", 0x108)  # enemy tint
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", ENE)
    a.mov_r32_imm32("ecx", 12)
    a.label("drw_ene_loop")
    a.mov_r32_mem("eax", "rbx", 8)
    a.cmp_r32_imm("eax", 0)
    a.je("drw_ene_next")
    a.mov_r32_mem("eax", "rbx", 0)
    a.cvtsi2ss("xmm0", "eax")
    a.mov_r32_mem("eax", "rbx", 4)
    a.cvtsi2ss("xmm1", "eax")
    a.mov_mem_imm32("r12", pm4_hdr(0x58, 12), 0)
    a.movss_mem_xmm("r12", "xmm0", 4)
    a.movss_mem_xmm("r12", "xmm1", 8)
    a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", 32.0))[0], 12)
    a.mov_mem_imm32("r12", struct.unpack("<I", struct.pack("<f", 24.0))[0], 16)
    a.mov_r64_r64("rax", "r15")
    a.add_r64_imm("rax", ENE_TEX)
    a.mov_mem_r64("r12", "rax", 20)
    a.mov_mem_imm32("r12", 8, 28)
    a.mov_mem_imm32("r12", 8, 32)
    a.mov_mem_imm32("r12", 0, 36)
    a.mov_mem_imm32("r12", (8 << 16) | 8, 40)
    a.mov_mem_r32("r12", "r9d", 44)
    a.mov_mem_imm32("r12", 3, 48)
    a.add_r64_imm("r12", 52)
    a.label("drw_ene_next")
    a.add_r64_imm("rbx", 12)
    a.sub_r32_imm("ecx", 1)
    a.jne("drw_ene_loop")

    # Game-over stark monochrome card overlay
    a.mov_r32_mem("eax", "r15", ST + 0x1C)
    a.cmp_r32_imm("eax", 0)
    a.je("submit_frame")
    pm4_write_reg_imm(0x01E0, 0)
    emit_rect_imm(170.0, 130.0, 300.0, 90.0, 0xFFFFFFFF)
    emit_rect_imm(174.0, 134.0, 292.0, 82.0, 0xFF0A0A0D)
    emit_rect_imm(210.0, 162.0, 220.0, 8.0, 0xFFFFFFFF)
    emit_rect_imm(250.0, 182.0, 140.0, 6.0, 0xFF4477FF)

    # Submit PM4 DCB + Flip!
    a.label("submit_frame")
    a.mov_r64_r64("rax", "r15")
    a.add_r64_imm("rax", DCB)
    a.mov_r64_r64("rdx", "r12")
    a.sub_r64_r64("rdx", "rax")        # dcb size in bytes
    a.mov_mem_r64("r15", "rax", 0xA0)
    a.mov_mem_r32("r15", "edx", 0xA8)
    a.mov_r32_imm32("edi", 1)
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0xA0)
    a.mov_r64_r64("rdx", "r15")
    a.add_r64_imm("rdx", 0xA8)
    a.mov_r32_imm32("ecx", 0)
    a.mov_r32_imm32("r8", 0)
    a.mov_r32_imm32("r9", 1)
    a.call("plt_sceGnmSubmitAndFlipCommandBuffers")

    # Reactive DS4 LightBar + Vibration
    a.mov_r32_mem("eax", "r15", ST + 0x28)
    a.cmp_r32_imm("eax", 0)
    a.jle("vib_off")
    a.sub_r32_imm("eax", 1)
    a.mov_mem_r32("r15", "eax", ST + 0x28)
    a.mov_mem_imm32("r15", 0x000080C0, 0x90)
    a.mov_mem_imm32("r15", 0x003344FF, 0x80)
    a.jmp("send_pad_fx")
    a.label("vib_off")
    a.mov_mem_imm32("r15", 0, 0x90)
    a.mov_mem_imm32("r15", 0x00FFEE44, 0x80)
    a.label("send_pad_fx")
    a.mov_r64_r64("rdi", "r13")
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0x80)
    a.call("plt_scePadSetLightBar")
    a.mov_r64_r64("rdi", "r13")
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", 0x90)
    a.call("plt_scePadSetVibration")

    # Synthesize crisp square-wave laser / boom SFX onto AAudio
    a.mov_r32_mem("r8d", "r15", ST + 0x20)
    a.mov_r64_r64("rbx", "r15")
    a.add_r64_imm("rbx", AUD)
    a.cmp_r32_imm("r8d", 0)
    a.jle("aud_silence")
    a.sub_r32_imm("r8d", 1)
    a.mov_mem_r32("r15", "r8d", ST + 0x20)
    a.mov_r32_mem("r9d", "r15", ST + 0x24)
    a.mov_r32_imm32("ecx", 0)
    a.label("aud_wave_loop")
    a.mov_r32_r32("eax", "ecx")
    a.shr_r32_imm("eax", 4)
    a.imul_r32_r32("eax", "r9d")
    a.and_r32_imm("eax", 16)
    a.cmp_r32_imm("eax", 0)
    a.je("aud_neg")
    a.mov_mem_imm32("rbx", 0x16001600, 0)
    a.jmp("aud_step")
    a.label("aud_neg")
    a.mov_mem_imm32("rbx", 0xEA00EA00, 0)
    a.label("aud_step")
    a.add_r64_imm("rbx", 4)
    a.add_r32_imm("ecx", 1)
    a.cmp_r32_imm("ecx", 256)
    a.jl("aud_wave_loop")
    a.jmp("aud_send")
    a.label("aud_silence")
    a.mov_r32_imm32("ecx", 256)
    a.label("aud_sil_loop")
    a.mov_mem_imm32("rbx", 0, 0)
    a.add_r64_imm("rbx", 4)
    a.sub_r32_imm("ecx", 1)
    a.jne("aud_sil_loop")
    a.label("aud_send")
    a.mov_r64_r64("rdi", "r14")
    a.mov_r64_r64("rsi", "r15")
    a.add_r64_imm("rsi", AUD)
    a.call("plt_sceAudioOutOutput")

    a.jmp("frame_loop")

    # Data & 8x8 RGBA sprites
    a.align(4)
    a.label("spr_ship")
    ship_rows = [
        "...WW...",
        "...WW...",
        "..WCCW..",
        ".WWCCWW.",
        "WWWCCWWW",
        "WC.WW.CW",
        "W..WW..W",
        "...CC...",
    ]
    pal = {".": 0x00000000, "W": 0xFFFFFFFF, "C": 0xFFFFEE44}
    for row in ship_rows:
        for ch in row:
            a.u32(pal[ch])

    a.label("spr_enemy")
    ene_rows = [
        "..WWWW..",
        ".WWWWWW.",
        "WW.WW.WW",
        "WWWWWWWW",
        ".W.WW.W.",
        "W..WW..W",
        ".W....W.",
        "W......W",
    ]
    for row in ene_rows:
        for ch in row:
            a.u32(0xFFFFFFFF if ch == "W" else 0x00000000)

    a.label("path_level")
    a.cstr("/app0/assets/level.dat")
    a.label("str_loaded_app0")
    a.cstr("[ZERO-VECTOR] Loaded /app0/assets/level.dat successfully!")
    a.label("str_banner")
    a.cstr("[Gunther] ZERO-VECTOR (BREW00005) booted at 60 FPS!")

    elf_bytes = build_orbis_elf64(a, imports, needed, bss_size=0x20000)
    # 16-byte /app0/assets/level.dat: bg=0xFF100B0B, accent=0xFFFFFFFF, enemyTint=0xFF6688FF, speed=2
    level_dat = struct.pack("<IIII", 0xFF100B0B, 0xFFFFFFFF, 0xFF6688FF, 2)
    return elf_bytes, level_dat


def main():
    out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        "app", "src", "main", "assets", "homebrew"
    )
    os.makedirs(out_dir, exist_ok=True)

    demos = [
        ("orbis_cube.elf", build_orbis_cube(), {
            "TITLE": "Orbis 3D Cube (PM4)",
            "TITLE_ID": "BREW00001",
            "APP_VER": "01.00",
            "CATEGORY": "gd",
            "SYSTEM_VER": 0x09000000,
        }),
        ("orbis_plasma.elf", build_orbis_plasma(), {
            "TITLE": "Orbis Plasma & Synth",
            "TITLE_ID": "BREW00002",
            "APP_VER": "01.00",
            "CATEGORY": "gd",
            "SYSTEM_VER": 0x09000000,
        }),
        ("orbis_selftest.elf", build_orbis_selftest(), {
            "TITLE": "CPU & NID Self-Test",
            "TITLE_ID": "BREW00003",
            "APP_VER": "01.00",
            "CATEGORY": "gd",
            "SYSTEM_VER": 0x09000000,
        }),
        ("orbis_starfield.elf", build_orbis_starfield(), {
            "TITLE": "Orbis Crystal 3D (IB)",
            "TITLE_ID": "BREW00004",
            "APP_VER": "02.00",
            "CATEGORY": "gd",
            "SYSTEM_VER": 0x09000000,
        }),
    ]

    for fname, elf_bytes, sfo_dict in demos:
        elf_path = os.path.join(out_dir, fname)
        with open(elf_path, "wb") as f:
            f.write(elf_bytes)
        sfo_name = fname.replace(".elf", ".sfo")
        sfo_bytes = build_sfo(sfo_dict)
        with open(os.path.join(out_dir, sfo_name), "wb") as f:
            f.write(sfo_bytes)
        print(f"Generated {fname} ({len(elf_bytes)} bytes) + {sfo_name} ({len(sfo_bytes)} bytes)")

    # Generate full extracted /app0 game folder for BREW00005 ZERO-VECTOR
    zv_elf, zv_level = build_orbis_zerovector()
    zv_dir = os.path.join(out_dir, "games", "BREW00005")
    os.makedirs(os.path.join(zv_dir, "sce_sys"), exist_ok=True)
    os.makedirs(os.path.join(zv_dir, "assets"), exist_ok=True)
    zv_sfo = build_sfo({
        "TITLE": "ZERO-VECTOR",
        "TITLE_ID": "BREW00005",
        "APP_VER": "01.00",
        "CATEGORY": "gd",
        "SYSTEM_VER": 0x09000000,
    })
    with open(os.path.join(zv_dir, "eboot.bin"), "wb") as f:
        f.write(zv_elf)
    with open(os.path.join(zv_dir, "sce_sys", "param.sfo"), "wb") as f:
        f.write(zv_sfo)
    with open(os.path.join(zv_dir, "assets", "level.dat"), "wb") as f:
        f.write(zv_level)
    print(f"Generated games/BREW00005/ (eboot.bin={len(zv_elf)}B, param.sfo={len(zv_sfo)}B, level.dat={len(zv_level)}B)")

    sample_sfo = build_sfo({
        "TITLE": "Gunther Sample fPKG",
        "TITLE_ID": "BREW00001",
        "APP_VER": "01.00",
        "CATEGORY": "gd",
        "CONTENT_ID": "EP9000-BREW00001_00-GUNTHERHOMEBREW0",
    })
    pkg_bytes = build_sample_fpkg(sample_sfo, "EP9000-BREW00001_00-GUNTHERHOMEBREW0")
    pkg_path = os.path.join(out_dir, "sample_homebrew.pkg")
    with open(pkg_path, "wb") as f:
        f.write(pkg_bytes)
    print(f"Generated sample_homebrew.pkg ({len(pkg_bytes)} bytes)")


if __name__ == "__main__":
    main()
