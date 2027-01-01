#pragma once

#include "gunther/common/types.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace gunther::jit {

// ARM64 (AArch64) condition codes (matches ARMv8-A Architecture Reference Manual)
enum class A64Cond : u8 {
    EQ = 0x0, NE = 0x1, CS = 0x2, CC = 0x3,
    MI = 0x4, PL = 0x5, VS = 0x6, VC = 0x7,
    HI = 0x8, LS = 0x9, GE = 0xA, LT = 0xB,
    GT = 0xC, LE = 0xD, AL = 0xE, NV = 0xF,
};

constexpr u8 kXzr = 31;
constexpr u8 kSp  = 31;
constexpr u8 kLr  = 30;
constexpr u8 kFp  = 29;

// Dedicated pinned ABI registers inside Gunther's AArch64 JIT code:
constexpr u8 kRegCpuState = 28; // X28 = CpuState*
constexpr u8 kRegMemBase  = 27; // X27 = OrbisArena guestBase (Fastmem) or nullptr (slow helper mode)
constexpr u8 kRegFuel     = 26; // X26 = Remaining slice instruction budget
constexpr u8 kRegTmp0     = 9;
constexpr u8 kRegTmp1     = 10;
constexpr u8 kRegTmp2     = 11;
constexpr u8 kRegTmp3     = 12;

// Clean-room, zero-dependency AArch64 (ARMv8-A + NEON) machine-code assembler.
// Compiles identically on all host platforms so CI/desktop tests can verify emitted code words.
class AArch64Emitter {
public:
    AArch64Emitter() { code_.reserve(256); }

    const std::vector<u32>& code() const { return code_; }
    std::size_t wordOffset() const { return code_.size(); }
    std::size_t byteSize() const { return code_.size() * 4u; }
    void clear() { code_.clear(); }
    void emitWord(u32 insn) { code_.push_back(insn); }

    // Label/branch patch helpers
    std::size_t emitPlaceholder() {
        std::size_t idx = code_.size();
        code_.push_back(0xD503201Fu); // NOP
        return idx;
    }
    void patchB(std::size_t idx, std::size_t targetIdx);
    void patchBCond(std::size_t idx, A64Cond cond, std::size_t targetIdx);
    void patchCbz(std::size_t idx, u8 rt, bool is64, bool nonZero, std::size_t targetIdx);
    void patchTbz(std::size_t idx, u8 rt, u8 bit, bool nonZero, std::size_t targetIdx);

    // Core scalar integer
    void nop();
    void brk(u16 imm16 = 0);
    void dmbIsh();
    void ret(u8 rn = kLr);
    void br(u8 rn);
    void blr(u8 rn);
    void bImm(i32 wordDelta);
    void blImm(i32 wordDelta);
    void bCondImm(A64Cond cond, i32 wordDelta);

    void movz(u8 rd, u16 imm16, u8 shift16 = 0, bool is64 = true);
    void movn(u8 rd, u16 imm16, u8 shift16 = 0, bool is64 = true);
    void movk(u8 rd, u16 imm16, u8 shift16 = 0, bool is64 = true);
    void movImm64(u8 rd, u64 value);
    void movReg(u8 rd, u8 rm, bool is64 = true);

    void addImm(u8 rd, u8 rn, u16 imm12, bool is64 = true);
    void subImm(u8 rd, u8 rn, u16 imm12, bool is64 = true);
    void addsImm(u8 rd, u8 rn, u16 imm12, bool is64 = true);
    void subsImm(u8 rd, u8 rn, u16 imm12, bool is64 = true);

    void addReg(u8 rd, u8 rn, u8 rm, bool is64 = true, bool setFlags = false);
    void subReg(u8 rd, u8 rn, u8 rm, bool is64 = true, bool setFlags = false);
    void cmpReg(u8 rn, u8 rm, bool is64 = true);
    void andReg(u8 rd, u8 rn, u8 rm, bool is64 = true, bool setFlags = false);
    void orrReg(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void orrRegLsl(u8 rd, u8 rn, u8 rm, u8 shift, bool is64 = true);
    void eorReg(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void mvnReg(u8 rd, u8 rm, bool is64 = true);

    void mulReg(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void smulh(u8 rd, u8 rn, u8 rm);
    void umulh(u8 rd, u8 rn, u8 rm);
    void sdiv(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void udiv(u8 rd, u8 rn, u8 rm, bool is64 = true);

    void lslReg(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void lsrReg(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void asrReg(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void rorReg(u8 rd, u8 rn, u8 rm, bool is64 = true);
    void lslImm(u8 rd, u8 rn, u8 shift, bool is64 = true);
    void lsrImm(u8 rd, u8 rn, u8 shift, bool is64 = true);
    void asrImm(u8 rd, u8 rn, u8 shift, bool is64 = true);
    void rorImm(u8 rd, u8 rn, u8 shift, bool is64 = true);
    void sxt(u8 rd, u8 rn, u8 srcBytes, bool is64 = true);
    void uxt(u8 rd, u8 rn, u8 srcBytes);

    void csel(u8 rd, u8 rn, u8 rm, A64Cond cond, bool is64 = true);
    void cset(u8 rd, A64Cond cond, bool is64 = true);
    void clz(u8 rd, u8 rn, bool is64 = true);
    void rbit(u8 rd, u8 rn, bool is64 = true);
    void rev(u8 rd, u8 rn, bool is64 = true);

    // Load / store (unsigned scaled offset + register offset for Fastmem + frame STP/LDP)
    void ldrUnsigned(u8 rt, u8 rn, u32 byteOffset, u8 byteSize);
    void strUnsigned(u8 rt, u8 rn, u32 byteOffset, u8 byteSize);
    void ldrRegOffset(u8 rt, u8 rn, u8 rm, u8 byteSize);
    void strRegOffset(u8 rt, u8 rn, u8 rm, u8 byteSize);
    void stpPre(u8 rt1, u8 rt2, u8 rn, i32 byteOffset);
    void ldpPost(u8 rt1, u8 rt2, u8 rn, i32 byteOffset);
    void ldrQ(u8 vt, u8 rn, u32 byteOffset);
    void strQ(u8 vt, u8 rn, u32 byteOffset);

    // NEON 128-bit vector instructions (XMM0..XMM15 -> V16..V31)
    void fadd4s(u8 vd, u8 vn, u8 vm);
    void fsub4s(u8 vd, u8 vn, u8 vm);
    void fmul4s(u8 vd, u8 vn, u8 vm);
    void fdiv4s(u8 vd, u8 vn, u8 vm);
    void fmax4s(u8 vd, u8 vn, u8 vm);
    void fmin4s(u8 vd, u8 vn, u8 vm);
    void fcmgt4s(u8 vd, u8 vn, u8 vm);
    void bsl16b(u8 vd, u8 vn, u8 vm);
    void fmovOne4s(u8 vd);
    void movLaneS(u8 vd, u8 dstLane, u8 vn, u8 srcLane);
    void fmla4s(u8 vd, u8 vn, u8 vm);
    void fsqrt4s(u8 vd, u8 vn);
    void vand16b(u8 vd, u8 vn, u8 vm);
    void vorr16b(u8 vd, u8 vn, u8 vm);
    void veor16b(u8 vd, u8 vn, u8 vm);
    void vadd4s(u8 vd, u8 vn, u8 vm);
    void vsub4s(u8 vd, u8 vn, u8 vm);

    // Emit reusable JIT prologue / epilogue preserving X19-X30
    void emitPrologue();
    void emitEpilogue();

private:
    static u8 sizeCode(u8 byteSize);
    std::vector<u32> code_;
};

} // namespace gunther::jit
