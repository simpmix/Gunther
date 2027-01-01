#include "gunther/cpu/jit/aarch64_emitter.h"

namespace gunther::jit {

u8 AArch64Emitter::sizeCode(u8 byteSize) {
    switch (byteSize) {
        case 1: return 0;
        case 2: return 1;
        case 4: return 2;
        default: return 3;
    }
}

void AArch64Emitter::patchB(std::size_t idx, std::size_t targetIdx) {
    i32 delta = static_cast<i32>(targetIdx) - static_cast<i32>(idx);
    code_[idx] = 0x14000000u | (static_cast<u32>(delta) & 0x03FFFFFFu);
}

void AArch64Emitter::patchBCond(std::size_t idx, A64Cond cond, std::size_t targetIdx) {
    i32 delta = static_cast<i32>(targetIdx) - static_cast<i32>(idx);
    code_[idx] = 0x54000000u | ((static_cast<u32>(delta) & 0x7FFFFu) << 5) | (static_cast<u32>(cond) & 0xFu);
}

void AArch64Emitter::patchCbz(std::size_t idx, u8 rt, bool is64, bool nonZero, std::size_t targetIdx) {
    i32 delta = static_cast<i32>(targetIdx) - static_cast<i32>(idx);
    u32 sf = is64 ? 1u : 0u;
    u32 op = nonZero ? 1u : 0u;
    code_[idx] = (sf << 31) | 0x34000000u | (op << 24) | ((static_cast<u32>(delta) & 0x7FFFFu) << 5) | (rt & 0x1Fu);
}

void AArch64Emitter::patchTbz(std::size_t idx, u8 rt, u8 bit, bool nonZero, std::size_t targetIdx) {
    i32 delta = static_cast<i32>(targetIdx) - static_cast<i32>(idx);
    u32 b5 = (static_cast<u32>(bit) >> 5) & 1u;
    u32 b40 = static_cast<u32>(bit) & 0x1Fu;
    u32 op = nonZero ? 1u : 0u;
    code_[idx] = (b5 << 31) | 0x36000000u | (op << 24) | (b40 << 19) |
                 ((static_cast<u32>(delta) & 0x3FFFu) << 5) | (rt & 0x1Fu);
}

void AArch64Emitter::nop() { emitWord(0xD503201Fu); }
void AArch64Emitter::brk(u16 imm16) { emitWord(0xD4200000u | (static_cast<u32>(imm16) << 5)); }
void AArch64Emitter::dmbIsh() { emitWord(0xD5033BBFu); }
void AArch64Emitter::ret(u8 rn) { emitWord(0xD65F0000u | ((rn & 0x1Fu) << 5)); }
void AArch64Emitter::br(u8 rn) { emitWord(0xD61F0000u | ((rn & 0x1Fu) << 5)); }
void AArch64Emitter::blr(u8 rn) { emitWord(0xD63F0000u | ((rn & 0x1Fu) << 5)); }
void AArch64Emitter::bImm(i32 wordDelta) { emitWord(0x14000000u | (static_cast<u32>(wordDelta) & 0x03FFFFFFu)); }
void AArch64Emitter::blImm(i32 wordDelta) { emitWord(0x94000000u | (static_cast<u32>(wordDelta) & 0x03FFFFFFu)); }

void AArch64Emitter::bCondImm(A64Cond cond, i32 wordDelta) {
    emitWord(0x54000000u | ((static_cast<u32>(wordDelta) & 0x7FFFFu) << 5) | (static_cast<u32>(cond) & 0xFu));
}

void AArch64Emitter::movz(u8 rd, u16 imm16, u8 shift16, bool is64) {
    u32 sf = is64 ? 1u : 0u;
    emitWord((sf << 31) | 0x52800000u | ((shift16 & 3u) << 21) | (static_cast<u32>(imm16) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::movn(u8 rd, u16 imm16, u8 shift16, bool is64) {
    u32 sf = is64 ? 1u : 0u;
    emitWord((sf << 31) | 0x12800000u | ((shift16 & 3u) << 21) | (static_cast<u32>(imm16) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::movk(u8 rd, u16 imm16, u8 shift16, bool is64) {
    u32 sf = is64 ? 1u : 0u;
    emitWord((sf << 31) | 0x72800000u | ((shift16 & 3u) << 21) | (static_cast<u32>(imm16) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::movImm64(u8 rd, u64 value) {
    // Choose MOVN when more 16-bit halfwords are 0xFFFF than 0x0000 (cuts masks & negative immediates).
    int zeros = 0, ones = 0;
    for (u8 c = 0; c < 4; ++c) {
        u16 part = static_cast<u16>((value >> (c * 16)) & 0xFFFFu);
        if (part == 0x0000u) zeros++;
        else if (part == 0xFFFFu) ones++;
    }
    if (ones > zeros) {
        bool started = false;
        for (u8 c = 0; c < 4; ++c) {
            u16 part = static_cast<u16>((value >> (c * 16)) & 0xFFFFu);
            if (!started && part != 0xFFFFu) {
                movn(rd, static_cast<u16>(~part), c, true);
                started = true;
            }
        }
        if (!started) {
            movn(rd, 0, 0, true);
            return;
        }
        bool firstEmitted = false;
        for (u8 c = 0; c < 4; ++c) {
            u16 part = static_cast<u16>((value >> (c * 16)) & 0xFFFFu);
            if (part == 0xFFFFu) continue;
            if (!firstEmitted) { firstEmitted = true; continue; }
            movk(rd, part, c, true);
        }
        return;
    }
    bool firstEmitted = false;
    for (u8 chunk = 0; chunk < 4; ++chunk) {
        u16 part = static_cast<u16>((value >> (chunk * 16)) & 0xFFFFu);
        if (part == 0) continue;
        if (!firstEmitted) {
            movz(rd, part, chunk, true);
            firstEmitted = true;
        } else {
            movk(rd, part, chunk, true);
        }
    }
    if (!firstEmitted) {
        movz(rd, 0, 0, true);
    }
}

void AArch64Emitter::movReg(u8 rd, u8 rm, bool is64) {
    orrReg(rd, kXzr, rm, is64);
}

void AArch64Emitter::addImm(u8 rd, u8 rn, u16 imm12, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x11000000u | ((imm12 & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::subImm(u8 rd, u8 rn, u16 imm12, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x51000000u | ((imm12 & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::addsImm(u8 rd, u8 rn, u16 imm12, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x31000000u | ((imm12 & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::subsImm(u8 rd, u8 rn, u16 imm12, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x71000000u | ((imm12 & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::addReg(u8 rd, u8 rn, u8 rm, bool is64, bool setFlags) {
    emitWord(((is64 ? 1u : 0u) << 31) | (setFlags ? (1u << 29) : 0u) | 0x0B000000u |
             ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::subReg(u8 rd, u8 rn, u8 rm, bool is64, bool setFlags) {
    emitWord(((is64 ? 1u : 0u) << 31) | (1u << 30) | (setFlags ? (1u << 29) : 0u) | 0x0B000000u |
             ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::cmpReg(u8 rn, u8 rm, bool is64) {
    subReg(kXzr, rn, rm, is64, true);
}

void AArch64Emitter::andReg(u8 rd, u8 rn, u8 rm, bool is64, bool setFlags) {
    u32 opc = setFlags ? 3u : 0u;
    emitWord(((is64 ? 1u : 0u) << 31) | (opc << 29) | 0x0A000000u |
             ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::orrReg(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | (1u << 29) | 0x0A000000u |
             ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::orrRegLsl(u8 rd, u8 rn, u8 rm, u8 shift, bool is64) {
    u32 sh = static_cast<u32>(shift) & (is64 ? 63u : 31u);
    emitWord(((is64 ? 1u : 0u) << 31) | (1u << 29) | 0x0A000000u |
             ((rm & 0x1Fu) << 16) | (sh << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::eorReg(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | (2u << 29) | 0x0A000000u |
             ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::mvnReg(u8 rd, u8 rm, bool is64) {
    // ORN rd, xzr, rm
    emitWord(((is64 ? 1u : 0u) << 31) | (1u << 29) | 0x0A200000u |
             ((rm & 0x1Fu) << 16) | (kXzr << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::mulReg(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1B007C00u |
             ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::smulh(u8 rd, u8 rn, u8 rm) {
    emitWord(0x9B407C00u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::umulh(u8 rd, u8 rn, u8 rm) {
    emitWord(0x9BC07C00u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::sdiv(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1AC00C00u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::udiv(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1AC00800u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::lslReg(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1AC02000u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::lsrReg(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1AC02400u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::asrReg(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1AC02800u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::rorReg(u8 rd, u8 rn, u8 rm, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1AC02C00u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::lslImm(u8 rd, u8 rn, u8 shift, bool is64) {
    u32 s = static_cast<u32>(shift) & (is64 ? 63u : 31u);
    if (s == 0) { movReg(rd, rn, is64); return; }
    if (is64) {
        u32 immr = (64u - s) & 63u;
        u32 imms = 63u - s;
        emitWord(0xD3400000u | (immr << 16) | (imms << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else {
        u32 immr = (32u - s) & 31u;
        u32 imms = 31u - s;
        emitWord(0x53000000u | (immr << 16) | (imms << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    }
}

void AArch64Emitter::lsrImm(u8 rd, u8 rn, u8 shift, bool is64) {
    u32 s = static_cast<u32>(shift) & (is64 ? 63u : 31u);
    if (s == 0) { movReg(rd, rn, is64); return; }
    if (is64) {
        emitWord(0xD3400000u | (s << 16) | (63u << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else {
        emitWord(0x53000000u | (s << 16) | (31u << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    }
}

void AArch64Emitter::asrImm(u8 rd, u8 rn, u8 shift, bool is64) {
    u32 s = static_cast<u32>(shift) & (is64 ? 63u : 31u);
    if (s == 0) { movReg(rd, rn, is64); return; }
    if (is64) {
        emitWord(0x93400000u | (s << 16) | (63u << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else {
        emitWord(0x13000000u | (s << 16) | (31u << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    }
}

void AArch64Emitter::rorImm(u8 rd, u8 rn, u8 shift, bool is64) {
    u32 s = static_cast<u32>(shift) & (is64 ? 63u : 31u);
    if (s == 0) { movReg(rd, rn, is64); return; }
    emitWord((is64 ? 0x93C00000u : 0x13800000u) | ((rn & 0x1Fu) << 16) | (s << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::sxt(u8 rd, u8 rn, u8 srcBytes, bool is64) {
    if (srcBytes == 1) {
        u32 base = is64 ? 0x93401C00u : 0x13001C00u;
        emitWord(base | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else if (srcBytes == 2) {
        u32 base = is64 ? 0x93403C00u : 0x13003C00u;
        emitWord(base | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else if (srcBytes == 4 && is64) {
        emitWord(0x93407C00u | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else {
        movReg(rd, rn, is64);
    }
}

void AArch64Emitter::uxt(u8 rd, u8 rn, u8 srcBytes) {
    if (srcBytes == 1) {
        // UBFM Wd, Wn, #0, #7 (zero-extends upper 32 bits of Xd automatically)
        emitWord(0x53001C00u | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else if (srcBytes == 2) {
        // UBFM Wd, Wn, #0, #15 (zero-extends upper 32 bits of Xd automatically)
        emitWord(0x53003C00u | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
    } else {
        movReg(rd, rn, false);
    }
}

void AArch64Emitter::csel(u8 rd, u8 rn, u8 rm, A64Cond cond, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1A800000u |
             ((rm & 0x1Fu) << 16) | ((static_cast<u32>(cond) & 0xFu) << 12) |
             ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::cset(u8 rd, A64Cond cond, bool is64) {
    A64Cond inv = static_cast<A64Cond>(static_cast<u8>(cond) ^ 1u);
    emitWord(((is64 ? 1u : 0u) << 31) | 0x1A800400u |
             (kXzr << 16) | ((static_cast<u32>(inv) & 0xFu) << 12) | (kXzr << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::clz(u8 rd, u8 rn, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x5AC01000u | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::rbit(u8 rd, u8 rn, bool is64) {
    emitWord(((is64 ? 1u : 0u) << 31) | 0x5AC00000u | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::rev(u8 rd, u8 rn, bool is64) {
    u32 opc = is64 ? 3u : 2u;
    emitWord(((is64 ? 1u : 0u) << 31) | 0x5AC00000u | (opc << 10) | ((rn & 0x1Fu) << 5) | (rd & 0x1Fu));
}

void AArch64Emitter::ldrUnsigned(u8 rt, u8 rn, u32 byteOffset, u8 byteSize) {
    u32 sz = sizeCode(byteSize);
    u32 scaled = byteOffset >> sz;
    emitWord((sz << 30) | 0x39400000u | ((scaled & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (rt & 0x1Fu));
}

void AArch64Emitter::strUnsigned(u8 rt, u8 rn, u32 byteOffset, u8 byteSize) {
    u32 sz = sizeCode(byteSize);
    u32 scaled = byteOffset >> sz;
    emitWord((sz << 30) | 0x39000000u | ((scaled & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (rt & 0x1Fu));
}

void AArch64Emitter::ldrRegOffset(u8 rt, u8 rn, u8 rm, u8 byteSize) {
    u32 sz = sizeCode(byteSize);
    emitWord((sz << 30) | 0x38606800u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rt & 0x1Fu));
}

void AArch64Emitter::strRegOffset(u8 rt, u8 rn, u8 rm, u8 byteSize) {
    u32 sz = sizeCode(byteSize);
    emitWord((sz << 30) | 0x38206800u | ((rm & 0x1Fu) << 16) | ((rn & 0x1Fu) << 5) | (rt & 0x1Fu));
}

void AArch64Emitter::stpPre(u8 rt1, u8 rt2, u8 rn, i32 byteOffset) {
    u32 imm7 = static_cast<u32>(byteOffset / 8) & 0x7Fu;
    emitWord(0xA9800000u | (imm7 << 15) | ((rt2 & 0x1Fu) << 10) | ((rn & 0x1Fu) << 5) | (rt1 & 0x1Fu));
}

void AArch64Emitter::ldpPost(u8 rt1, u8 rt2, u8 rn, i32 byteOffset) {
    u32 imm7 = static_cast<u32>(byteOffset / 8) & 0x7Fu;
    emitWord(0xA8C00000u | (imm7 << 15) | ((rt2 & 0x1Fu) << 10) | ((rn & 0x1Fu) << 5) | (rt1 & 0x1Fu));
}

void AArch64Emitter::ldrQ(u8 vt, u8 rn, u32 byteOffset) {
    u32 scaled = byteOffset >> 4;
    emitWord(0x3DC00000u | ((scaled & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (vt & 0x1Fu));
}

void AArch64Emitter::strQ(u8 vt, u8 rn, u32 byteOffset) {
    u32 scaled = byteOffset >> 4;
    emitWord(0x3D800000u | ((scaled & 0xFFFu) << 10) | ((rn & 0x1Fu) << 5) | (vt & 0x1Fu));
}

void AArch64Emitter::fadd4s(u8 vd, u8 vn, u8 vm) { emitWord(0x4E20D400u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fsub4s(u8 vd, u8 vn, u8 vm) { emitWord(0x4EA0D400u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fmul4s(u8 vd, u8 vn, u8 vm) { emitWord(0x6E20DC00u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fdiv4s(u8 vd, u8 vn, u8 vm) { emitWord(0x6E20FC00u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fmax4s(u8 vd, u8 vn, u8 vm) { emitWord(0x4E20F400u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fmin4s(u8 vd, u8 vn, u8 vm) { emitWord(0x4EA0F400u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fcmgt4s(u8 vd, u8 vn, u8 vm) { emitWord(0x6EA0E400u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::bsl16b(u8 vd, u8 vn, u8 vm) { emitWord(0x6E601C00u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fmovOne4s(u8 vd) { emitWord(0x4F03F600u | (vd & 31u)); }
void AArch64Emitter::movLaneS(u8 vd, u8 dstLane, u8 vn, u8 srcLane) {
    u32 imm5 = ((static_cast<u32>(dstLane) & 3u) << 3) | 0x04u;
    u32 imm4 = (static_cast<u32>(srcLane) & 3u) << 2;
    emitWord(0x6E000400u | (imm5 << 16) | (imm4 << 11) | ((vn & 31u) << 5) | (vd & 31u));
}
void AArch64Emitter::fmla4s(u8 vd, u8 vn, u8 vm) { emitWord(0x4E20CC00u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::fsqrt4s(u8 vd, u8 vn) { emitWord(0x6EA1F800u | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::vand16b(u8 vd, u8 vn, u8 vm) { emitWord(0x4E201C00u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::vorr16b(u8 vd, u8 vn, u8 vm) { emitWord(0x4EA01C00u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::veor16b(u8 vd, u8 vn, u8 vm) { emitWord(0x6E201C00u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::vadd4s(u8 vd, u8 vn, u8 vm) { emitWord(0x4EA08400u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }
void AArch64Emitter::vsub4s(u8 vd, u8 vn, u8 vm) { emitWord(0x6EA08400u | ((vm & 31u) << 16) | ((vn & 31u) << 5) | (vd & 31u)); }

void AArch64Emitter::emitPrologue() {
    // AAPCS64 trampoline signature: u64 (*fn)(CpuState* x0, u8* memBase x1, u64 fuel x2)
    stpPre(kFp, kLr, kSp, -16);
    addImm(kFp, kSp, 0, true); // MOV X29, SP (ORR uses XZR for reg 31; ADD imm uses SP!)
    stpPre(26, 27, kSp, -16);
    stpPre(28, 19, kSp, -16);
    movReg(kRegCpuState, 0);
    movReg(kRegMemBase, 1);
    movReg(kRegFuel, 2);
}

void AArch64Emitter::emitEpilogue() {
    // Return remaining fuel in X0
    movReg(0, kRegFuel);
    ldpPost(28, 19, kSp, 16);
    ldpPost(26, 27, kSp, 16);
    ldpPost(kFp, kLr, kSp, 16);
    ret(kLr);
}

} // namespace gunther::jit
