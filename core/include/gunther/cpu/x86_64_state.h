#pragma once

#include "gunther/common/types.h"

#include <array>
#include <cstring>
#include <string>

namespace gunther {

enum RegIndex : int {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3,
    RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8  = 8, R9  = 9, R10 = 10, R11 = 11,
    R12 = 12, R13 = 13, R14 = 14, R15 = 15,
};

namespace RFlags {
constexpr u64 CF = 1ULL << 0;
constexpr u64 PF = 1ULL << 2;
constexpr u64 AF = 1ULL << 4;
constexpr u64 ZF = 1ULL << 6;
constexpr u64 SF = 1ULL << 7;
constexpr u64 DF = 1ULL << 10;
constexpr u64 OF = 1ULL << 11;
constexpr u64 Fixed1 = 1ULL << 1;
} // namespace RFlags

struct alignas(16) XmmReg {
    u8 bytes[16]{};

    u64 lo64() const { u64 v; std::memcpy(&v, bytes, 8); return v; }
    u64 hi64() const { u64 v; std::memcpy(&v, bytes + 8, 8); return v; }
    void setLo64(u64 v) { std::memcpy(bytes, &v, 8); }
    void setHi64(u64 v) { std::memcpy(bytes + 8, &v, 8); }

    u32 u32At(int i) const { u32 v; std::memcpy(&v, bytes + i * 4, 4); return v; }
    void setU32At(int i, u32 v) { std::memcpy(bytes + i * 4, &v, 4); }

    f32 f32At(int i) const { f32 v; std::memcpy(&v, bytes + i * 4, 4); return v; }
    void setF32At(int i, f32 v) { std::memcpy(bytes + i * 4, &v, 4); }

    f64 f64At(int i) const { f64 v; std::memcpy(&v, bytes + i * 8, 8); return v; }
    void setF64At(int i, f64 v) { std::memcpy(bytes + i * 8, &v, 8); }
};

struct CpuState {
    std::array<u64, 16> gpr{};
    u64 rip = 0;
    u64 rflags = RFlags::Fixed1;
    u64 fsBase = kDefaultTlsBase;
    u64 gsBase = 0;
    std::array<XmmReg, 16> xmm{};
    std::array<XmmReg, 16> ymmHi{}; // Upper 128-bit lanes for AMD Jaguar AVX1 (YMM0..YMM15)
    std::array<f64, 8> st{};        // x87 register stack ST(0)..ST(7) for legacy CRT/middleware
    u16 fpuControl = 0x037F;
    u16 fpuStatus = 0;
    u16 fpuTag = 0xFFFF;
    u32 mxcsr = 0x1F80;
    u64 xcr0 = 0x7ULL;              // x87 + SSE + AVX1 enabled
    u64 dtvPtr = 0;                 // Per-thread TLS Dynamic Thread Vector pointer
    u64 tscOffset = 0;
    u64 instructionsExecuted = 0;
    u64 cycles = 0;
    bool halted = false;
    bool faulted = false;
    std::string faultReason;

    bool flag(u64 f) const { return (rflags & f) != 0; }
    void setFlag(u64 f, bool val) {
        if (val) rflags |= f;
        else rflags &= ~f;
    }

    void reset() {
        gpr.fill(0);
        rip = 0;
        rflags = RFlags::Fixed1;
        fsBase = kDefaultTlsBase;
        gsBase = 0;
        for (auto& x : xmm) x = XmmReg{};
        for (auto& y : ymmHi) y = XmmReg{};
        st.fill(0.0);
        fpuControl = 0x037F;
        fpuStatus = 0;
        fpuTag = 0xFFFF;
        mxcsr = 0x1F80;
        xcr0 = 0x7ULL;
        dtvPtr = 0;
        tscOffset = 0;
        instructionsExecuted = 0;
        cycles = 0;
        halted = false;
        faulted = false;
        faultReason.clear();
    }
};

const char* gprName64(int idx);

} // namespace gunther
