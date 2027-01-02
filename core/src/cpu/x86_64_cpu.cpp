#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/common/endian.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/jit/x86_lifter.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace gunther {

const char* gprName64(int idx) {
    static constexpr const char* kNames[16] = {
        "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
        "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"
    };
    return (idx >= 0 && idx < 16) ? kNames[idx] : "???";
}

namespace {

inline u64 sizeMask(int size) {
    switch (size) {
        case 1: return 0xFFULL;
        case 2: return 0xFFFFULL;
        case 4: return 0xFFFFFFFFULL;
        default: return 0xFFFFFFFFFFFFFFFFULL;
    }
}

inline u64 signBit(int size) {
    return 1ULL << (size * 8 - 1);
}

inline i64 signExtend(u64 val, int fromSize) {
    switch (fromSize) {
        case 1: return static_cast<i8>(val & 0xFFu);
        case 2: return static_cast<i16>(val & 0xFFFFu);
        case 4: return static_cast<i32>(val & 0xFFFFFFFFu);
        default: return static_cast<i64>(val);
    }
}

inline u64 readImm(const u8* code, std::size_t avail, std::size_t& pos, int size, bool& ok) {
    if (pos + static_cast<std::size_t>(size) > avail) {
        ok = false;
        return 0;
    }
    u64 v = 0;
    switch (size) {
        case 1: v = code[pos]; break;
        case 2: v = readLE16(code + pos); break;
        case 4: v = readLE32(code + pos); break;
        case 8: v = readLE64(code + pos); break;
        default: ok = false; return 0;
    }
    pos += static_cast<std::size_t>(size);
    ok = true;
    return v;
}

#if defined(__GNUC__) || defined(__clang__)
#define GUNTHER_ALWAYS_INLINE __attribute__((always_inline)) inline
#define GUNTHER_NOINLINE __attribute__((noinline))
#define GUNTHER_COLD __attribute__((cold, noinline))
#else
#define GUNTHER_ALWAYS_INLINE inline
#define GUNTHER_NOINLINE
#define GUNTHER_COLD
#endif

GUNTHER_NOINLINE u64 readMemSlow(const MemoryManager& mem, u64 ea, int size, bool& ok) {
    u64 val = 0;
    ok = mem.fastReadBytes(ea, &val, static_cast<std::size_t>(size));
    return val & sizeMask(size);
}

GUNTHER_NOINLINE bool writeMemSlow(MemoryManager& mem, u64 ea, int size, u64 val) {
    return mem.fastWriteBytes(ea, &val, static_cast<std::size_t>(size));
}

inline f32 flushSubnormalF32(f32 x) {
    u32 bits = std::bit_cast<u32>(x);
    if ((bits & 0x7F800000u) == 0u && (bits & 0x007FFFFFu) != 0u) [[unlikely]] {
        return std::bit_cast<f32>(bits & 0x80000000u);
    }
    return x;
}

inline f64 flushSubnormalF64(f64 x) {
    u64 bits = std::bit_cast<u64>(x);
    if ((bits & 0x7FF0000000000000ULL) == 0ULL && (bits & 0x000FFFFFFFFFFFFFULL) != 0ULL) [[unlikely]] {
        return std::bit_cast<f64>(bits & 0x8000000000000000ULL);
    }
    return x;
}

inline f64 roundWithMode(f64 v, u32 mode) {
    switch (mode & 3u) {
        case 0: { // IEEE round-to-nearest ties-to-even (independent of host fegetround())
            if (!std::isfinite(v)) [[unlikely]] return v;
            f64 fl = std::floor(v);
            f64 diff = v - fl;
            if (diff > 0.5) {
                f64 r = fl + 1.0;
                return (r == 0.0) ? std::copysign(0.0, v) : r;
            }
            if (diff < 0.5) return fl;
            f64 even = (std::fmod(fl, 2.0) == 0.0) ? fl : (fl + 1.0);
            return (even == 0.0) ? std::copysign(0.0, v) : even;
        }
        case 1: return std::floor(v);
        case 2: return std::ceil(v);
        default: return std::trunc(v);
    }
}

} // namespace

X86_64Cpu::X86_64Cpu(MemoryManager& mem) : mem_(mem) {}

void X86_64Cpu::setJitEnabled(bool enabled) {
    jitEnabled_ = enabled;
    if (enabled && !jitBackend_) {
        ensureJitInitialized();
    }
    if (!enabled && jitBackend_) {
        jitBackend_->flushAll();
        blockHeat_.clear();
    }
}

void X86_64Cpu::ensureJitInitialized() {
    if (!jitEnabled_ || jitBackend_) return;
    jitBackend_ = std::make_unique<jit::AArch64JitBackend>(mem_);
#if defined(__aarch64__)
    jitBackend_->init(jit::AArch64JitBackend::kDefaultArenaBytes, mem_.arenaActive());
#else
    jitBackend_->init(1024 * 1024, false);
#endif
}

void X86_64Cpu::reset() {
    state_.reset();
    mix_ = CpuMixStats{};
    invalidateDecodeCache();
}

void X86_64Cpu::ensureDecodeCache() {
    if (!decodeCache_) {
        decodeCache_ = std::make_unique<std::array<DecodedInst, kDecodeCacheSize>>();
    }
}

void X86_64Cpu::invalidateDecodeCache() {
    lastCodePage_ = ~0ULL;
    cacheHits_ = 0;
    cacheMisses_ = 0;
    fusedHits_ = 0;
    jitBlockHits_ = 0;
    blockHeat_.clear();
    if (jitBackend_) jitBackend_->flushAll();
    if (decodeCache_) {
        for (auto& e : *decodeCache_) {
            e.rip = ~0ULL;
            e.kind = FastOp::None;
            e.nextHint = nullptr;
        }
    }
}

void X86_64Cpu::setHleDispatcher(HleDispatchFn fn) {
    hleDispatcher_ = std::move(fn);
}

void X86_64Cpu::setSyscallDispatcher(SyscallDispatchFn fn) {
    syscallDispatcher_ = std::move(fn);
}

void X86_64Cpu::addBreakpoint(VAddr addr) {
    breakpoints_.insert(addr);
    hasBreakpoints_ = true;
}

void X86_64Cpu::removeBreakpoint(VAddr addr) {
    breakpoints_.erase(addr);
    hasBreakpoints_ = !breakpoints_.empty();
}

void X86_64Cpu::clearBreakpoints() {
    breakpoints_.clear();
    hasBreakpoints_ = false;
}

bool X86_64Cpu::hasBreakpoint(VAddr addr) const {
    return hasBreakpoints_ && breakpoints_.find(addr) != breakpoints_.end();
}

void X86_64Cpu::fault(const std::string& msg) {
    state_.faulted = true;
    state_.faultReason = msg;
    mix_.guardedFaults++;
    LOG_ERROR("cpu", "CPU fault at RIP=%s: %s", toHex(state_.rip).c_str(), msg.c_str());
}

GUNTHER_COLD void X86_64Cpu::fault(const char* msg) {
    fault(std::string(msg ? msg : "CPU fault"));
}

GUNTHER_ALWAYS_INLINE u64 X86_64Cpu::readReg(int reg, int size, bool highByte) const {
    int idx = reg & 15;
    if (size == 1 && highByte && idx >= 4 && idx <= 7) {
        return (state_.gpr[idx - 4] >> 8) & 0xFFULL;
    }
    return state_.gpr[idx] & sizeMask(size);
}

GUNTHER_ALWAYS_INLINE void X86_64Cpu::writeReg(int reg, int size, u64 val, bool highByte) {
    int idx = reg & 15;
    if (size == 8) {
        state_.gpr[idx] = val;
    } else if (size == 4) {
        // x86-64: 32-bit write zero-extends upper 32 bits!
        state_.gpr[idx] = val & 0xFFFFFFFFULL;
    } else if (size == 2) {
        state_.gpr[idx] = (state_.gpr[idx] & ~0xFFFFULL) | (val & 0xFFFFULL);
    } else if (size == 1) {
        if (highByte && idx >= 4 && idx <= 7) {
            int base = idx - 4;
            state_.gpr[base] = (state_.gpr[base] & ~0xFF00ULL) | ((val & 0xFFULL) << 8);
        } else {
            state_.gpr[idx] = (state_.gpr[idx] & ~0xFFULL) | (val & 0xFFULL);
        }
    }
}

GUNTHER_ALWAYS_INLINE u64 X86_64Cpu::readRm(int mod, int rm, u64 ea, int size, bool& ok, bool highByte) const {
    if (mod == 3) {
        ok = true;
        return readReg(rm, size, highByte);
    }
    return readMemSlow(mem_, ea, size, ok);
}

GUNTHER_ALWAYS_INLINE bool X86_64Cpu::writeRm(int mod, int rm, u64 ea, int size, u64 val, bool highByte) {
    if (mod == 3) {
        writeReg(rm, size, val, highByte);
        return true;
    }
    return writeMemSlow(mem_, ea, size, val);
}

inline bool X86_64Cpu::push64(u64 val) {
    state_.gpr[RSP] -= 8;
    return mem_.fastWriteBytes(state_.gpr[RSP], &val, 8);
}

inline bool X86_64Cpu::pop64(u64& out) {
    if (!mem_.fastReadBytes(state_.gpr[RSP], &out, 8)) return false;
    state_.gpr[RSP] += 8;
    return true;
}

GUNTHER_ALWAYS_INLINE bool X86_64Cpu::evalCondition(u8 cc) const {
    bool cf = state_.flag(RFlags::CF);
    bool pf = state_.flag(RFlags::PF);
    bool zf = state_.flag(RFlags::ZF);
    bool sf = state_.flag(RFlags::SF);
    bool of = state_.flag(RFlags::OF);
    switch (cc & 0xF) {
        case 0x0: return of;
        case 0x1: return !of;
        case 0x2: return cf;
        case 0x3: return !cf;
        case 0x4: return zf;
        case 0x5: return !zf;
        case 0x6: return cf || zf;
        case 0x7: return !cf && !zf;
        case 0x8: return sf;
        case 0x9: return !sf;
        case 0xA: return pf;
        case 0xB: return !pf;
        case 0xC: return sf != of;
        case 0xD: return sf == of;
        case 0xE: return zf || (sf != of);
        case 0xF: return !zf && (sf == of);
    }
    return false;
}

static constexpr bool kEvenParity[256] = {
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1
};

GUNTHER_ALWAYS_INLINE void X86_64Cpu::updateFlagsParity(u8 lowByte) {
    state_.setFlag(RFlags::PF, kEvenParity[lowByte]);
}

void X86_64Cpu::updateFlagsLogic(u64 result, int size) {
    u64 m = result & sizeMask(size);
    state_.setFlag(RFlags::CF, false);
    state_.setFlag(RFlags::OF, false);
    state_.setFlag(RFlags::AF, false);
    state_.setFlag(RFlags::ZF, m == 0);
    state_.setFlag(RFlags::SF, (m & signBit(size)) != 0);
    updateFlagsParity(static_cast<u8>(m));
}

void X86_64Cpu::updateFlagsAdd(u64 a, u64 b, u64 carryIn, u64 res, int size) {
    u64 mask = sizeMask(size);
    u64 sb = signBit(size);
    u64 ua = a & mask, ub = b & mask, ur = res & mask;
    bool cf = carryIn ? (ur <= ua) : (ur < ua);
    if (carryIn && ub == 0 && ua == 0) cf = false;
    bool of = (((~(ua ^ ub)) & (ua ^ ur)) & sb) != 0;
    state_.setFlag(RFlags::CF, cf);
    state_.setFlag(RFlags::OF, of);
    state_.setFlag(RFlags::AF, ((ua ^ ub ^ ur) & 0x10) != 0);
    state_.setFlag(RFlags::ZF, ur == 0);
    state_.setFlag(RFlags::SF, (ur & sb) != 0);
    updateFlagsParity(static_cast<u8>(ur));
}

void X86_64Cpu::updateFlagsSub(u64 a, u64 b, u64 borrowIn, u64 res, int size) {
    u64 mask = sizeMask(size);
    u64 sb = signBit(size);
    u64 ua = a & mask, ub = b & mask, ur = res & mask;
    bool cf = borrowIn ? (ua <= ub) : (ua < ub);
    bool of = (((ua ^ ub) & (ua ^ ur)) & sb) != 0;
    state_.setFlag(RFlags::CF, cf);
    state_.setFlag(RFlags::OF, of);
    state_.setFlag(RFlags::AF, ((ua ^ ub ^ ur) & 0x10) != 0);
    state_.setFlag(RFlags::ZF, ur == 0);
    state_.setFlag(RFlags::SF, (ur & sb) != 0);
    updateFlagsParity(static_cast<u8>(ur));
}

bool X86_64Cpu::decodeModRM(const u8* code, std::size_t avail, std::size_t& pos,
                            bool rexB, bool rexX, bool addr32, u8 segOverride,
                            ModRM& out, VAddr ripStart, std::size_t immSize) const {
    if (pos >= avail) return false;
    u8 modrm = code[pos++];
    out.mod = (modrm >> 6) & 3;
    out.reg = (modrm >> 3) & 7;
    out.rm = modrm & 7;
    if (out.mod == 3) {
        out.hasEa = false;
        out.ea = 0;
        return true;
    }

    out.hasEa = true;
    u64 base = 0;
    bool hasBase = true;
    u64 index = 0;
    bool ripRel = false;
    i64 disp = 0;

    if (out.rm == 4) {
        // SIB byte
        if (pos >= avail) return false;
        u8 sib = code[pos++];
        u8 scale = (sib >> 6) & 3;
        int idxReg = ((sib >> 3) & 7) | (rexX ? 8 : 0);
        int baseReg = (sib & 7) | (rexB ? 8 : 0);
        if (idxReg != 4) {
            index = state_.gpr[idxReg] << scale;
            if (addr32) index &= 0xFFFFFFFFULL;
        }
        if ((sib & 7) == 5 && out.mod == 0) {
            hasBase = false;
        } else {
            base = state_.gpr[baseReg];
            if (addr32) base &= 0xFFFFFFFFULL;
        }
    } else if (out.rm == 5 && out.mod == 0) {
        ripRel = true;
        hasBase = false;
    } else {
        int baseReg = out.rm | (rexB ? 8 : 0);
        base = state_.gpr[baseReg];
        if (addr32) base &= 0xFFFFFFFFULL;
    }

    if (out.mod == 1) {
        if (pos >= avail) return false;
        disp = static_cast<i8>(code[pos++]);
    } else if (out.mod == 2 || (out.mod == 0 && !hasBase)) {
        if (pos + 4 > avail) return false;
        disp = static_cast<i32>(readLE32(code + pos));
        pos += 4;
    }

    u64 ea = 0;
    if (ripRel) {
        VAddr nextRip = ripStart + pos + immSize;
        ea = static_cast<u64>(static_cast<i64>(nextRip) + disp);
        out.ripRelative = true;
        out.ripDisp = disp;
    } else {
        ea = base + index + static_cast<u64>(disp);
        if (addr32) ea &= 0xFFFFFFFFULL;
    }

    if (segOverride == 0x64) ea += state_.fsBase;
    else if (segOverride == 0x65) ea += state_.gsBase;
    out.ea = ea;
    return true;
}

bool X86_64Cpu::execAlu(u8 op, u64 dst, u64 src, int size, u64& out, bool& writeBack) {
    u64 mask = sizeMask(size);
    dst &= mask;
    src &= mask;
    writeBack = true;
    switch (op & 7) {
        case 0: // ADD
            out = (dst + src) & mask;
            updateFlagsAdd(dst, src, 0, out, size);
            return true;
        case 1: // OR
            out = dst | src;
            updateFlagsLogic(out, size);
            return true;
        case 2: { // ADC
            u64 c = state_.flag(RFlags::CF) ? 1 : 0;
            out = (dst + src + c) & mask;
            updateFlagsAdd(dst, src, c, out, size);
            return true;
        }
        case 3: { // SBB
            u64 c = state_.flag(RFlags::CF) ? 1 : 0;
            out = (dst - src - c) & mask;
            updateFlagsSub(dst, src, c, out, size);
            return true;
        }
        case 4: // AND
            out = dst & src;
            updateFlagsLogic(out, size);
            return true;
        case 5: // SUB
            out = (dst - src) & mask;
            updateFlagsSub(dst, src, 0, out, size);
            return true;
        case 6: // XOR
            out = dst ^ src;
            updateFlagsLogic(out, size);
            return true;
        case 7: // CMP
            out = (dst - src) & mask;
            updateFlagsSub(dst, src, 0, out, size);
            writeBack = false;
            return true;
    }
    return false;
}

StepOutcome X86_64Cpu::execTwoByte(const u8* code, std::size_t avail, std::size_t& pos,
                                   bool rex, bool rexR, bool rexX, bool rexB, bool rexW,
                                   bool op66, bool repF3, bool repF2, bool addr32,
                                   u8 segOverride, VAddr ripStart) {
    (void)rex;
    if (pos >= avail) { fault("Truncated 0F opcode"); return StepOutcome::Fault; }
    u8 op2 = code[pos++];
    int opSize = rexW ? 8 : (op66 ? 2 : 4);

    // SYSCALL (0F 05)
    if (op2 == 0x05) {
        mix_.syscalls++;
        state_.rip = ripStart + pos;
        if (syscallDispatcher_) {
            if (!syscallDispatcher_(state_.gpr[RAX], state_)) {
                fault("Unhandled syscall " + std::to_string(state_.gpr[RAX]));
                return StepOutcome::Fault;
            }
            return StepOutcome::Syscall;
        }
        fault("Syscall with no dispatcher");
        return StepOutcome::Fault;
    }

    // UD2 (0F 0B)
    if (op2 == 0x0B) {
        fault("UD2 undefined instruction");
        return StepOutcome::Fault;
    }

    // PREFETCH* (0F 18) & Multi-byte NOP (0F 1F /r)
    if (op2 == 0x1F || op2 == 0x18) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad NOP/PREFETCH ModRM"); return StepOutcome::Fault;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Group 15 (0F AE): LFENCE, MFENCE, SFENCE, LDMXCSR, STMXCSR, CLFLUSH
    if (op2 == 0xAE) {
        if (pos >= avail) { fault("Truncated 0F AE"); return StepOutcome::Fault; }
        u8 nextB = code[pos];
        if (nextB >= 0xE8) {
            ++pos; // LFENCE/MFENCE/SFENCE are serializing NOPs in our interpreter
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad 0F AE ModRM"); return StepOutcome::Fault;
        }
        if (m.reg == 2 && m.mod != 3) {
            if (!mem_.fastReadBytes(m.ea, &state_.mxcsr, 4)) { fault("LDMXCSR read fault"); return StepOutcome::Fault; }
            state_.mxcsr &= 0xFFFFu;
        } else if (m.reg == 3 && m.mod != 3) {
            if (!mem_.fastWriteBytes(m.ea, &state_.mxcsr, 4)) { fault("STMXCSR write fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // RDTSC (0F 31)
    if (op2 == 0x31) {
        u64 t = state_.cycles * 16 + state_.instructionsExecuted + state_.tscOffset;
        state_.gpr[RAX] = t & 0xFFFFFFFFULL;
        state_.gpr[RDX] = (t >> 32) & 0xFFFFFFFFULL;
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Group 0F 01: XGETBV (0F 01 D0), RDTSCP (0F 01 F9)
    if (op2 == 0x01) {
        if (pos >= avail) { fault("Truncated 0F 01"); return StepOutcome::Fault; }
        u8 sub = code[pos++];
        if (sub == 0xD0) { // XGETBV
            state_.gpr[RAX] = state_.xcr0 & 0xFFFFFFFFULL;
            state_.gpr[RDX] = (state_.xcr0 >> 32) & 0xFFFFFFFFULL;
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (sub == 0xF9) { // RDTSCP
            u64 t = state_.cycles * 16 + state_.instructionsExecuted + state_.tscOffset;
            state_.gpr[RAX] = t & 0xFFFFFFFFULL;
            state_.gpr[RDX] = (t >> 32) & 0xFFFFFFFFULL;
            state_.gpr[RCX] = 0; // IA32_TSC_AUX (core 0)
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // VZEROUPPER / VZEROALL / EMMS (0F 77)
    if (op2 == 0x77) {
        for (auto& y : state_.ymmHi) y = XmmReg{};
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // CPUID (0F A2) — AMD Jaguar (PS4 btver2) feature profile
    if (op2 == 0xA2) {
        u32 leaf = static_cast<u32>(state_.gpr[RAX]);
        u32 subleaf = static_cast<u32>(state_.gpr[RCX]);
        if (leaf == 0) {
            state_.gpr[RAX] = 0xD;
            state_.gpr[RBX] = 0x68747541u; // "Auth"
            state_.gpr[RDX] = 0x69746E65u; // "enti"
            state_.gpr[RCX] = 0x444D4163u; // "cAMD" (PS4 Jaguar!)
        } else if (leaf == 1) {
            state_.gpr[RAX] = 0x00730F01u; // AMD Jaguar family
            state_.gpr[RBX] = (6u << 16);  // 6 logical cores exposed to games
            state_.gpr[RCX] = (1u << 0)  | // SSE3
                              (1u << 9)  | // SSSE3
                              (1u << 19) | // SSE4.1
                              (1u << 20) | // SSE4.2
                              (1u << 22) | // MOVBE
                              (1u << 23) | // POPCNT
                              (1u << 26) | // XSAVE
                              (1u << 27) | // OSXSAVE
                              (1u << 28);  // AVX1
            state_.gpr[RDX] = (1u << 25) | (1u << 26) | (1u << 24); // SSE/SSE2/FXSR
        } else if (leaf == 7 && subleaf == 0) {
            state_.gpr[RAX] = 0;
            state_.gpr[RBX] = (1u << 3); // BMI1
            state_.gpr[RCX] = 0;
            state_.gpr[RDX] = 0;
        } else if (leaf == 0xD && subleaf == 0) {
            state_.gpr[RAX] = 0x7;   // x87 + SSE + AVX supported in XCR0
            state_.gpr[RBX] = 832;   // XSAVE area size
            state_.gpr[RCX] = 832;
            state_.gpr[RDX] = 0;
        } else if (leaf == 0x80000000u) {
            state_.gpr[RAX] = 0x80000001u;
            state_.gpr[RBX] = state_.gpr[RCX] = state_.gpr[RDX] = 0;
        } else if (leaf == 0x80000001u) {
            state_.gpr[RAX] = 0x00730F01u;
            state_.gpr[RBX] = 0;
            state_.gpr[RCX] = (1u << 5); // LZCNT (ABM)
            state_.gpr[RDX] = (1u << 29); // LM (x86-64)
        } else {
            state_.gpr[RAX] = state_.gpr[RBX] = state_.gpr[RCX] = state_.gpr[RDX] = 0;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Jcc rel32 (0F 80..8F)
    if (op2 >= 0x80 && op2 <= 0x8F) {
        mix_.branchOps++;
        bool ok = false;
        i32 disp = static_cast<i32>(readImm(code, avail, pos, 4, ok));
        if (!ok) { fault("Truncated Jcc rel32"); return StepOutcome::Fault; }
        VAddr next = ripStart + pos;
        state_.rip = evalCondition(op2 & 0xF) ? static_cast<VAddr>(static_cast<i64>(next) + disp) : next;
        return StepOutcome::Ok;
    }

    // SETcc r/m8 (0F 90..9F)
    if (op2 >= 0x90 && op2 <= 0x9F) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad SETcc ModRM"); return StepOutcome::Fault;
        }
        if (!writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, 1, evalCondition(op2 & 0xF) ? 1 : 0, !rex)) {
            fault("SETcc write fault"); return StepOutcome::Fault;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // CMOVcc r, r/m (0F 40..4F)
    if (op2 >= 0x40 && op2 <= 0x4F) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad CMOVcc ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, ok);
        if (!ok) { fault("CMOVcc read fault"); return StepOutcome::Fault; }
        int dstIdx = m.reg | (rexR ? 8 : 0);
        if (evalCondition(op2 & 0xF)) {
            writeReg(dstIdx, opSize, src);
        } else if (opSize == 4) {
            // Intel SDM Vol. 2A: 32-bit CMOVcc zero-extends dst even when condition is false.
            state_.gpr[dstIdx] &= 0xFFFFFFFFULL;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // IMUL r, r/m (0F AF)
    if (op2 == 0xAF) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad IMUL ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, ok);
        if (!ok) { fault("IMUL read fault"); return StepOutcome::Fault; }
        int dstReg = m.reg | (rexR ? 8 : 0);
        u64 a = readReg(dstReg, opSize);
        u64 truncated = 0;
        bool overflow = false;
        if (opSize == 8) {
            i64 prod = 0;
            overflow = __builtin_mul_overflow(static_cast<i64>(a), static_cast<i64>(src), &prod);
            truncated = static_cast<u64>(prod);
        } else if (opSize == 4) {
            i64 prod = static_cast<i64>(static_cast<i32>(a)) * static_cast<i64>(static_cast<i32>(src));
            truncated = static_cast<u32>(prod);
            overflow = (static_cast<i64>(static_cast<i32>(truncated)) != prod);
        } else {
            i32 prod = static_cast<i32>(static_cast<i16>(a)) * static_cast<i32>(static_cast<i16>(src));
            truncated = static_cast<u16>(prod);
            overflow = (static_cast<i32>(static_cast<i16>(truncated)) != prod);
        }
        writeReg(dstReg, opSize, truncated);
        state_.setFlag(RFlags::CF, overflow);
        state_.setFlag(RFlags::OF, overflow);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVZX r, r/m8 (0F B6) and r/m16 (0F B7)
    if (op2 == 0xB6 || op2 == 0xB7) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVZX ModRM"); return StepOutcome::Fault;
        }
        int srcSz = (op2 == 0xB6) ? 1 : 2;
        bool hiByte = (!rex && srcSz == 1);
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, srcSz, ok, hiByte);
        if (!ok) { fault("MOVZX read fault"); return StepOutcome::Fault; }
        writeReg(m.reg | (rexR ? 8 : 0), opSize, src);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVSX r, r/m8 (0F BE) and r/m16 (0F BF)
    if (op2 == 0xBE || op2 == 0xBF) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVSX ModRM"); return StepOutcome::Fault;
        }
        int srcSz = (op2 == 0xBE) ? 1 : 2;
        bool hiByte = (!rex && srcSz == 1);
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, srcSz, ok, hiByte);
        if (!ok) { fault("MOVSX read fault"); return StepOutcome::Fault; }
        writeReg(m.reg | (rexR ? 8 : 0), opSize, static_cast<u64>(signExtend(src, srcSz)));
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // BSWAP r (0F C8..CF)
    if (op2 >= 0xC8 && op2 <= 0xCF) {
        int reg = (op2 - 0xC8) | (rexB ? 8 : 0);
        if (rexW) {
            u64 v = state_.gpr[reg];
            state_.gpr[reg] =
                ((v & 0x00000000000000FFULL) << 56) | ((v & 0x000000000000FF00ULL) << 40) |
                ((v & 0x0000000000FF0000ULL) << 24) | ((v & 0x00000000FF000000ULL) << 8)  |
                ((v & 0x000000FF00000000ULL) >> 8)  | ((v & 0x0000FF0000000000ULL) >> 24) |
                ((v & 0x00FF000000000000ULL) >> 40) | ((v & 0xFF00000000000000ULL) >> 56);
        } else {
            u32 v = static_cast<u32>(state_.gpr[reg]);
            state_.gpr[reg] = ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) | ((v & 0xFF0000u) >> 8) | ((v >> 24) & 0xFFu);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // BSF / BSR / TZCNT / LZCNT (0F BC / BD) & POPCNT (F3 0F B8)
    if (op2 == 0xBC || op2 == 0xBD || (repF3 && op2 == 0xB8)) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad bitscan ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, ok);
        if (!ok) { fault("Bitscan read fault"); return StepOutcome::Fault; }
        int dstReg = m.reg | (rexR ? 8 : 0);
        if (op2 == 0xB8) {
            u64 cnt = static_cast<u64>(std::popcount(src & sizeMask(opSize)));
            writeReg(dstReg, opSize, cnt);
            state_.setFlag(RFlags::ZF, (src & sizeMask(opSize)) == 0);
            state_.setFlag(RFlags::CF, false);
            state_.setFlag(RFlags::OF, false);
            state_.setFlag(RFlags::SF, false);
            state_.setFlag(RFlags::AF, false);
            state_.setFlag(RFlags::PF, false);
        } else if (repF3 && (op2 == 0xBC || op2 == 0xBD)) {
            u64 bits = static_cast<u64>(opSize * 8);
            u64 masked = src & sizeMask(opSize);
            if (masked == 0) {
                writeReg(dstReg, opSize, bits);
                state_.setFlag(RFlags::CF, true);
                state_.setFlag(RFlags::ZF, false);
            } else {
                u64 idx = 0;
                if (op2 == 0xBC) {
                    idx = static_cast<u64>(std::countr_zero(masked));
                } else {
                    idx = static_cast<u64>(std::countl_zero(masked) - (64 - static_cast<int>(bits)));
                }
                writeReg(dstReg, opSize, idx);
                state_.setFlag(RFlags::CF, false);
                state_.setFlag(RFlags::ZF, idx == 0);
            }
        } else if ((src & sizeMask(opSize)) == 0) {
            state_.setFlag(RFlags::ZF, true);
        } else {
            u64 masked = src & sizeMask(opSize);
            state_.setFlag(RFlags::ZF, false);
            u64 idx = (op2 == 0xBC)
                          ? static_cast<u64>(std::countr_zero(masked))
                          : static_cast<u64>(63 - std::countl_zero(masked));
            writeReg(dstReg, opSize, idx);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // BT/BTS/BTR/BTC r/m, r (0F A3 / AB / B3 / BB)
    if (op2 == 0xA3 || op2 == 0xAB || op2 == 0xB3 || op2 == 0xBB) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad BT reg ModRM"); return StepOutcome::Fault;
        }
        int rmIdx = m.rm | (rexB ? 8 : 0);
        int rIdx = m.reg | (rexR ? 8 : 0);
        if (m.mod == 3) {
            u64 bit = readReg(rIdx, opSize) & static_cast<u64>(opSize * 8 - 1);
            bool ok = false;
            u64 v = readRm(m.mod, rmIdx, m.ea, opSize, ok);
            if (!ok) { fault("BT reg read fault"); return StepOutcome::Fault; }
            u64 mask = 1ULL << bit;
            state_.setFlag(RFlags::CF, (v & mask) != 0);
            if (op2 == 0xAB) writeReg(rmIdx, opSize, v | mask);
            else if (op2 == 0xB3) writeReg(rmIdx, opSize, v & ~mask);
            else if (op2 == 0xBB) writeReg(rmIdx, opSize, v ^ mask);
        } else {
            // Architectural x86-64 memory operand uses a signed bit offset across memory (UB-safe for INT64_MIN)
            i64 bitOffset = signExtend(readReg(rIdx, opSize), opSize);
            i64 byteOffset = 0;
            u8 bitInByte = 0;
            if (bitOffset >= 0) {
                byteOffset = bitOffset >> 3;
                bitInByte = static_cast<u8>(bitOffset & 7);
            } else {
                u64 mag = static_cast<u64>(-(bitOffset + 1));
                byteOffset = -static_cast<i64>((mag >> 3) + 1);
                bitInByte = static_cast<u8>(7u - (mag & 7u));
            }
            VAddr bitAddr = static_cast<VAddr>(static_cast<i64>(m.ea) + byteOffset);
            u8 bv = 0;
            if (!mem_.fastReadBytes(bitAddr, &bv, 1)) { fault("BT mem read fault"); return StepOutcome::Fault; }
            u8 mask = static_cast<u8>(1u << bitInByte);
            state_.setFlag(RFlags::CF, (bv & mask) != 0);
            if (op2 == 0xAB) bv |= mask;
            else if (op2 == 0xB3) bv &= static_cast<u8>(~mask);
            else if (op2 == 0xBB) bv ^= mask;
            if (op2 != 0xA3 && !mem_.fastWriteBytes(bitAddr, &bv, 1)) {
                fault("BT mem write fault"); return StepOutcome::Fault;
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // SHLD (0F A4 imm8 / A5 cl) & SHRD (0F AC imm8 / AD cl)
    if (op2 == 0xA4 || op2 == 0xA5 || op2 == 0xAC || op2 == 0xAD) {
        bool hasImm = (op2 == 0xA4 || op2 == 0xAC);
        bool isLeft = (op2 == 0xA4 || op2 == 0xA5);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, hasImm ? 1 : 0)) {
            fault("Bad SHLD/SHRD ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 cnt = hasImm ? readImm(code, avail, pos, 1, ok) : (state_.gpr[RCX] & 0xFFu);
        if (hasImm && !ok) { fault("Truncated SHLD/SHRD imm8"); return StepOutcome::Fault; }
        int bits = opSize * 8;
        cnt &= (opSize == 8 ? 63u : 31u);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        int rIdx = m.reg | (rexR ? 8 : 0);
        u64 dst = readRm(m.mod, rmIdx, m.ea, opSize, ok);
        if (!ok) { fault("SHLD/SHRD read fault"); return StepOutcome::Fault; }
        u64 src = readReg(rIdx, opSize);
        if (cnt > 0 && static_cast<int>(cnt) < bits) {
            u64 mask = sizeMask(opSize);
            u64 res = 0;
            if (isLeft) {
                state_.setFlag(RFlags::CF, ((dst >> (bits - cnt)) & 1) != 0);
                res = ((dst << cnt) | (src >> (bits - cnt))) & mask;
            } else {
                state_.setFlag(RFlags::CF, ((dst >> (cnt - 1)) & 1) != 0);
                res = ((dst >> cnt) | (src << (bits - cnt))) & mask;
            }
            bool cfSaved = state_.flag(RFlags::CF);
            updateFlagsLogic(res, opSize);
            state_.setFlag(RFlags::CF, cfSaved);
            if (!writeRm(m.mod, rmIdx, m.ea, opSize, res)) { fault("SHLD/SHRD write fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // CMPXCHG r/m, r (0F B0 / B1)
    if (op2 == 0xB0 || op2 == 0xB1) {
        int sz = (op2 == 0xB1) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad CMPXCHG ModRM"); return StepOutcome::Fault;
        }
        int rmIdx = m.rm | (rexB ? 8 : 0);
        int rIdx = m.reg | (rexR ? 8 : 0);
        bool ok = false;
        u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
        if (!ok) { fault("CMPXCHG read fault"); return StepOutcome::Fault; }
        u64 acc = readReg(RAX, sz);
        u64 diff = (acc - dst) & sizeMask(sz);
        updateFlagsSub(acc, dst, 0, diff, sz);
        if (acc == dst) {
            state_.setFlag(RFlags::ZF, true);
            if (!writeRm(m.mod, rmIdx, m.ea, sz, readReg(rIdx, sz, hiByte), hiByte)) { fault("CMPXCHG write fault"); return StepOutcome::Fault; }
        } else {
            state_.setFlag(RFlags::ZF, false);
            writeReg(RAX, sz, dst);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // XADD r/m, r (0F C0 / C1)
    if (op2 == 0xC0 || op2 == 0xC1) {
        int sz = (op2 == 0xC1) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad XADD ModRM"); return StepOutcome::Fault;
        }
        int rmIdx = m.rm | (rexB ? 8 : 0);
        int rIdx = m.reg | (rexR ? 8 : 0);
        bool ok = false;
        u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
        if (!ok) { fault("XADD read fault"); return StepOutcome::Fault; }
        u64 src = readReg(rIdx, sz, hiByte);
        u64 sum = (dst + src) & sizeMask(sz);
        updateFlagsAdd(dst, src, 0, sum, sz);
        writeReg(rIdx, sz, dst, hiByte);
        if (!writeRm(m.mod, rmIdx, m.ea, sz, sum, hiByte)) { fault("XADD write fault"); return StepOutcome::Fault; }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVNTI m, r (0F C3)
    if (op2 == 0xC3) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVNTI ModRM"); return StepOutcome::Fault;
        }
        int sz = rexW ? 8 : 4;
        if (!writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, sz, readReg(m.reg | (rexR ? 8 : 0), sz))) {
            fault("MOVNTI write fault"); return StepOutcome::Fault;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // BT / BTS / BTR / BTC imm8 (0F BA)
    if (op2 == 0xBA) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, 1)) {
            fault("Bad BT ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u8 bit = static_cast<u8>(readImm(code, avail, pos, 1, ok)) & static_cast<u8>(opSize * 8 - 1);
        if (!ok) { fault("Truncated BT imm8"); return StepOutcome::Fault; }
        u64 v = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, ok);
        if (!ok) { fault("BT read fault"); return StepOutcome::Fault; }
        u64 mask = 1ULL << bit;
        state_.setFlag(RFlags::CF, (v & mask) != 0);
        if (m.reg == 5) writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, v | mask);
        else if (m.reg == 6) writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, v & ~mask);
        else if (m.reg == 7) writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, v ^ mask);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Three-byte SSE4.1 escape (0F 38)
    if (op2 == 0x38) {
        if (pos >= avail) { fault("Truncated 0F 38"); return StepOutcome::Fault; }
        u8 op3 = code[pos++];
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad 0F 38 ModRM"); return StepOutcome::Fault;
        }
        int dstX = m.reg | (rexR ? 8 : 0);
        int srcX = m.rm | (rexB ? 8 : 0);
        if (op66 && op3 == 0x17) { // PTEST (66 0F 38 17)
            mix_.simdOps++;
            XmmReg s{};
            if (m.mod == 3) s = state_.xmm[srcX];
            else if (!mem_.fastReadBytes(m.ea, s.bytes, 16)) { fault("PTEST read fault"); return StepOutcome::Fault; }
            u64 andLo = state_.xmm[dstX].lo64() & s.lo64();
            u64 andHi = state_.xmm[dstX].hi64() & s.hi64();
            u64 andnLo = (~state_.xmm[dstX].lo64()) & s.lo64();
            u64 andnHi = (~state_.xmm[dstX].hi64()) & s.hi64();
            state_.setFlag(RFlags::ZF, (andLo | andHi) == 0);
            state_.setFlag(RFlags::CF, (andnLo | andnHi) == 0);
            state_.setFlag(RFlags::AF, false);
            state_.setFlag(RFlags::OF, false);
            state_.setFlag(RFlags::PF, false);
            state_.setFlag(RFlags::SF, false);
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (op66 && op3 == 0x40) { // PMULLD
            mix_.simdOps++;
            XmmReg s{};
            if (m.mod == 3) s = state_.xmm[srcX];
            else if (!mem_.read(m.ea, s)) { fault("PMULLD read fault"); return StepOutcome::Fault; }
            for (int i = 0; i < 4; ++i) {
                state_.xmm[dstX].setU32At(i, state_.xmm[dstX].u32At(i) * s.u32At(i));
            }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (op66 && (op3 == 0x39 || op3 == 0x3D)) { // PMINSD / PMAXSD
            XmmReg s{};
            if (m.mod == 3) s = state_.xmm[srcX];
            else if (!mem_.read(m.ea, s)) { fault("PMIN/MAXSD read fault"); return StepOutcome::Fault; }
            for (int i = 0; i < 4; ++i) {
                i32 a = static_cast<i32>(state_.xmm[dstX].u32At(i));
                i32 b = static_cast<i32>(s.u32At(i));
                state_.xmm[dstX].setU32At(i, static_cast<u32>(op3 == 0x39 ? std::min(a, b) : std::max(a, b)));
            }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (op3 == 0xF0 || op3 == 0xF1) {
            if (repF2) {
                // CRC32C (Castagnoli) r32/64, r/m
                int sz = (op3 == 0xF1) ? (rexW ? 8 : (op66 ? 2 : 4)) : 1;
                bool ok = false;
                u64 data = readRm(m.mod, srcX, m.ea, sz, ok);
                if (!ok) { fault("CRC32 read fault"); return StepOutcome::Fault; }
                u32 crc = static_cast<u32>(state_.gpr[dstX]);
                for (int b = 0; b < sz; ++b) {
                    crc ^= static_cast<u32>((data >> (b * 8)) & 0xFFu);
                    for (int k = 0; k < 8; ++k) {
                        crc = (crc & 1u) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
                    }
                }
                writeReg(dstX, rexW ? 8 : 4, crc);
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            } else {
                // MOVBE
                int sz = rexW ? 8 : (op66 ? 2 : 4);
                auto bswapVal = [&](u64 v) -> u64 {
                    if (sz == 2) return ((v & 0xFFu) << 8) | ((v >> 8) & 0xFFu);
                    if (sz == 4) return ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) | ((v & 0xFF0000u) >> 8) | ((v >> 24) & 0xFFu);
                    u64 out = 0;
                    for (int b = 0; b < 8; ++b) out = (out << 8) | ((v >> (b * 8)) & 0xFFULL);
                    return out;
                };
                if (op3 == 0xF0) {
                    bool ok = false;
                    u64 v = readRm(m.mod, srcX, m.ea, sz, ok);
                    if (!ok) { fault("MOVBE read fault"); return StepOutcome::Fault; }
                    writeReg(dstX, sz, bswapVal(v));
                } else {
                    if (!writeRm(m.mod, srcX, m.ea, sz, bswapVal(readReg(dstX, sz)))) { fault("MOVBE write fault"); return StepOutcome::Fault; }
                }
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            }
        }
        fault("Unsupported 0F 38 op " + toHex(op3, 2));
        return StepOutcome::Fault;
    }

    // Three-byte SSE4.1 escape (0F 3A): ROUNDPS(08), ROUNDSS(0A), ROUNDSD(0B), PEXTRD(16), PINSRD(22), DPPS(40)
    if (op2 == 0x3A) {
        mix_.simdOps++;
        if (pos >= avail) { fault("Truncated 0F 3A"); return StepOutcome::Fault; }
        u8 op3 = code[pos++];
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, 1)) {
            fault("Bad 0F 3A ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u8 imm = static_cast<u8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated 0F 3A imm8"); return StepOutcome::Fault; }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        if (op66 && (op3 == 0x08 || op3 == 0x0A || op3 == 0x0B)) {
            const u32 rmode = (imm & 4u) ? ((state_.mxcsr >> 13) & 3u) : (imm & 3u);
            if (op3 == 0x08) { // ROUNDPS
                XmmReg src{};
                if (m.mod == 3) src = state_.xmm[rmIdx];
                else if (!mem_.fastReadBytes(m.ea, src.bytes, 16)) { fault("ROUNDPS read fault"); return StepOutcome::Fault; }
                const bool daz = (state_.mxcsr & 0x0040u) != 0;
                for (int i = 0; i < 4; ++i) {
                    f32 v = src.f32At(i);
                    if (daz) [[unlikely]] v = flushSubnormalF32(v);
                    state_.xmm[rx].setF32At(i, static_cast<f32>(roundWithMode(static_cast<f64>(v), rmode)));
                }
            } else if (op3 == 0x0A) {
                f32 v = (m.mod == 3) ? state_.xmm[rmIdx].f32At(0) : 0.0f;
                if (m.mod != 3 && !mem_.fastReadBytes(m.ea, &v, 4)) { fault("ROUNDSS read fault"); return StepOutcome::Fault; }
                if (state_.mxcsr & 0x0040u) [[unlikely]] v = flushSubnormalF32(v);
                state_.xmm[rx].setF32At(0, static_cast<f32>(roundWithMode(static_cast<f64>(v), rmode)));
            } else {
                f64 v = (m.mod == 3) ? state_.xmm[rmIdx].f64At(0) : 0.0;
                if (m.mod != 3 && !mem_.fastReadBytes(m.ea, &v, 8)) { fault("ROUNDSD read fault"); return StepOutcome::Fault; }
                if (state_.mxcsr & 0x0040u) [[unlikely]] v = flushSubnormalF64(v);
                state_.xmm[rx].setF64At(0, roundWithMode(v, rmode));
            }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (op66 && op3 == 0x40) { // DPPS (SSE4.1 dot product)
            XmmReg src{};
            if (m.mod == 3) src = state_.xmm[rmIdx];
            else if (!mem_.fastReadBytes(m.ea, src.bytes, 16)) { fault("DPPS read fault"); return StepOutcome::Fault; }
            const bool daz = (state_.mxcsr & 0x0040u) != 0;
            const bool ftz = (state_.mxcsr & 0x8000u) != 0;
            f32 sum = 0.0f;
            for (int i = 0; i < 4; ++i) {
                if (imm & (1u << (4 + i))) {
                    f32 a = state_.xmm[rx].f32At(i);
                    f32 b = src.f32At(i);
                    if (daz) [[unlikely]] { a = flushSubnormalF32(a); b = flushSubnormalF32(b); }
                    f32 prod = a * b;
                    if (ftz) [[unlikely]] prod = flushSubnormalF32(prod);
                    sum += prod;
                    if (ftz) [[unlikely]] sum = flushSubnormalF32(sum);
                }
            }
            for (int i = 0; i < 4; ++i) {
                state_.xmm[rx].setF32At(i, (imm & (1u << i)) ? sum : 0.0f);
            }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (op66 && op3 == 0x16) { // PEXTRD / PEXTRQ
            int sz = rexW ? 8 : 4;
            u64 v = rexW ? (imm & 1 ? state_.xmm[rx].hi64() : state_.xmm[rx].lo64())
                         : static_cast<u64>(state_.xmm[rx].u32At(imm & 3));
            if (!writeRm(m.mod, rmIdx, m.ea, sz, v)) { fault("PEXTRD write fault"); return StepOutcome::Fault; }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (op66 && op3 == 0x22) { // PINSRD / PINSRQ
            int sz = rexW ? 8 : 4;
            u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok);
            if (!ok) { fault("PINSRD read fault"); return StepOutcome::Fault; }
            if (rexW) {
                if (imm & 1) state_.xmm[rx].setHi64(v);
                else state_.xmm[rx].setLo64(v);
            } else {
                state_.xmm[rx].setU32At(imm & 3, static_cast<u32>(v));
            }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        fault("Unsupported 0F 3A op " + toHex(op3, 2));
        return StepOutcome::Fault;
    }

    // ---- SSE / SSE2 instructions ----
    auto loadXmmRm = [&](const ModRM& m, int srcX, int bytes, XmmReg& out) -> bool {
        if (m.mod == 3) { out = state_.xmm[srcX]; return true; }
        out = XmmReg{};
        return mem_.fastReadBytes(m.ea, out.bytes, static_cast<std::size_t>(bytes));
    };

    // MOVNTPS/PD (0F 2B) & MOVNTDQ (66 0F E7)
    if (op2 == 0x2B || (op66 && op2 == 0xE7)) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVNT ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        if (m.mod != 3 && !mem_.fastWriteBytes(m.ea, state_.xmm[rx].bytes, 16)) {
            fault("MOVNT write fault"); return StepOutcome::Fault;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVMSKPS/PD (0F 50) & PMOVMSKB (66 0F D7)
    if (op2 == 0x50 || (op66 && op2 == 0xD7)) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVMSK ModRM"); return StepOutcome::Fault;
        }
        int rIdx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        u32 mask = 0;
        if (op2 == 0xD7) {
            for (int i = 0; i < 16; ++i) {
                if (state_.xmm[rmX].bytes[i] & 0x80u) mask |= (1u << i);
            }
        } else if (op66) {
            if (state_.xmm[rmX].u32At(1) & 0x80000000u) mask |= 1u;
            if (state_.xmm[rmX].u32At(3) & 0x80000000u) mask |= 2u;
        } else {
            for (int i = 0; i < 4; ++i) {
                if (state_.xmm[rmX].u32At(i) & 0x80000000u) mask |= (1u << i);
            }
        }
        writeReg(rIdx, rexW ? 8 : 4, mask);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVSS / MOVSD / MOVUPS / MOVUPD (0F 10 load, 0F 11 store)
    if (op2 == 0x10 || op2 == 0x11) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVSS/SD/UPS ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        if (op2 == 0x10) {
            if (repF3) {
                u32 v = 0;
                if (m.mod == 3) v = state_.xmm[rmX].u32At(0);
                else if (!mem_.read(m.ea, v)) { fault("MOVSS load fault"); return StepOutcome::Fault; }
                state_.xmm[rx].setU32At(0, v);
                if (m.mod != 3) {
                    state_.xmm[rx].setU32At(1, 0);
                    state_.xmm[rx].setHi64(0);
                }
            } else if (repF2) {
                u64 v = 0;
                if (m.mod == 3) v = state_.xmm[rmX].lo64();
                else if (!mem_.read(m.ea, v)) { fault("MOVSD load fault"); return StepOutcome::Fault; }
                state_.xmm[rx].setLo64(v);
                if (m.mod != 3) state_.xmm[rx].setHi64(0);
            } else {
                XmmReg v{};
                if (!loadXmmRm(m, rmX, 16, v)) { fault("MOVUPS load fault"); return StepOutcome::Fault; }
                state_.xmm[rx] = v;
            }
        } else {
            if (repF3) {
                u32 v = state_.xmm[rx].u32At(0);
                if (m.mod == 3) state_.xmm[rmX].setU32At(0, v);
                else if (!mem_.write(m.ea, v)) { fault("MOVSS store fault"); return StepOutcome::Fault; }
            } else if (repF2) {
                u64 v = state_.xmm[rx].lo64();
                if (m.mod == 3) state_.xmm[rmX].setLo64(v);
                else if (!mem_.write(m.ea, v)) { fault("MOVSD store fault"); return StepOutcome::Fault; }
            } else {
                if (m.mod == 3) state_.xmm[rmX] = state_.xmm[rx];
                else if (!mem_.write(m.ea, state_.xmm[rx])) { fault("MOVUPS store fault"); return StepOutcome::Fault; }
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVAPS / MOVAPD (0F 28 load, 0F 29 store)
    if (op2 == 0x28 || op2 == 0x29) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVAPS ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        if (op2 == 0x28) {
            XmmReg v{};
            if (!loadXmmRm(m, rmX, 16, v)) { fault("MOVAPS load fault"); return StepOutcome::Fault; }
            state_.xmm[rx] = v;
        } else {
            if (m.mod == 3) state_.xmm[rmX] = state_.xmm[rx];
            else if (!mem_.write(m.ea, state_.xmm[rx])) { fault("MOVAPS store fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVDQA / MOVDQU (0F 6F load, 0F 7F store)
    if (op2 == 0x6F || op2 == 0x7F) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVDQ ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        if (op2 == 0x6F) {
            XmmReg v{};
            if (!loadXmmRm(m, rmX, 16, v)) { fault("MOVDQ load fault"); return StepOutcome::Fault; }
            state_.xmm[rx] = v;
        } else {
            if (m.mod == 3) state_.xmm[rmX] = state_.xmm[rx];
            else if (!mem_.write(m.ea, state_.xmm[rx])) { fault("MOVDQ store fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVD / MOVQ xmm, r/m (66 0F 6E) & r/m, xmm (66 0F 7E) & MOVQ xmm, r/m64 (F3 0F 7E) & MOVQ r/m64, xmm (66 0F D6)
    if (op2 == 0x6E || op2 == 0x7E || (op66 && op2 == 0xD6)) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVD/Q ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        if (op2 == 0x6E) {
            int sz = rexW ? 8 : 4;
            bool ok = false;
            u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok);
            if (!ok) { fault("MOVD/Q read fault"); return StepOutcome::Fault; }
            state_.xmm[rx] = XmmReg{};
            state_.xmm[rx].setLo64(v);
        } else if (op2 == 0x7E && repF3) {
            u64 v = 0;
            if (m.mod == 3) v = state_.xmm[rmIdx].lo64();
            else if (!mem_.read(m.ea, v)) { fault("MOVQ read fault"); return StepOutcome::Fault; }
            state_.xmm[rx] = XmmReg{};
            state_.xmm[rx].setLo64(v);
        } else if (op2 == 0xD6) {
            u64 v = state_.xmm[rx].lo64();
            if (m.mod == 3) { state_.xmm[rmIdx] = XmmReg{}; state_.xmm[rmIdx].setLo64(v); }
            else if (!mem_.write(m.ea, v)) { fault("MOVQ write fault"); return StepOutcome::Fault; }
        } else {
            int sz = rexW ? 8 : 4;
            u64 v = rexW ? state_.xmm[rx].lo64() : state_.xmm[rx].u32At(0);
            if (!writeRm(m.mod, rmIdx, m.ea, sz, v)) { fault("MOVD/Q write fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // SSE FP arithmetic: ADD(58), MUL(59), SUB(5C), MIN(5D), DIV(5E), MAX(5F), SQRT(51), RSQRT(52), RCP(53)
    if (op2 == 0x51 || op2 == 0x52 || op2 == 0x53 || op2 == 0x58 || op2 == 0x59 ||
        op2 == 0x5C || op2 == 0x5D || op2 == 0x5E || op2 == 0x5F) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad SSE math ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        int sz = repF3 ? 4 : (repF2 ? 8 : 16);
        if (!loadXmmRm(m, rmX, sz, s)) { fault("SSE math read fault"); return StepOutcome::Fault; }
        const bool daz = (state_.mxcsr & 0x0040u) != 0;
        const bool ftz = (state_.mxcsr & 0x8000u) != 0;
        const bool isMinMax = (op2 == 0x5D || op2 == 0x5F);
        auto applyF32 = [&](f32 a, f32 b) -> f32 {
            if (daz) [[unlikely]] { a = flushSubnormalF32(a); b = flushSubnormalF32(b); }
            f32 r = a;
            switch (op2) {
                case 0x51: r = std::sqrt(b); break;
                case 0x52: r = 1.0f / std::sqrt(b); break;
                case 0x53: r = 1.0f / b; break;
                case 0x58: r = a + b; break;
                case 0x59: r = a * b; break;
                case 0x5C: r = a - b; break;
                // Exact x86 MIN/MAX semantics: return second operand (b) on NaN or equal signed zero.
                case 0x5D: r = (a < b) ? a : b; break;
                case 0x5E: r = a / b; break;
                case 0x5F: r = (a > b) ? a : b; break;
                default: break;
            }
            if (ftz && !isMinMax) [[unlikely]] r = flushSubnormalF32(r);
            return r;
        };
        auto applyF64 = [&](f64 a, f64 b) -> f64 {
            if (daz) [[unlikely]] { a = flushSubnormalF64(a); b = flushSubnormalF64(b); }
            f64 r = a;
            switch (op2) {
                case 0x51: r = std::sqrt(b); break;
                case 0x58: r = a + b; break;
                case 0x59: r = a * b; break;
                case 0x5C: r = a - b; break;
                case 0x5D: r = (a < b) ? a : b; break;
                case 0x5E: r = a / b; break;
                case 0x5F: r = (a > b) ? a : b; break;
                default: break;
            }
            if (ftz && !isMinMax) [[unlikely]] r = flushSubnormalF64(r);
            return r;
        };
        if (repF3) {
            state_.xmm[rx].setF32At(0, applyF32(state_.xmm[rx].f32At(0), s.f32At(0)));
        } else if (repF2) {
            state_.xmm[rx].setF64At(0, applyF64(state_.xmm[rx].f64At(0), s.f64At(0)));
        } else if (op66) {
            for (int i = 0; i < 2; ++i) state_.xmm[rx].setF64At(i, applyF64(state_.xmm[rx].f64At(i), s.f64At(i)));
        } else {
            for (int i = 0; i < 4; ++i) state_.xmm[rx].setF32At(i, applyF32(state_.xmm[rx].f32At(i), s.f32At(i)));
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Bitwise SSE/SSE2: ANDPS/PD/PAND(54/DB), ANDNPS/PANDN(55/DF), ORPS/PD/POR(56/EB), XORPS/PD/PXOR(57/EF)
    if (op2 == 0x54 || op2 == 0x55 || op2 == 0x56 || op2 == 0x57 ||
        op2 == 0xDB || op2 == 0xDF || op2 == 0xEB || op2 == 0xEF) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad SSE bitwise ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("SSE bitwise read fault"); return StepOutcome::Fault; }
        for (int i = 0; i < 4; ++i) {
            u32 a = state_.xmm[rx].u32At(i), b = s.u32At(i), r = 0;
            if (op2 == 0x54 || op2 == 0xDB) r = a & b;
            else if (op2 == 0x55 || op2 == 0xDF) r = (~a) & b;
            else if (op2 == 0x56 || op2 == 0xEB) r = a | b;
            else r = a ^ b;
            state_.xmm[rx].setU32At(i, r);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // UCOMISS/COMISS (0F 2E/2F) and UCOMISD/COMISD (66 0F 2E/2F)
    if (op2 == 0x2E || op2 == 0x2F) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad UCOMI ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, op66 ? 8 : 4, s)) { fault("UCOMI read fault"); return StepOutcome::Fault; }
        f64 a = op66 ? state_.xmm[rx].f64At(0) : static_cast<f64>(state_.xmm[rx].f32At(0));
        f64 b = op66 ? s.f64At(0) : static_cast<f64>(s.f32At(0));
        if (std::isnan(a) || std::isnan(b)) {
            state_.setFlag(RFlags::ZF, true); state_.setFlag(RFlags::PF, true); state_.setFlag(RFlags::CF, true);
        } else if (a > b) {
            state_.setFlag(RFlags::ZF, false); state_.setFlag(RFlags::PF, false); state_.setFlag(RFlags::CF, false);
        } else if (a < b) {
            state_.setFlag(RFlags::ZF, false); state_.setFlag(RFlags::PF, false); state_.setFlag(RFlags::CF, true);
        } else {
            state_.setFlag(RFlags::ZF, true); state_.setFlag(RFlags::PF, false); state_.setFlag(RFlags::CF, false);
        }
        state_.setFlag(RFlags::OF, false); state_.setFlag(RFlags::SF, false); state_.setFlag(RFlags::AF, false);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Conversions: CVTSI2SS/SD (0F 2A), CVTTSS2SI/SD2SI (0F 2C), CVTSS2SI/SD2SI (0F 2D), CVTSS2SD/SD2SS (0F 5A)
    if (op2 == 0x2A || op2 == 0x2C || op2 == 0x2D) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad CVT ModRM"); return StepOutcome::Fault;
        }
        int rIdx = m.reg | (rexR ? 8 : 0);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        if (op2 == 0x2A) {
            bool ok = false;
            u64 raw = readRm(m.mod, rmIdx, m.ea, rexW ? 8 : 4, ok);
            if (!ok) { fault("CVTSI2S read fault"); return StepOutcome::Fault; }
            i64 iv = rexW ? static_cast<i64>(raw) : static_cast<i32>(raw);
            if (repF2) state_.xmm[rIdx].setF64At(0, static_cast<f64>(iv));
            else state_.xmm[rIdx].setF32At(0, static_cast<f32>(iv));
        } else {
            XmmReg s{};
            if (!loadXmmRm(m, rmIdx, repF2 ? 8 : 4, s)) { fault("CVTS2SI read fault"); return StepOutcome::Fault; }
            f64 v = repF2 ? s.f64At(0) : static_cast<f64>(s.f32At(0));
            bool is64 = rexW;
            i64 iv = 0;
            // x86-64 indefinite integer result for NaN / Inf / out-of-range (avoids host UB)
            if (std::isnan(v) || std::isinf(v)) {
                iv = is64 ? std::numeric_limits<i64>::min() : static_cast<i64>(std::numeric_limits<i32>::min());
            } else {
                f64 rv = (op2 == 0x2C) ? std::trunc(v) : roundWithMode(v, (state_.mxcsr >> 13) & 3u);
                if (is64) {
                    if (rv < -9223372036854775808.0 || rv >= 9223372036854775808.0) iv = std::numeric_limits<i64>::min();
                    else iv = static_cast<i64>(rv);
                } else {
                    if (rv < -2147483648.0 || rv > 2147483647.0) iv = static_cast<i64>(std::numeric_limits<i32>::min());
                    else iv = static_cast<i32>(rv);
                }
            }
            writeReg(rIdx, is64 ? 8 : 4, static_cast<u64>(iv));
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }
    if (op2 == 0x5A) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad CVTSS2SD ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        int sz = repF3 ? 4 : (repF2 ? 8 : (op66 ? 16 : 8));
        if (!loadXmmRm(m, rmX, sz, s)) { fault("CVTSS2SD read fault"); return StepOutcome::Fault; }
        if (repF3) state_.xmm[rx].setF64At(0, static_cast<f64>(s.f32At(0)));
        else if (repF2) state_.xmm[rx].setF32At(0, static_cast<f32>(s.f64At(0)));
        else if (op66) { // CVTPD2PS
            state_.xmm[rx].setF32At(0, static_cast<f32>(s.f64At(0)));
            state_.xmm[rx].setF32At(1, static_cast<f32>(s.f64At(1)));
            state_.xmm[rx].setHi64(0);
        } else { // CVTPS2PD
            f32 a = s.f32At(0), b = s.f32At(1);
            state_.xmm[rx].setF64At(0, static_cast<f64>(a));
            state_.xmm[rx].setF64At(1, static_cast<f64>(b));
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // UNPCKLPS(14), UNPCKHPS(15), MOVLHPS/MOVLPS(16/12), MOVHLPS/MOVHPS(17/13)
    if (op2 >= 0x12 && op2 <= 0x17) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad UNPCK/MOVLHPS ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        if (op2 == 0x13) {
            if (m.mod != 3) mem_.write(m.ea, state_.xmm[rx].lo64());
        } else if (op2 == 0x17) {
            if (m.mod != 3) mem_.write(m.ea, state_.xmm[rx].hi64());
        } else {
            XmmReg s{};
            if (!loadXmmRm(m, rmX, (op2 == 0x12 || op2 == 0x16) && m.mod != 3 ? 8 : 16, s)) {
                fault("UNPCK/MOVL/HPS read fault"); return StepOutcome::Fault;
            }
            XmmReg d = state_.xmm[rx];
            if (op2 == 0x14) {
                if (op66) { // UNPCKLPD
                    state_.xmm[rx].setLo64(d.lo64());
                    state_.xmm[rx].setHi64(s.lo64());
                } else { // UNPCKLPS
                    state_.xmm[rx].setU32At(0, d.u32At(0));
                    state_.xmm[rx].setU32At(1, s.u32At(0));
                    state_.xmm[rx].setU32At(2, d.u32At(1));
                    state_.xmm[rx].setU32At(3, s.u32At(1));
                }
            } else if (op2 == 0x15) {
                if (op66) { // UNPCKHPD
                    state_.xmm[rx].setLo64(d.hi64());
                    state_.xmm[rx].setHi64(s.hi64());
                } else { // UNPCKHPS
                    state_.xmm[rx].setU32At(0, d.u32At(2));
                    state_.xmm[rx].setU32At(1, s.u32At(2));
                    state_.xmm[rx].setU32At(2, d.u32At(3));
                    state_.xmm[rx].setU32At(3, s.u32At(3));
                }
            } else if (op2 == 0x12) {
                if (m.mod == 3) state_.xmm[rx].setLo64(s.hi64());
                else state_.xmm[rx].setLo64(s.lo64());
            } else if (op2 == 0x16) {
                state_.xmm[rx].setHi64(s.lo64());
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // CVTDQ2PS (0F 5B) / CVTTPS2DQ (F3 0F 5B) / CVTPS2DQ (66 0F 5B)
    if (op2 == 0x5B) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad CVT5B ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("CVT5B read fault"); return StepOutcome::Fault; }
        const u32 rmode = (state_.mxcsr >> 13) & 3u;
        const bool daz = (state_.mxcsr & 0x0040u) != 0;
        for (int i = 0; i < 4; ++i) {
            if (repF3 || op66) {
                f32 v = s.f32At(i);
                if (daz) [[unlikely]] v = flushSubnormalF32(v);
                f64 rv = repF3 ? std::trunc(static_cast<f64>(v)) : roundWithMode(static_cast<f64>(v), rmode);
                i32 iv = (!std::isfinite(rv) || rv < -2147483648.0 || rv >= 2147483648.0)
                             ? std::numeric_limits<i32>::min()
                             : static_cast<i32>(rv);
                state_.xmm[rx].setU32At(i, static_cast<u32>(iv));
            } else {
                state_.xmm[rx].setF32At(i, static_cast<f32>(static_cast<i32>(s.u32At(i))));
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Packed int compare: PCMPEQB/W/D (66 0F 74/75/76), PCMPGTB/W/D (66 0F 64/65/66)
    if (op66 && (op2 == 0x74 || op2 == 0x75 || op2 == 0x76 || op2 == 0x64 || op2 == 0x65 || op2 == 0x66)) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad PCMP ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("PCMP read fault"); return StepOutcome::Fault; }
        if (op2 == 0x74 || op2 == 0x64) {
            for (int i = 0; i < 16; ++i) {
                bool t = (op2 == 0x74) ? (state_.xmm[rx].bytes[i] == s.bytes[i])
                                       : (static_cast<i8>(state_.xmm[rx].bytes[i]) > static_cast<i8>(s.bytes[i]));
                state_.xmm[rx].bytes[i] = t ? 0xFFu : 0x00u;
            }
        } else if (op2 == 0x75 || op2 == 0x65) {
            for (int i = 0; i < 8; ++i) {
                i16 a = static_cast<i16>(readLE16(state_.xmm[rx].bytes + i * 2));
                i16 b = static_cast<i16>(readLE16(s.bytes + i * 2));
                bool t = (op2 == 0x75) ? (a == b) : (a > b);
                writeLE16(state_.xmm[rx].bytes + i * 2, t ? 0xFFFFu : 0x0000u);
            }
        } else {
            for (int i = 0; i < 4; ++i) {
                i32 a = static_cast<i32>(state_.xmm[rx].u32At(i));
                i32 b = static_cast<i32>(s.u32At(i));
                bool t = (op2 == 0x76) ? (a == b) : (a > b);
                state_.xmm[rx].setU32At(i, t ? 0xFFFFFFFFu : 0x00000000u);
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // PMULLW (66 0F D5) & PMULUDQ (66 0F F4)
    if (op66 && (op2 == 0xD5 || op2 == 0xF4)) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad PMUL ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("PMUL read fault"); return StepOutcome::Fault; }
        if (op2 == 0xD5) {
            for (int i = 0; i < 8; ++i) {
                u16 a = readLE16(state_.xmm[rx].bytes + i * 2);
                u16 b = readLE16(s.bytes + i * 2);
                writeLE16(state_.xmm[rx].bytes + i * 2, static_cast<u16>(a * b));
            }
        } else {
            u64 r0 = static_cast<u64>(state_.xmm[rx].u32At(0)) * static_cast<u64>(s.u32At(0));
            u64 r1 = static_cast<u64>(state_.xmm[rx].u32At(2)) * static_cast<u64>(s.u32At(2));
            state_.xmm[rx].setLo64(r0);
            state_.xmm[rx].setHi64(r1);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // PUNPCKLWD(61), PUNPCKLDQ(62), PUNPCKLQDQ(6C), PUNPCKHWD(69), PUNPCKHDQ(6A), PUNPCKHQDQ(6D)
    if (op66 && (op2 == 0x61 || op2 == 0x62 || op2 == 0x6C || op2 == 0x69 || op2 == 0x6A || op2 == 0x6D)) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad PUNPCK ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("PUNPCK read fault"); return StepOutcome::Fault; }
        XmmReg d = state_.xmm[rx];
        if (op2 == 0x61) {
            for (int i = 0; i < 4; ++i) {
                writeLE16(state_.xmm[rx].bytes + i * 4, readLE16(d.bytes + i * 2));
                writeLE16(state_.xmm[rx].bytes + i * 4 + 2, readLE16(s.bytes + i * 2));
            }
        } else if (op2 == 0x69) {
            for (int i = 0; i < 4; ++i) {
                writeLE16(state_.xmm[rx].bytes + i * 4, readLE16(d.bytes + 8 + i * 2));
                writeLE16(state_.xmm[rx].bytes + i * 4 + 2, readLE16(s.bytes + 8 + i * 2));
            }
        } else if (op2 == 0x62) {
            state_.xmm[rx].setU32At(0, d.u32At(0));
            state_.xmm[rx].setU32At(1, s.u32At(0));
            state_.xmm[rx].setU32At(2, d.u32At(1));
            state_.xmm[rx].setU32At(3, s.u32At(1));
        } else if (op2 == 0x6A) {
            state_.xmm[rx].setU32At(0, d.u32At(2));
            state_.xmm[rx].setU32At(1, s.u32At(2));
            state_.xmm[rx].setU32At(2, d.u32At(3));
            state_.xmm[rx].setU32At(3, s.u32At(3));
        } else if (op2 == 0x6C) {
            state_.xmm[rx].setLo64(d.lo64());
            state_.xmm[rx].setHi64(s.lo64());
        } else {
            state_.xmm[rx].setLo64(d.hi64());
            state_.xmm[rx].setHi64(s.hi64());
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // CMPPS/PD/SS/SD (0F C2 imm8)
    if (op2 == 0xC2) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, 1)) {
            fault("Bad CMPPS ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u8 imm = static_cast<u8>(readImm(code, avail, pos, 1, ok)) & 7u;
        if (!ok) { fault("Truncated CMPPS imm8"); return StepOutcome::Fault; }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, repF3 ? 4 : (repF2 ? 8 : 16), s)) { fault("CMPPS read fault"); return StepOutcome::Fault; }
        auto cmp = [&](f64 a, f64 b) -> bool {
            switch (imm) {
                case 0: return a == b;
                case 1: return a < b;
                case 2: return a <= b;
                case 3: return std::isnan(a) || std::isnan(b);
                case 4: return !(a == b);
                case 5: return !(a < b);
                case 6: return !(a <= b);
                default: return !std::isnan(a) && !std::isnan(b);
            }
        };
        if (repF3) {
            state_.xmm[rx].setU32At(0, cmp(state_.xmm[rx].f32At(0), s.f32At(0)) ? 0xFFFFFFFFu : 0u);
        } else if (repF2) {
            state_.xmm[rx].setLo64(cmp(state_.xmm[rx].f64At(0), s.f64At(0)) ? ~0ULL : 0ULL);
        } else if (op66) {
            for (int i = 0; i < 2; ++i) {
                u64 res = cmp(state_.xmm[rx].f64At(i), s.f64At(i)) ? ~0ULL : 0ULL;
                if (i == 0) state_.xmm[rx].setLo64(res);
                else state_.xmm[rx].setHi64(res);
            }
        } else {
            for (int i = 0; i < 4; ++i) {
                state_.xmm[rx].setU32At(i, cmp(state_.xmm[rx].f32At(i), s.f32At(i)) ? 0xFFFFFFFFu : 0u);
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // SSE3 horizontal FP: HADDPS(F2 0F 7C), HSUBPS(F2 0F 7D), HADDPD(66 0F 7C), HSUBPD(66 0F 7D)
    if ((repF2 || op66) && (op2 == 0x7C || op2 == 0x7D)) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad HADD/HSUB ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("HADD/HSUB read fault"); return StepOutcome::Fault; }
        XmmReg d = state_.xmm[rx];
        const bool daz = (state_.mxcsr & 0x0040u) != 0;
        const bool ftz = (state_.mxcsr & 0x8000u) != 0;
        const bool isSub = (op2 == 0x7D);
        if (repF2) {
            auto hop = [&](f32 a, f32 b) -> f32 {
                if (daz) [[unlikely]] { a = flushSubnormalF32(a); b = flushSubnormalF32(b); }
                f32 r = isSub ? (a - b) : (a + b);
                if (ftz) [[unlikely]] r = flushSubnormalF32(r);
                return r;
            };
            state_.xmm[rx].setF32At(0, hop(d.f32At(0), d.f32At(1)));
            state_.xmm[rx].setF32At(1, hop(d.f32At(2), d.f32At(3)));
            state_.xmm[rx].setF32At(2, hop(s.f32At(0), s.f32At(1)));
            state_.xmm[rx].setF32At(3, hop(s.f32At(2), s.f32At(3)));
        } else {
            auto hop = [&](f64 a, f64 b) -> f64 {
                if (daz) [[unlikely]] { a = flushSubnormalF64(a); b = flushSubnormalF64(b); }
                f64 r = isSub ? (a - b) : (a + b);
                if (ftz) [[unlikely]] r = flushSubnormalF64(r);
                return r;
            };
            state_.xmm[rx].setF64At(0, hop(d.f64At(0), d.f64At(1)));
            state_.xmm[rx].setF64At(1, hop(s.f64At(0), s.f64At(1)));
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Packed int add/sub: PADDB(FC), PADDW(FD), PADDD(FE), PSUBB(F8), PSUBW(F9), PSUBD(FA), PADDQ(D4), PSUBQ(FB)
    if (op66 && (op2 == 0xFC || op2 == 0xFD || op2 == 0xFE || op2 == 0xF8 || op2 == 0xF9 || op2 == 0xFA || op2 == 0xD4 || op2 == 0xFB)) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad PADD/PSUB ModRM"); return StepOutcome::Fault;
        }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("PADD/PSUB read fault"); return StepOutcome::Fault; }
        if (op2 == 0xFC || op2 == 0xF8) {
            for (int i = 0; i < 16; ++i) {
                state_.xmm[rx].bytes[i] = static_cast<u8>(op2 == 0xFC ? (state_.xmm[rx].bytes[i] + s.bytes[i]) : (state_.xmm[rx].bytes[i] - s.bytes[i]));
            }
        } else if (op2 == 0xFD || op2 == 0xF9) {
            for (int i = 0; i < 8; ++i) {
                u16 a = readLE16(state_.xmm[rx].bytes + i * 2);
                u16 b = readLE16(s.bytes + i * 2);
                writeLE16(state_.xmm[rx].bytes + i * 2, static_cast<u16>(op2 == 0xFD ? (a + b) : (a - b)));
            }
        } else if (op2 == 0xFE || op2 == 0xFA) {
            for (int i = 0; i < 4; ++i) {
                u32 a = state_.xmm[rx].u32At(i), b = s.u32At(i);
                state_.xmm[rx].setU32At(i, op2 == 0xFE ? (a + b) : (a - b));
            }
        } else {
            u64 lo = op2 == 0xD4 ? (state_.xmm[rx].lo64() + s.lo64()) : (state_.xmm[rx].lo64() - s.lo64());
            u64 hi = op2 == 0xD4 ? (state_.xmm[rx].hi64() + s.hi64()) : (state_.xmm[rx].hi64() - s.hi64());
            state_.xmm[rx].setLo64(lo);
            state_.xmm[rx].setHi64(hi);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // PSHUFD (66 0F 70) / PSHUFHW (F3 0F 70) / PSHUFLW (F2 0F 70) / SHUFPS (0F C6) / SHUFPD (66 0F C6)
    if (((op66 || repF3 || repF2) && op2 == 0x70) || op2 == 0xC6) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, 1)) {
            fault("Bad SHUF ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u8 imm = static_cast<u8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated SHUF imm8"); return StepOutcome::Fault; }
        int rx = m.reg | (rexR ? 8 : 0);
        int rmX = m.rm | (rexB ? 8 : 0);
        XmmReg s{};
        if (!loadXmmRm(m, rmX, 16, s)) { fault("SHUF read fault"); return StepOutcome::Fault; }
        XmmReg dst = state_.xmm[rx];
        if (op2 == 0x70) {
            if (repF3) { // PSHUFHW
                state_.xmm[rx].setLo64(s.lo64());
                for (int i = 0; i < 4; ++i) {
                    u16 w = readLE16(s.bytes + 8 + ((imm >> (i * 2)) & 3) * 2);
                    writeLE16(state_.xmm[rx].bytes + 8 + i * 2, w);
                }
            } else if (repF2) { // PSHUFLW
                state_.xmm[rx].setHi64(s.hi64());
                for (int i = 0; i < 4; ++i) {
                    u16 w = readLE16(s.bytes + ((imm >> (i * 2)) & 3) * 2);
                    writeLE16(state_.xmm[rx].bytes + i * 2, w);
                }
            } else { // PSHUFD
                for (int i = 0; i < 4; ++i) state_.xmm[rx].setU32At(i, s.u32At((imm >> (i * 2)) & 3));
            }
        } else if (op66) { // SHUFPD
            state_.xmm[rx].setLo64((imm & 1) ? dst.hi64() : dst.lo64());
            state_.xmm[rx].setHi64((imm & 2) ? s.hi64() : s.lo64());
        } else { // SHUFPS
            state_.xmm[rx].setU32At(0, dst.u32At(imm & 3));
            state_.xmm[rx].setU32At(1, dst.u32At((imm >> 2) & 3));
            state_.xmm[rx].setU32At(2, s.u32At((imm >> 4) & 3));
            state_.xmm[rx].setU32At(3, s.u32At((imm >> 6) & 3));
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // PSLLW/PSRLW/PSRAW (66 0F 71), PSLLD/PSRLD/PSRAD (66 0F 72), PSLLQ/PSRLQ/PSLLDQ/PSRLDQ (66 0F 73) imm8
    if (op66 && (op2 == 0x71 || op2 == 0x72 || op2 == 0x73)) {
        mix_.simdOps++;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, 1)) {
            fault("Bad PSHIFT ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u8 imm = static_cast<u8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated PSHIFT imm8"); return StepOutcome::Fault; }
        int rmX = m.rm | (rexB ? 8 : 0);
        if (op2 == 0x71) {
            for (int i = 0; i < 8; ++i) {
                u16 v = readLE16(state_.xmm[rmX].bytes + i * 2);
                u16 r = 0;
                if (m.reg == 2) r = imm < 16 ? static_cast<u16>(v >> imm) : 0;
                else if (m.reg == 4) r = imm < 16 ? static_cast<u16>(static_cast<i16>(v) >> imm) : ((v & 0x8000u) ? 0xFFFFu : 0);
                else if (m.reg == 6) r = imm < 16 ? static_cast<u16>(v << imm) : 0;
                writeLE16(state_.xmm[rmX].bytes + i * 2, r);
            }
        } else if (op2 == 0x72) {
            for (int i = 0; i < 4; ++i) {
                u32 v = state_.xmm[rmX].u32At(i);
                if (m.reg == 2) state_.xmm[rmX].setU32At(i, imm < 32 ? (v >> imm) : 0);
                else if (m.reg == 4) state_.xmm[rmX].setU32At(i, imm < 32 ? static_cast<u32>(static_cast<i32>(v) >> imm) : (v & 0x80000000u ? 0xFFFFFFFFu : 0));
                else if (m.reg == 6) state_.xmm[rmX].setU32At(i, imm < 32 ? (v << imm) : 0);
            }
        } else {
            if (m.reg == 3) { // PSRLDQ
                u8 tmp[16]{};
                if (imm < 16) std::memcpy(tmp, state_.xmm[rmX].bytes + imm, 16u - imm);
                std::memcpy(state_.xmm[rmX].bytes, tmp, 16);
            } else if (m.reg == 7) { // PSLLDQ
                u8 tmp[16]{};
                if (imm < 16) std::memcpy(tmp + imm, state_.xmm[rmX].bytes, 16u - imm);
                std::memcpy(state_.xmm[rmX].bytes, tmp, 16);
            } else if (m.reg == 2) { // PSRLQ
                state_.xmm[rmX].setLo64(imm < 64 ? (state_.xmm[rmX].lo64() >> imm) : 0);
                state_.xmm[rmX].setHi64(imm < 64 ? (state_.xmm[rmX].hi64() >> imm) : 0);
            } else if (m.reg == 6) { // PSLLQ
                state_.xmm[rmX].setLo64(imm < 64 ? (state_.xmm[rmX].lo64() << imm) : 0);
                state_.xmm[rmX].setHi64(imm < 64 ? (state_.xmm[rmX].hi64() << imm) : 0);
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    fault("Unsupported 0F opcode 0x" + toHex(op2, 2));
    return StepOutcome::Fault;
}

GUNTHER_ALWAYS_INLINE u64 X86_64Cpu::calcDecodedEa(const DecodedInst& d) const {
    if (d.flags & kDF_SimpleEa) {
        return state_.gpr[d.baseReg] + static_cast<u64>(static_cast<i64>(d.disp));
    }
    u64 ea = static_cast<u64>(static_cast<i64>(d.disp));
    if (d.baseReg < 16) ea += state_.gpr[d.baseReg];
    else if (d.baseReg == 0xFE) ea = static_cast<u64>(static_cast<i64>(d.rip + d.len) + static_cast<i64>(d.disp));
    if (d.idxReg < 16) ea += state_.gpr[d.idxReg] << d.scale;
    if (d.flags & kDF_Addr32) ea &= 0xFFFFFFFFULL;
    if (d.flags & kDF_Fs) ea += state_.fsBase;
    else if (d.flags & kDF_Gs) ea += state_.gsBase;
    return ea;
}

static constexpr bool kLegacyPrefixTbl[256] = {
    /*00*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*10*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*20*/0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,0,
    /*30*/0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,0,
    /*40*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*50*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*60*/0,0,0,0,1,1,1,1,0,0,0,0,0,0,0,0,
    /*70*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*80*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*90*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*A0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*B0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*C0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*D0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*E0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /*F0*/1,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,
};

bool X86_64Cpu::tryPopulateCache(VAddr ripStart, u64 codeGen, u64 tlbGen, DecodedInst& out, bool allowFusion) {
    out = DecodedInst{};
    out.rip = ripStart;
    out.codeGen = codeGen;
    out.kind = FastOp::None;

    const u64 pageIdx = ripStart >> 12;
    const u64 pageOff = ripStart & kPageMask;
    // Skip caching instructions near the 4 KiB page edge for simplicity & safety
    if (pageOff + 15 > kPageSize) return false;
    u8* fastPage = mem_.tlbLookupFast(pageIdx, tlbGen);
    if (!fastPage) return false;
    if (pageIdx != lastCodePage_) {
        mem_.markPageCode(pageIdx);
        lastCodePage_ = pageIdx;
    }

    const u8* code = fastPage + pageOff;
    std::size_t avail = 15;

    // Helper: optionally fuse immediately-following same-page Jcc rel8/rel32 into out
    auto tryFuseJcc = [&](std::size_t endPos, FastOp fusedKind) {
        if (!allowFusion) return;
        const std::size_t remPage = static_cast<std::size_t>(kPageSize - pageOff);
        if (endPos + 2 > remPage) return;
        const u8 j0 = code[endPos];
        if (j0 >= 0x70 && j0 <= 0x7F) {
            i8 rel = static_cast<i8>(code[endPos + 1]);
            out.kind = fusedKind;
            out.cc = j0 & 0xF;
            out.len = static_cast<u8>(endPos + 2);
            out.branchTarget = static_cast<u64>(static_cast<i64>(ripStart + endPos + 2) + rel);
        } else if (j0 == 0x0F && endPos + 6 <= remPage) {
            const u8 j1 = code[endPos + 1];
            if (j1 >= 0x80 && j1 <= 0x8F) {
                i32 rel = static_cast<i32>(readLE32(code + endPos + 2));
                out.kind = fusedKind;
                out.cc = j1 & 0xF;
                out.len = static_cast<u8>(endPos + 6);
                out.branchTarget = static_cast<u64>(static_cast<i64>(ripStart + endPos + 6) + rel);
            }
        }
    };
    std::size_t pos = 0;
    bool op66 = false, addr32 = false, repF3 = false, repF2 = false;
    u8 segOverride = 0;
    bool rex = false, rexW = false, rexR = false, rexX = false, rexB = false;

    while (pos < avail && kLegacyPrefixTbl[code[pos]]) {
        u8 b = code[pos++];
        if (b == 0x66) op66 = true;
        else if (b == 0x67) addr32 = true;
        else if (b == 0xF3) repF3 = true;
        else if (b == 0xF2) repF2 = true;
        else if (b == 0x64 || b == 0x65) segOverride = b;
    }
    if (pos < avail && code[pos] >= 0x40 && code[pos] <= 0x4F) {
        u8 r = code[pos++];
        rex = true;
        rexW = (r & 0x8) != 0;
        rexR = (r & 0x4) != 0;
        rexX = (r & 0x2) != 0;
        rexB = (r & 0x1) != 0;
    }
    if (pos >= avail) return false;

    u8 op = code[pos++];
    int opSize = rexW ? 8 : (op66 ? 2 : 4);
    u8 baseFlags = 0;
    if (addr32) baseFlags |= kDF_Addr32;
    if (segOverride == 0x64) baseFlags |= kDF_Fs;
    else if (segOverride == 0x65) baseFlags |= kDF_Gs;
    out.flags = baseFlags;
    out.opSize = static_cast<u8>(opSize);

    // Helper: decode ModRM/SIB/disp into out fields without computing runtime EA
    auto parseModRM = [&](u8& outMod, u8& outReg, u8& outRm) -> bool {
        if (pos >= avail) return false;
        u8 modrm = code[pos++];
        outMod = (modrm >> 6) & 3;
        outReg = (modrm >> 3) & 7;
        outRm = modrm & 7;
        out.rIdx = static_cast<u8>(outReg | (rexR ? 8 : 0));
        out.rmIdx = static_cast<u8>(outRm | (rexB ? 8 : 0));
        if (outMod == 3) return true;

        bool hasBase = true;
        out.baseReg = 0xFF;
        out.idxReg = 0xFF;
        out.scale = 0;
        out.disp = 0;

        if (outRm == 4) {
            if (pos >= avail) return false;
            u8 sib = code[pos++];
            out.scale = (sib >> 6) & 3;
            int idxR = ((sib >> 3) & 7) | (rexX ? 8 : 0);
            int baseR = (sib & 7) | (rexB ? 8 : 0);
            if (idxR != 4) out.idxReg = static_cast<u8>(idxR);
            if ((sib & 7) == 5 && outMod == 0) hasBase = false;
            else out.baseReg = static_cast<u8>(baseR);
        } else if (outRm == 5 && outMod == 0) {
            out.baseReg = 0xFE; // RIP-relative marker
            hasBase = false;
        } else {
            out.baseReg = static_cast<u8>(outRm | (rexB ? 8 : 0));
        }

        if (outMod == 1) {
            if (pos >= avail) return false;
            out.disp = static_cast<i8>(code[pos++]);
        } else if (outMod == 2 || (outMod == 0 && !hasBase)) {
            if (pos + 4 > avail) return false;
            out.disp = static_cast<i32>(readLE32(code + pos));
            pos += 4;
        }

        if (out.baseReg < 16 && out.idxReg == 0xFF &&
            !(out.flags & (kDF_Addr32 | kDF_Fs | kDF_Gs))) {
            out.flags |= kDF_SimpleEa;
        }
        return true;
    };

    // --- Two-byte escape (0F) ---
    if (op == 0x0F) {
        if (pos >= avail) return false;
        u8 op2 = code[pos++];
        // Jcc rel32
        if (op2 >= 0x80 && op2 <= 0x8F) {
            if (pos + 4 > avail) return false;
            i32 d = static_cast<i32>(readLE32(code + pos)); pos += 4;
            out.kind = FastOp::JccRel;
            out.subOp = op2 & 0xF;
            out.len = static_cast<u8>(pos);
            out.imm = static_cast<u64>(static_cast<i64>(ripStart + pos) + d);
            return true;
        }
        // MOVZX / MOVSX (0F B6/B7/BE/BF)
        if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            u8 srcSz = (op2 == 0xB6 || op2 == 0xBE) ? 1 : 2;
            out.srcSize = srcSz;
            if (!rex && srcSz == 1) out.flags |= kDF_HiByte;
            out.len = static_cast<u8>(pos);
            if (op2 == 0xB6 || op2 == 0xB7) out.kind = (mod == 3) ? FastOp::MovzxRR : FastOp::MovzxRMem;
            else out.kind = (mod == 3) ? FastOp::MovsxRR : FastOp::MovsxRMem;
            return true;
        }
        // IMUL r, r/m (0F AF)
        if (op2 == 0xAF) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            if (mod == 3) {
                out.kind = FastOp::ImulRR;
                out.len = static_cast<u8>(pos);
                return true;
            }
            return false;
        }
        // CMOVcc r, r/m (0F 40..4F) reg-reg
        if (op2 >= 0x40 && op2 <= 0x4F) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            if (mod == 3) {
                out.kind = FastOp::CmovccRR;
                out.subOp = op2 & 0xF;
                out.len = static_cast<u8>(pos);
                return true;
            }
            return false;
        }
        // SETcc r8 (0F 90..9F) reg only
        if (op2 >= 0x90 && op2 <= 0x9F) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            if (mod == 3) {
                out.kind = FastOp::SetccR;
                out.subOp = op2 & 0xF;
                if (!rex) out.flags |= kDF_HiByte;
                out.len = static_cast<u8>(pos);
                return true;
            }
            return false;
        }
        // Hot SSE2 scalar/packed ops: XORPS/PD/PXOR, MOVAPS/UPS/DQA/DQU, CVTSI2SS/SD, CVTTSS/SD2SI, UCOMISS/SD
        if (!repF3 && !repF2 && (op2 == 0x57 || op2 == 0xEF)) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            if (mod == 3) {
                out.kind = FastOp::XorpsPd;
                out.len = static_cast<u8>(pos);
                return true;
            }
            return false;
        }
        if (op2 == 0x28 || op2 == 0x29 ||
            (!repF3 && !repF2 && !op66 && (op2 == 0x10 || op2 == 0x11)) ||
            (op66 && (op2 == 0x6F || op2 == 0x7F)) ||
            (repF3 && (op2 == 0x6F || op2 == 0x7F))) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            bool isLoad = (op2 == 0x28 || op2 == 0x10 || op2 == 0x6F);
            out.len = static_cast<u8>(pos);
            if (isLoad) out.flags |= kDF_SseLoad;
            if (mod == 3) out.kind = FastOp::MovVecRR;
            else out.kind = isLoad ? FastOp::MovVecRMem : FastOp::MovVecMemR;
            return true;
        }
        if ((repF3 || repF2) && (op2 == 0x2A || op2 == 0x2C)) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            if (mod == 3) {
                if (repF2) out.flags |= kDF_IsDouble;
                out.opSize = static_cast<u8>(rexW ? 8 : 4);
                out.kind = (op2 == 0x2A) ? FastOp::Cvtsi2SsSd : FastOp::CvttSsSd2Si;
                out.len = static_cast<u8>(pos);
                return true;
            }
            return false;
        }
        if (!repF3 && !repF2 && op2 == 0x2E) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            if (mod == 3) {
                if (op66) out.flags |= kDF_IsDouble;
                out.kind = FastOp::UcomiSsSd;
                out.len = static_cast<u8>(pos);
                return true;
            }
            return false;
        }
        // Hot SSE2 scalar FP: MOVSS/MOVSD (F3/F2 0F 10/11) and ADD/MUL/SUB/DIV SS/SD (F3/F2 0F 58/59/5C/5E)
        if ((repF3 || repF2) && (op2 == 0x10 || op2 == 0x11 || op2 == 0x58 || op2 == 0x59 || op2 == 0x5C || op2 == 0x5E)) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            if (repF2) out.flags |= kDF_IsDouble;
            out.len = static_cast<u8>(pos);
            if (op2 == 0x10) {
                out.kind = (mod == 3) ? FastOp::MovssSdRR : FastOp::MovssSdRMem;
                out.flags |= kDF_SseLoad;
            } else if (op2 == 0x11) {
                out.kind = (mod == 3) ? FastOp::MovssSdRR : FastOp::MovssSdMemR;
            } else {
                out.subOp = op2;
                out.kind = (mod == 3) ? FastOp::ArithSsSdRR : FastOp::ArithSsSdRMem;
            }
            return true;
        }
        // Multi-byte NOP (0F 1F /r)
        if (op2 == 0x1F) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            out.kind = FastOp::Nop;
            out.len = static_cast<u8>(pos);
            return true;
        }
        return false;
    }

    // --- Single-byte fast ops ---
    if (op == 0x90 && !(rexB && !repF3)) { out.kind = FastOp::Nop; out.len = static_cast<u8>(pos); return true; }
    if (op == 0x99 && !op66) { out.kind = FastOp::CdqCqo; out.len = static_cast<u8>(pos); return true; }
    if (op >= 0x91 && op <= 0x97) {
        out.kind = FastOp::XchgRAx;
        out.rmIdx = static_cast<u8>((op - 0x90) | (rexB ? 8 : 0));
        out.len = static_cast<u8>(pos);
        return true;
    }
    if (op == 0xC3) { out.kind = FastOp::Ret; out.len = static_cast<u8>(pos); return true; }
    if (op == 0xC9) { out.kind = FastOp::Leave; out.len = static_cast<u8>(pos); return true; }

    if (op >= 0x50 && op <= 0x57) {
        out.kind = FastOp::PushR64;
        out.rmIdx = static_cast<u8>((op - 0x50) | (rexB ? 8 : 0));
        out.len = static_cast<u8>(pos);
        return true;
    }
    if (op >= 0x58 && op <= 0x5F) {
        out.kind = FastOp::PopR64;
        out.rmIdx = static_cast<u8>((op - 0x58) | (rexB ? 8 : 0));
        out.len = static_cast<u8>(pos);
        return true;
    }
    if (op == 0x68 || op == 0x6A) {
        int immSz = (op == 0x6A) ? 1 : 4;
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) return false;
        out.kind = FastOp::PushImm;
        out.imm = static_cast<u64>(signExtend(imm, immSz));
        out.len = static_cast<u8>(pos);
        return true;
    }
    if (op >= 0xB0 && op <= 0xB7) {
        bool ok = false;
        u64 imm = readImm(code, avail, pos, 1, ok);
        if (!ok) return false;
        out.kind = FastOp::MovRImm;
        out.rIdx = static_cast<u8>((op - 0xB0) | (rexB ? 8 : 0));
        out.opSize = 1;
        if (!rex) out.flags |= kDF_HiByte;
        out.imm = imm;
        out.len = static_cast<u8>(pos);
        return true;
    }
    if (op >= 0xB8 && op <= 0xBF) {
        bool ok = false;
        u64 imm = readImm(code, avail, pos, opSize, ok);
        if (!ok) return false;
        out.kind = FastOp::MovRImm;
        out.rIdx = static_cast<u8>((op - 0xB8) | (rexB ? 8 : 0));
        out.imm = imm;
        out.len = static_cast<u8>(pos);
        return true;
    }
    if (op >= 0x70 && op <= 0x7F) {
        if (pos >= avail) return false;
        i8 d = static_cast<i8>(code[pos++]);
        out.kind = FastOp::JccRel;
        out.subOp = op & 0xF;
        out.len = static_cast<u8>(pos);
        out.imm = static_cast<u64>(static_cast<i64>(ripStart + pos) + d);
        return true;
    }
    if (op == 0xEB) {
        if (pos >= avail) return false;
        i8 d = static_cast<i8>(code[pos++]);
        out.kind = FastOp::JmpRel;
        out.len = static_cast<u8>(pos);
        out.imm = static_cast<u64>(static_cast<i64>(ripStart + pos) + d);
        return true;
    }
    if (op == 0xE9 || op == 0xE8) {
        if (pos + 4 > avail) return false;
        i32 d = static_cast<i32>(readLE32(code + pos)); pos += 4;
        out.kind = (op == 0xE8) ? FastOp::CallRel : FastOp::JmpRel;
        out.len = static_cast<u8>(pos);
        out.imm = static_cast<u64>(static_cast<i64>(ripStart + pos) + d);
        return true;
    }
    // MOV r/m, r and r, r/m (0x88..0x8B)
    if (op >= 0x88 && op <= 0x8B) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        u8 sz = static_cast<u8>((op & 1) ? opSize : 1);
        out.opSize = sz;
        if (!rex && sz == 1) out.flags |= kDF_HiByte;
        out.len = static_cast<u8>(pos);
        if (op < 0x8A) {
            if (mod == 3) {
                out.kind = FastOp::MovRR;
                out.flags |= kDF_SrcIsReg;
            } else {
                out.kind = FastOp::MovMemR;
            }
        } else {
            out.kind = (mod == 3) ? FastOp::MovRR : FastOp::MovRMem;
        }
        return true;
    }
    // MOV r/m, imm (0xC6 / 0xC7)
    if (op == 0xC6 || op == 0xC7) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        int sz = (op == 0xC7) ? opSize : 1;
        int immSz = (sz == 8) ? 4 : sz;
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) return false;
        if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
        out.opSize = static_cast<u8>(sz);
        if (!rex && sz == 1) out.flags |= kDF_HiByte;
        out.imm = imm;
        out.len = static_cast<u8>(pos);
        if (mod == 3) {
            out.rIdx = out.rmIdx;
            out.kind = FastOp::MovRImm;
        } else {
            out.kind = FastOp::MovMemImm;
        }
        return true;
    }
    // LEA (0x8D)
    if (op == 0x8D) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        if (mod == 3) return false;
        out.kind = FastOp::LeaRMem;
        out.len = static_cast<u8>(pos);
        return true;
    }
    // MOVSXD (0x63)
    if (op == 0x63) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        out.kind = (mod == 3) ? FastOp::MovsxdRR : FastOp::MovsxdRMem;
        out.len = static_cast<u8>(pos);
        return true;
    }
    // ALU r/m, r / r, r/m / AL/rAX, imm (0x00..0x3D)
    if (op <= 0x3D && (op & 7) <= 5) {
        u8 aluOp = (op >> 3) & 7;
        u8 sub = op & 7;
        out.subOp = aluOp;
        if (sub <= 3) {
            u8 mod, reg, rm;
            if (!parseModRM(mod, reg, rm)) return false;
            u8 sz = static_cast<u8>((sub & 1) ? opSize : 1);
            out.opSize = sz;
            if (!rex && sz == 1) out.flags |= kDF_HiByte;
            out.len = static_cast<u8>(pos);
            if (sub < 2) {
                if (mod == 3) {
                    out.kind = FastOp::AluRR;
                    out.flags |= kDF_SrcIsReg;
                } else {
                    out.kind = FastOp::AluMemR;
                }
            } else {
                out.kind = (mod == 3) ? FastOp::AluRR : FastOp::AluRMem;
            }
            if (out.kind == FastOp::AluRR) tryFuseJcc(pos, FastOp::FusedAluRRJcc);
            return true;
        } else {
            int sz = (sub == 5) ? opSize : 1;
            int immSz = (sz == 8) ? 4 : sz;
            bool ok = false;
            u64 imm = readImm(code, avail, pos, immSz, ok);
            if (!ok) return false;
            if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
            out.kind = FastOp::AluRImm;
            out.rmIdx = RAX;
            out.opSize = static_cast<u8>(sz);
            out.imm = imm;
            out.len = static_cast<u8>(pos);
            tryFuseJcc(pos, FastOp::FusedAluRImmJcc);
            return true;
        }
    }
    // Immediate ALU group 1 (0x80, 0x81, 0x83)
    if (op == 0x80 || op == 0x81 || op == 0x83) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        int sz = (op == 0x80) ? 1 : opSize;
        int immSz = (op == 0x81) ? (opSize == 8 ? 4 : opSize) : 1;
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) return false;
        if (immSz < sz) imm = static_cast<u64>(signExtend(imm, immSz));
        out.opSize = static_cast<u8>(sz);
        out.subOp = reg;
        if (!rex && sz == 1) out.flags |= kDF_HiByte;
        out.imm = imm;
        out.len = static_cast<u8>(pos);
        out.kind = (mod == 3) ? FastOp::AluRImm : FastOp::AluMemImm;
        if (mod == 3) tryFuseJcc(pos, FastOp::FusedAluRImmJcc);
        return true;
    }
    // TEST r/m, r (0x84/0x85)
    if (op == 0x84 || op == 0x85) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        if (mod == 3) {
            u8 sz = static_cast<u8>(op == 0x85 ? opSize : 1);
            out.opSize = sz;
            if (!rex && sz == 1) out.flags |= kDF_HiByte;
            out.kind = FastOp::TestRR;
            out.len = static_cast<u8>(pos);
            tryFuseJcc(pos, FastOp::FusedTestRRJcc);
            return true;
        }
        return false;
    }
    // TEST AL/rAX, imm (0xA8/0xA9)
    if (op == 0xA8 || op == 0xA9) {
        int sz = (op == 0xA9) ? opSize : 1;
        int immSz = (sz == 8) ? 4 : sz;
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) return false;
        if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
        out.kind = FastOp::TestRImm;
        out.rmIdx = RAX;
        out.opSize = static_cast<u8>(sz);
        out.imm = imm;
        out.len = static_cast<u8>(pos);
        return true;
    }
    // Shifts by imm8 (0xC0/0xC1, SHL/SHR/SAR only)
    if (op == 0xC0 || op == 0xC1) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        if (pos >= avail) return false;
        u8 cnt = code[pos++];
        if (mod == 3 && (reg == 4 || reg == 5 || reg == 6 || reg == 7)) {
            u8 sz = static_cast<u8>(op == 0xC1 ? opSize : 1);
            out.opSize = sz;
            if (!rex && sz == 1) out.flags |= kDF_HiByte;
            out.subOp = reg;
            out.imm = cnt & (sz == 8 ? 63u : 31u);
            out.kind = FastOp::ShiftRImm;
            out.len = static_cast<u8>(pos);
            return true;
        }
        return false;
    }
    // IMUL r, r/m, imm (0x69 / 0x6B)
    if (op == 0x69 || op == 0x6B) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        int immSz = (op == 0x6B) ? 1 : (opSize == 8 ? 4 : opSize);
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) return false;
        if (mod == 3) {
            out.kind = FastOp::ImulRImm;
            out.imm = static_cast<u64>(signExtend(imm, immSz));
            out.len = static_cast<u8>(pos);
            return true;
        }
        return false;
    }
    // INC / DEC r (0xFE / 0xFF, reg==0 or 1, mod==3)
    if (op == 0xFE || op == 0xFF) {
        u8 mod, reg, rm;
        if (!parseModRM(mod, reg, rm)) return false;
        if (mod == 3 && (reg == 0 || reg == 1)) {
            u8 sz = static_cast<u8>(op == 0xFF ? opSize : 1);
            out.opSize = sz;
            if (!rex && sz == 1) out.flags |= kDF_HiByte;
            out.subOp = reg;
            out.kind = FastOp::IncDecR;
            out.len = static_cast<u8>(pos);
            tryFuseJcc(pos, FastOp::FusedIncDecRJcc);
            return true;
        }
        return false;
    }
    return false;
}

GUNTHER_ALWAYS_INLINE u8 X86_64Cpu::execDecoded(const DecodedInst& d, u64 tlbGen, u64& codeGen, StepOutcome& outOutcome) {
    state_.instructionsExecuted++;
    state_.cycles++;
    outOutcome = StepOutcome::Ok;
    const int sz = d.opSize;
    const bool hi = (d.flags & kDF_HiByte) != 0;
    const VAddr nextRip = d.rip + d.len;

    switch (d.kind) {
        case FastOp::Nop:
            state_.rip = nextRip;
            return 1;
        case FastOp::Ret: {
            u64 target = 0;
            if (!mem_.fastReadBytesFast(state_.gpr[RSP], &target, 8, tlbGen)) { fault("RET stack underflow"); outOutcome = StepOutcome::Fault; return 1; }
            state_.gpr[RSP] += 8;
            state_.rip = target;
            return 1;
        }
        case FastOp::Leave: {
            state_.gpr[RSP] = state_.gpr[RBP];
            u64 savedRbp = 0;
            if (!mem_.fastReadBytesFast(state_.gpr[RSP], &savedRbp, 8, tlbGen)) { fault("LEAVE stack underflow"); outOutcome = StepOutcome::Fault; return 1; }
            state_.gpr[RSP] += 8;
            state_.gpr[RBP] = savedRbp;
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::PushR64: {
            u64 val = state_.gpr[d.rmIdx];
            state_.gpr[RSP] -= 8;
            if (!mem_.fastWriteBytesFast(state_.gpr[RSP], &val, 8, tlbGen)) { fault("PUSH stack fault"); outOutcome = StepOutcome::Fault; return 1; }
            codeGen = mem_.codeGeneration();
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::PopR64: {
            u64 val = 0;
            if (!mem_.fastReadBytesFast(state_.gpr[RSP], &val, 8, tlbGen)) { fault("POP stack fault"); outOutcome = StepOutcome::Fault; return 1; }
            state_.gpr[RSP] += 8;
            state_.gpr[d.rmIdx] = val;
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::PushImm: {
            state_.gpr[RSP] -= 8;
            if (!mem_.fastWriteBytesFast(state_.gpr[RSP], &d.imm, 8, tlbGen)) { fault("PUSH imm fault"); outOutcome = StepOutcome::Fault; return 1; }
            codeGen = mem_.codeGeneration();
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovRImm:
            writeReg(d.rIdx, sz, d.imm, hi);
            state_.rip = nextRip;
            return 1;
        case FastOp::MovRR:
            if (d.flags & kDF_SrcIsReg) writeReg(d.rmIdx, sz, readReg(d.rIdx, sz, hi), hi);
            else writeReg(d.rIdx, sz, readReg(d.rmIdx, sz, hi), hi);
            state_.rip = nextRip;
            return 1;
        case FastOp::MovRMem: {
            mix_.memOps++;
            u64 val = 0;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), &val, static_cast<std::size_t>(sz), tlbGen)) { fault("MOV read fault"); outOutcome = StepOutcome::Fault; return 1; }
            writeReg(d.rIdx, sz, val, hi);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovMemR: {
            mix_.memOps++;
            u64 val = readReg(d.rIdx, sz, hi);
            if (!mem_.fastWriteBytesFast(calcDecodedEa(d), &val, static_cast<std::size_t>(sz), tlbGen)) { fault("MOV write fault"); outOutcome = StepOutcome::Fault; return 1; }
            codeGen = mem_.codeGeneration();
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovMemImm: {
            mix_.memOps++;
            if (!mem_.fastWriteBytesFast(calcDecodedEa(d), &d.imm, static_cast<std::size_t>(sz), tlbGen)) { fault("MOV imm write fault"); outOutcome = StepOutcome::Fault; return 1; }
            codeGen = mem_.codeGeneration();
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::LeaRMem:
            writeReg(d.rIdx, sz, calcDecodedEa(d));
            state_.rip = nextRip;
            return 1;
        case FastOp::AluRR: {
            mix_.aluOps++;
            u64 out = 0; bool wb = false;
            if (d.flags & kDF_SrcIsReg) {
                execAlu(d.subOp, readReg(d.rmIdx, sz, hi), readReg(d.rIdx, sz, hi), sz, out, wb);
                if (wb) writeReg(d.rmIdx, sz, out, hi);
            } else {
                execAlu(d.subOp, readReg(d.rIdx, sz, hi), readReg(d.rmIdx, sz, hi), sz, out, wb);
                if (wb) writeReg(d.rIdx, sz, out, hi);
            }
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::AluRMem: {
            mix_.aluOps++; mix_.memOps++;
            u64 src = 0;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), &src, static_cast<std::size_t>(sz), tlbGen)) { fault("ALU read fault"); outOutcome = StepOutcome::Fault; return 1; }
            u64 out = 0; bool wb = false;
            execAlu(d.subOp, readReg(d.rIdx, sz, hi), src, sz, out, wb);
            if (wb) writeReg(d.rIdx, sz, out, hi);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::AluMemR: {
            mix_.aluOps++; mix_.memOps++;
            u64 ea = calcDecodedEa(d);
            u64 dst = 0;
            if (!mem_.fastReadBytesFast(ea, &dst, static_cast<std::size_t>(sz), tlbGen)) { fault("ALU read fault"); outOutcome = StepOutcome::Fault; return 1; }
            u64 out = 0; bool wb = false;
            execAlu(d.subOp, dst, readReg(d.rIdx, sz, hi), sz, out, wb);
            if (wb) {
                if (!mem_.fastWriteBytesFast(ea, &out, static_cast<std::size_t>(sz), tlbGen)) { fault("ALU write fault"); outOutcome = StepOutcome::Fault; return 1; }
                codeGen = mem_.codeGeneration();
            }
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::AluRImm: {
            mix_.aluOps++;
            u64 out = 0; bool wb = false;
            execAlu(d.subOp, readReg(d.rmIdx, sz, hi), d.imm, sz, out, wb);
            if (wb) writeReg(d.rmIdx, sz, out, hi);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::AluMemImm: {
            mix_.aluOps++; mix_.memOps++;
            u64 ea = calcDecodedEa(d);
            u64 dst = 0;
            if (!mem_.fastReadBytesFast(ea, &dst, static_cast<std::size_t>(sz), tlbGen)) { fault("GRP1 read fault"); outOutcome = StepOutcome::Fault; return 1; }
            u64 out = 0; bool wb = false;
            execAlu(d.subOp, dst, d.imm, sz, out, wb);
            if (wb) {
                if (!mem_.fastWriteBytesFast(ea, &out, static_cast<std::size_t>(sz), tlbGen)) { fault("GRP1 write fault"); outOutcome = StepOutcome::Fault; return 1; }
                codeGen = mem_.codeGeneration();
            }
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::TestRR:
            mix_.aluOps++;
            updateFlagsLogic(readReg(d.rmIdx, sz, hi) & readReg(d.rIdx, sz, hi), sz);
            state_.rip = nextRip;
            return 1;
        case FastOp::TestRImm:
            mix_.aluOps++;
            updateFlagsLogic(readReg(d.rmIdx, sz, hi) & d.imm, sz);
            state_.rip = nextRip;
            return 1;
        case FastOp::ShiftRImm: {
            mix_.aluOps++;
            u64 count = d.imm;
            if (count > 0) {
                u64 v = readReg(d.rmIdx, sz, hi);
                u64 mask = sizeMask(sz);
                int bits = sz * 8;
                u64 res = v;
                if (d.subOp == 4 || d.subOp == 6) {
                    bool cf = count <= static_cast<u64>(bits) && (((v >> (bits - count)) & 1) != 0);
                    res = count < static_cast<u64>(bits) ? ((v << count) & mask) : 0ULL;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                } else if (d.subOp == 5) {
                    bool cf = count <= static_cast<u64>(bits) && (((v >> (count - 1)) & 1) != 0);
                    res = count < static_cast<u64>(bits) ? ((v & mask) >> count) : 0ULL;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                } else {
                    i64 sv = signExtend(v, sz);
                    u64 cClamp = std::min<u64>(count, static_cast<u64>(bits - 1));
                    bool cf = ((static_cast<u64>(sv) >> (count <= static_cast<u64>(bits) ? (count - 1) : static_cast<u64>(bits - 1))) & 1) != 0;
                    res = static_cast<u64>(sv >> cClamp) & mask;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                }
                writeReg(d.rmIdx, sz, res, hi);
            }
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::JccRel:
            mix_.branchOps++;
            state_.rip = evalCondition(d.subOp) ? d.imm : nextRip;
            return 1;
        case FastOp::JmpRel:
            mix_.branchOps++;
            state_.rip = d.imm;
            return 1;
        case FastOp::CallRel:
            mix_.branchOps++;
            state_.gpr[RSP] -= 8;
            if (!mem_.fastWriteBytesFast(state_.gpr[RSP], &nextRip, 8, tlbGen)) { fault("CALL stack fault"); outOutcome = StepOutcome::Fault; return 1; }
            codeGen = mem_.codeGeneration();
            state_.rip = d.imm;
            return 1;
        case FastOp::MovzxRR:
            writeReg(d.rIdx, sz, readReg(d.rmIdx, d.srcSize, hi));
            state_.rip = nextRip;
            return 1;
        case FastOp::MovzxRMem: {
            u64 src = 0;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), &src, d.srcSize, tlbGen)) { fault("MOVZX read fault"); outOutcome = StepOutcome::Fault; return 1; }
            writeReg(d.rIdx, sz, src);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovsxRR:
            writeReg(d.rIdx, sz, static_cast<u64>(signExtend(readReg(d.rmIdx, d.srcSize, hi), d.srcSize)));
            state_.rip = nextRip;
            return 1;
        case FastOp::MovsxRMem: {
            u64 src = 0;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), &src, d.srcSize, tlbGen)) { fault("MOVSX read fault"); outOutcome = StepOutcome::Fault; return 1; }
            writeReg(d.rIdx, sz, static_cast<u64>(signExtend(src, d.srcSize)));
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovsxdRR:
            writeReg(d.rIdx, sz, static_cast<u64>(static_cast<i32>(readReg(d.rmIdx, 4))));
            state_.rip = nextRip;
            return 1;
        case FastOp::MovsxdRMem: {
            u32 src = 0;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), &src, 4, tlbGen)) { fault("MOVSXD read fault"); outOutcome = StepOutcome::Fault; return 1; }
            writeReg(d.rIdx, sz, static_cast<u64>(static_cast<i32>(src)));
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::ImulRR: {
            u64 a = readReg(d.rIdx, sz), b = readReg(d.rmIdx, sz);
            u64 truncated = 0; bool overflow = false;
            if (sz == 8) { i64 p = 0; overflow = __builtin_mul_overflow(static_cast<i64>(a), static_cast<i64>(b), &p); truncated = static_cast<u64>(p); }
            else if (sz == 4) { i64 p = static_cast<i64>(static_cast<i32>(a)) * static_cast<i64>(static_cast<i32>(b)); truncated = static_cast<u32>(p); overflow = (static_cast<i64>(static_cast<i32>(truncated)) != p); }
            else { i32 p = static_cast<i32>(static_cast<i16>(a)) * static_cast<i32>(static_cast<i16>(b)); truncated = static_cast<u16>(p); overflow = (static_cast<i32>(static_cast<i16>(truncated)) != p); }
            writeReg(d.rIdx, sz, truncated);
            state_.setFlag(RFlags::CF, overflow);
            state_.setFlag(RFlags::OF, overflow);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::ImulRImm: {
            mix_.aluOps++;
            u64 src = readReg(d.rmIdx, sz);
            i64 immS = static_cast<i64>(d.imm);
            u64 truncated = 0; bool overflow = false;
            if (sz == 8) { i64 p = 0; overflow = __builtin_mul_overflow(static_cast<i64>(src), immS, &p); truncated = static_cast<u64>(p); }
            else if (sz == 4) { i64 p = static_cast<i64>(static_cast<i32>(src)) * immS; truncated = static_cast<u32>(p); overflow = (static_cast<i64>(static_cast<i32>(truncated)) != p); }
            else { i32 p = static_cast<i32>(static_cast<i16>(src)) * static_cast<i32>(immS); truncated = static_cast<u16>(p); overflow = (static_cast<i32>(static_cast<i16>(truncated)) != p); }
            writeReg(d.rIdx, sz, truncated);
            state_.setFlag(RFlags::CF, overflow);
            state_.setFlag(RFlags::OF, overflow);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::IncDecR: {
            u64 v = readReg(d.rmIdx, sz, hi);
            bool oldCf = state_.flag(RFlags::CF);
            u64 r = (d.subOp == 0 ? (v + 1) : (v - 1)) & sizeMask(sz);
            if (d.subOp == 0) updateFlagsAdd(v, 1, 0, r, sz);
            else updateFlagsSub(v, 1, 0, r, sz);
            state_.setFlag(RFlags::CF, oldCf);
            writeReg(d.rmIdx, sz, r, hi);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::SetccR:
            writeReg(d.rmIdx, 1, evalCondition(d.subOp) ? 1 : 0, hi);
            state_.rip = nextRip;
            return 1;
        case FastOp::CmovccRR:
            if (evalCondition(d.subOp)) writeReg(d.rIdx, sz, readReg(d.rmIdx, sz));
            else if (sz == 4) state_.gpr[d.rIdx] &= 0xFFFFFFFFULL;
            state_.rip = nextRip;
            return 1;
        case FastOp::CdqCqo:
            if (sz == 8) state_.gpr[RDX] = (state_.gpr[RAX] & (1ULL << 63)) ? ~0ULL : 0ULL;
            else state_.gpr[RDX] = (state_.gpr[RAX] & 0x80000000ULL) ? 0xFFFFFFFFULL : 0ULL;
            state_.rip = nextRip;
            return 1;
        case FastOp::XchgRAx: {
            u64 a = readReg(RAX, sz), b = readReg(d.rmIdx, sz);
            writeReg(RAX, sz, b);
            writeReg(d.rmIdx, sz, a);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::XorpsPd:
            mix_.simdOps++;
            state_.xmm[d.rIdx].setLo64(state_.xmm[d.rIdx].lo64() ^ state_.xmm[d.rmIdx].lo64());
            state_.xmm[d.rIdx].setHi64(state_.xmm[d.rIdx].hi64() ^ state_.xmm[d.rmIdx].hi64());
            state_.rip = nextRip;
            return 1;
        case FastOp::MovVecRR: {
            mix_.simdOps++;
            int dst = (d.flags & kDF_SseLoad) ? d.rIdx : d.rmIdx;
            int src = (d.flags & kDF_SseLoad) ? d.rmIdx : d.rIdx;
            state_.xmm[dst] = state_.xmm[src];
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovVecRMem:
            mix_.simdOps++;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), state_.xmm[d.rIdx].bytes, 16, tlbGen)) { fault("MOVVEC read fault"); outOutcome = StepOutcome::Fault; return 1; }
            state_.rip = nextRip;
            return 1;
        case FastOp::MovVecMemR:
            mix_.simdOps++;
            if (!mem_.fastWriteBytesFast(calcDecodedEa(d), state_.xmm[d.rIdx].bytes, 16, tlbGen)) { fault("MOVVEC write fault"); outOutcome = StepOutcome::Fault; return 1; }
            codeGen = mem_.codeGeneration();
            state_.rip = nextRip;
            return 1;
        case FastOp::Cvtsi2SsSd: {
            mix_.simdOps++;
            i64 v = (sz == 8) ? static_cast<i64>(state_.gpr[d.rmIdx]) : static_cast<i64>(static_cast<i32>(state_.gpr[d.rmIdx]));
            if (d.flags & kDF_IsDouble) state_.xmm[d.rIdx].setF64At(0, static_cast<f64>(v));
            else state_.xmm[d.rIdx].setF32At(0, static_cast<f32>(v));
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::CvttSsSd2Si: {
            mix_.simdOps++;
            f64 v = (d.flags & kDF_IsDouble) ? state_.xmm[d.rmIdx].f64At(0) : static_cast<f64>(state_.xmm[d.rmIdx].f32At(0));
            u64 res = 0;
            if (sz == 8) {
                if (!std::isfinite(v) || v >= 9223372036854775808.0 || v < -9223372036854775808.0) res = 0x8000000000000000ULL;
                else res = static_cast<u64>(static_cast<i64>(v));
            } else {
                if (!std::isfinite(v) || v >= 2147483648.0 || v < -2147483648.0) res = 0x80000000ULL;
                else res = static_cast<u32>(static_cast<i32>(v));
            }
            writeReg(d.rIdx, sz, res);
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::UcomiSsSd: {
            mix_.simdOps++;
            f64 a = (d.flags & kDF_IsDouble) ? state_.xmm[d.rIdx].f64At(0) : static_cast<f64>(state_.xmm[d.rIdx].f32At(0));
            f64 b = (d.flags & kDF_IsDouble) ? state_.xmm[d.rmIdx].f64At(0) : static_cast<f64>(state_.xmm[d.rmIdx].f32At(0));
            bool unord = std::isnan(a) || std::isnan(b);
            state_.setFlag(RFlags::OF, false);
            state_.setFlag(RFlags::SF, false);
            state_.setFlag(RFlags::AF, false);
            state_.setFlag(RFlags::ZF, unord || (a == b));
            state_.setFlag(RFlags::PF, unord);
            state_.setFlag(RFlags::CF, unord || (a < b));
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovssSdRR: {
            mix_.simdOps++;
            bool isD = (d.flags & kDF_IsDouble) != 0;
            int dst = (d.flags & kDF_SseLoad) ? d.rIdx : d.rmIdx;
            int src = (d.flags & kDF_SseLoad) ? d.rmIdx : d.rIdx;
            if (isD) state_.xmm[dst].setLo64(state_.xmm[src].lo64());
            else state_.xmm[dst].setU32At(0, state_.xmm[src].u32At(0));
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovssSdRMem: {
            mix_.simdOps++;
            bool isD = (d.flags & kDF_IsDouble) != 0;
            u64 tmp = 0;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), &tmp, isD ? 8 : 4, tlbGen)) { fault("MOVSS/SD read fault"); outOutcome = StepOutcome::Fault; return 1; }
            state_.xmm[d.rIdx] = XmmReg{};
            if (isD) state_.xmm[d.rIdx].setLo64(tmp);
            else state_.xmm[d.rIdx].setU32At(0, static_cast<u32>(tmp));
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::MovssSdMemR: {
            mix_.simdOps++;
            bool isD = (d.flags & kDF_IsDouble) != 0;
            u64 val = isD ? state_.xmm[d.rIdx].lo64() : static_cast<u64>(state_.xmm[d.rIdx].u32At(0));
            if (!mem_.fastWriteBytesFast(calcDecodedEa(d), &val, isD ? 8 : 4, tlbGen)) { fault("MOVSS/SD write fault"); outOutcome = StepOutcome::Fault; return 1; }
            codeGen = mem_.codeGeneration();
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::ArithSsSdRR: {
            mix_.simdOps++;
            if (d.flags & kDF_IsDouble) {
                f64 a = state_.xmm[d.rIdx].f64At(0), b = state_.xmm[d.rmIdx].f64At(0);
                f64 r = (d.subOp == 0x58) ? (a + b) : (d.subOp == 0x59) ? (a * b) : (d.subOp == 0x5C) ? (a - b) : (a / b);
                state_.xmm[d.rIdx].setF64At(0, r);
            } else {
                f32 a = state_.xmm[d.rIdx].f32At(0), b = state_.xmm[d.rmIdx].f32At(0);
                f32 r = (d.subOp == 0x58) ? (a + b) : (d.subOp == 0x59) ? (a * b) : (d.subOp == 0x5C) ? (a - b) : (a / b);
                state_.xmm[d.rIdx].setF32At(0, r);
            }
            state_.rip = nextRip;
            return 1;
        }
        case FastOp::ArithSsSdRMem: {
            mix_.simdOps++;
            bool isD = (d.flags & kDF_IsDouble) != 0;
            u64 tmp = 0;
            if (!mem_.fastReadBytesFast(calcDecodedEa(d), &tmp, isD ? 8 : 4, tlbGen)) { fault("SSE scalar read fault"); outOutcome = StepOutcome::Fault; return 1; }
            if (isD) {
                f64 b; std::memcpy(&b, &tmp, 8);
                f64 a = state_.xmm[d.rIdx].f64At(0);
                state_.xmm[d.rIdx].setF64At(0, (d.subOp == 0x58) ? (a + b) : (d.subOp == 0x59) ? (a * b) : (d.subOp == 0x5C) ? (a - b) : (a / b));
            } else {
                f32 b; std::memcpy(&b, &tmp, 4);
                f32 a = state_.xmm[d.rIdx].f32At(0);
                state_.xmm[d.rIdx].setF32At(0, (d.subOp == 0x58) ? (a + b) : (d.subOp == 0x59) ? (a * b) : (d.subOp == 0x5C) ? (a - b) : (a / b));
            }
            state_.rip = nextRip;
            return 1;
        }
        // --- Peephole-fused 2-instruction super-ops ---
        case FastOp::FusedAluRImmJcc: {
            state_.instructionsExecuted++;
            state_.cycles++;
            mix_.aluOps++; mix_.branchOps++;
            fusedHits_++;
            u64 out = 0; bool wb = false;
            execAlu(d.subOp, readReg(d.rmIdx, sz, hi), d.imm, sz, out, wb);
            if (wb) writeReg(d.rmIdx, sz, out, hi);
            state_.rip = evalCondition(d.cc) ? d.branchTarget : nextRip;
            return 2;
        }
        case FastOp::FusedAluRRJcc: {
            state_.instructionsExecuted++;
            state_.cycles++;
            mix_.aluOps++; mix_.branchOps++;
            fusedHits_++;
            u64 out = 0; bool wb = false;
            if (d.flags & kDF_SrcIsReg) {
                execAlu(d.subOp, readReg(d.rmIdx, sz, hi), readReg(d.rIdx, sz, hi), sz, out, wb);
                if (wb) writeReg(d.rmIdx, sz, out, hi);
            } else {
                execAlu(d.subOp, readReg(d.rIdx, sz, hi), readReg(d.rmIdx, sz, hi), sz, out, wb);
                if (wb) writeReg(d.rIdx, sz, out, hi);
            }
            state_.rip = evalCondition(d.cc) ? d.branchTarget : nextRip;
            return 2;
        }
        case FastOp::FusedTestRRJcc: {
            state_.instructionsExecuted++;
            state_.cycles++;
            mix_.aluOps++; mix_.branchOps++;
            fusedHits_++;
            updateFlagsLogic(readReg(d.rmIdx, sz, hi) & readReg(d.rIdx, sz, hi), sz);
            state_.rip = evalCondition(d.cc) ? d.branchTarget : nextRip;
            return 2;
        }
        case FastOp::FusedIncDecRJcc: {
            state_.instructionsExecuted++;
            state_.cycles++;
            mix_.aluOps++; mix_.branchOps++;
            fusedHits_++;
            u64 v = readReg(d.rmIdx, sz, hi);
            bool oldCf = state_.flag(RFlags::CF);
            u64 r = (d.subOp == 0 ? (v + 1) : (v - 1)) & sizeMask(sz);
            if (d.subOp == 0) updateFlagsAdd(v, 1, 0, r, sz);
            else updateFlagsSub(v, 1, 0, r, sz);
            state_.setFlag(RFlags::CF, oldCf);
            writeReg(d.rmIdx, sz, r, hi);
            state_.rip = evalCondition(d.cc) ? d.branchTarget : nextRip;
            return 2;
        }
        case FastOp::None:
        default:
            break;
    }
    state_.instructionsExecuted--;
    state_.cycles--;
    outOutcome = stepSlow(d.rip);
    return 1;
}

StepOutcome X86_64Cpu::step() {
    if (state_.halted) return StepOutcome::Halted;
    if (state_.faulted) return StepOutcome::Fault;

    const VAddr ripStart = state_.rip;
    if (ripStart >= kHleTrampolineBase) {
        return stepSlow(ripStart);
    }
    if (hasBreakpoints_ && breakpoints_.find(ripStart) != breakpoints_.end()) {
        return StepOutcome::Breakpoint;
    }
    if (decodeCacheEnabled_) {
        ensureDecodeCache();
        u64 tlbGen = mem_.tlbGeneration();
        u64 codeGen = mem_.codeGeneration();
        DecodedInst& slot = (*decodeCache_)[cacheIndex(ripStart)];
        if (slot.rip == ripStart && slot.codeGen == codeGen &&
            slot.kind < FastOp::FusedAluRImmJcc) {
            cacheHits_++;
            if (slot.kind != FastOp::None) {
                StepOutcome out = StepOutcome::Ok;
                execDecoded(slot, tlbGen, codeGen, out);
                return out;
            }
            return stepSlow(ripStart);
        }
        cacheMisses_++;
        if (tryPopulateCache(ripStart, codeGen, tlbGen, slot, /*allowFusion=*/false)) {
            StepOutcome out = StepOutcome::Ok;
            execDecoded(slot, tlbGen, codeGen, out);
            return out;
        }
    }
    return stepSlow(ripStart);
}

StepOutcome X86_64Cpu::stepSlow(VAddr ripStart) {
    // Intercept HLE trampoline calls cleanly before decoding
    if (ripStart == kExitSentinelAddr) {
        state_.halted = true;
        return StepOutcome::Halted;
    }
    if (ripStart >= kHleTrampolineBase && ripStart < kHleTrampolineBase + kHleTrampolineSize) {
        if (hleDispatcher_) {
            if (!hleDispatcher_(ripStart, state_)) {
                fault("Unregistered HLE thunk at " + toHex(ripStart));
                return StepOutcome::Fault;
            }
            if (state_.halted) {
                state_.instructionsExecuted++;
                mix_.hleCalls++;
                return StepOutcome::Halted;
            }
            if (state_.faulted) {
                mix_.hleCalls++;
                return StepOutcome::Fault;
            }
            // Simulate RET from the HLE thunk
            u64 retAddr = 0;
            if (!pop64(retAddr)) {
                fault("Stack underflow returning from HLE call");
                return StepOutcome::Fault;
            }
            state_.rip = retAddr;
            state_.instructionsExecuted++;
            state_.cycles += 4;
            mix_.hleCalls++;
            return StepOutcome::HleCall;
        }
    }

    if (hasBreakpoints_ && breakpoints_.find(ripStart) != breakpoints_.end()) {
        return StepOutcome::Breakpoint;
    }

    u8 codeBuf[15];
    const u8* code = codeBuf;
    std::size_t avail = 0;
    const u64 pageIdx = ripStart >> 12;
    const u64 pageOff = ripStart & kPageMask;
    u8* fastPage = mem_.tlbLookup(pageIdx);
    if (fastPage && pageOff + 15 <= kPageSize) {
        code = fastPage + pageOff;
        avail = 15;
    } else {
        avail = mem_.readUpTo(ripStart, codeBuf, sizeof(codeBuf));
    }
    if (avail == 0) {
        fault("Instruction fetch failed at unmapped address " + toHex(ripStart));
        return StepOutcome::Fault;
    }

    // Parse legacy + REX prefixes
    std::size_t pos = 0;
    bool op66 = false, addr32 = false, repF3 = false, repF2 = false;
    u8 segOverride = 0;
    bool rex = false, rexW = false, rexR = false, rexX = false, rexB = false;

    // Fast O(1) prefix classification lookup table (avoids 8 chained comparisons per instruction)
    static constexpr bool kLegacyPrefix[256] = {
        /*00*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*10*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*20*/0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,0, // 0x26 ES, 0x2E CS
        /*30*/0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,0, // 0x36 SS, 0x3E DS
        /*40*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*50*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*60*/0,0,0,0,1,1,1,1,0,0,0,0,0,0,0,0, // 0x64 FS, 0x65 GS, 0x66 OpSize, 0x67 AddrSize
        /*70*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*80*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*90*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*A0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*B0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*C0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*D0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*E0*/0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        /*F0*/1,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0, // 0xF0 LOCK, 0xF2 REPNE, 0xF3 REP
    };
    while (pos < avail && kLegacyPrefix[code[pos]]) {
        u8 b = code[pos++];
        if (b == 0x66) op66 = true;
        else if (b == 0x67) addr32 = true;
        else if (b == 0xF3) repF3 = true;
        else if (b == 0xF2) repF2 = true;
        else if (b == 0x64 || b == 0x65) segOverride = b;
    }
    if (pos < avail && code[pos] >= 0x40 && code[pos] <= 0x4F) {
        u8 r = code[pos++];
        rex = true;
        rexW = (r & 0x8) != 0;
        rexR = (r & 0x4) != 0;
        rexX = (r & 0x2) != 0;
        rexB = (r & 0x1) != 0;
    }

    if (pos >= avail) {
        fault("Instruction consists only of prefixes");
        return StepOutcome::Fault;
    }

    u8 op = code[pos++];
    int opSize = rexW ? 8 : (op66 ? 2 : 4);
    state_.instructionsExecuted++;
    state_.cycles += 1;

    // Two-byte opcode escape
    if (op == 0x0F) {
        return execTwoByte(code, avail, pos, rex, rexR, rexX, rexB, rexW, op66, repF3, repF2, addr32, segOverride, ripStart);
    }

    // AMD Jaguar AVX1 VEX prefix decoder (0xC5 2-byte VEX, 0xC4 3-byte VEX)
    if (!rex && (op == 0xC4 || op == 0xC5)) {
        bool vR = false, vX = false, vB = false, vW = false, vL = false;
        u8 mmmmm = 1, vvvv = 0, pp = 0;
        if (op == 0xC5) {
            if (pos >= avail) { fault("Truncated VEX2"); return StepOutcome::Fault; }
            u8 b1 = code[pos++];
            vR = ((b1 & 0x80u) == 0);
            vvvv = static_cast<u8>((~b1 >> 3) & 0xFu);
            vL = ((b1 & 0x04u) != 0);
            pp = static_cast<u8>(b1 & 0x03u);
        } else {
            if (pos + 2 > avail) { fault("Truncated VEX3"); return StepOutcome::Fault; }
            u8 b1 = code[pos++];
            u8 b2 = code[pos++];
            vR = ((b1 & 0x80u) == 0);
            vX = ((b1 & 0x40u) == 0);
            vB = ((b1 & 0x20u) == 0);
            mmmmm = static_cast<u8>(b1 & 0x1Fu);
            vW = ((b2 & 0x80u) != 0);
            vvvv = static_cast<u8>((~b2 >> 3) & 0xFu);
            vL = ((b2 & 0x04u) != 0);
            pp = static_cast<u8>(b2 & 0x03u);
        }
        (void)vW;
        if (pos >= avail) { fault("Truncated VEX opcode"); return StepOutcome::Fault; }
        u8 vop = code[pos++];
        mix_.simdOps++;
        // VZEROUPPER / VZEROALL
        if (mmmmm == 1 && vop == 0x77) {
            for (u32 i = 0; i < 16; ++i) {
                state_.ymmHi[i] = XmmReg{};
                if (vL) state_.xmm[i] = XmmReg{};
            }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        if (mmmmm == 1) {
            ModRM m{};
            if (!decodeModRM(code, avail, pos, vB, vX, addr32, segOverride, m, ripStart)) {
                fault("Bad VEX ModRM"); return StepOutcome::Fault;
            }
            u8 dst = static_cast<u8>(m.reg | (vR ? 8 : 0));
            u8 rmIdx = static_cast<u8>(m.rm | (vB ? 8 : 0));
            auto loadVec = [&](XmmReg& lo, XmmReg& hi) -> bool {
                if (m.mod == 3) {
                    lo = state_.xmm[rmIdx];
                    hi = vL ? state_.ymmHi[rmIdx] : XmmReg{};
                    return true;
                }
                if (!mem_.fastReadBytes(m.ea, lo.bytes, 16)) return false;
                if (vL) return mem_.fastReadBytes(m.ea + 16, hi.bytes, 16);
                hi = XmmReg{};
                return true;
            };
            auto storeVec = [&](const XmmReg& lo, const XmmReg& hi) -> bool {
                if (m.mod == 3) {
                    state_.xmm[rmIdx] = lo;
                    state_.ymmHi[rmIdx] = vL ? hi : XmmReg{};
                    return true;
                }
                if (!mem_.fastWriteBytes(m.ea, lo.bytes, 16)) return false;
                if (vL) return mem_.fastWriteBytes(m.ea + 16, hi.bytes, 16);
                return true;
            };

            XmmReg srcLo{}, srcHi{};
            // VMOVAPS/UPS/DQA/DQU load/store
            if (vop == 0x28 || vop == 0x10 || vop == 0x6F) {
                if (!loadVec(srcLo, srcHi)) { fault("VEX VMOV read fault"); return StepOutcome::Fault; }
                state_.xmm[dst] = srcLo;
                state_.ymmHi[dst] = vL ? srcHi : XmmReg{};
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            }
            if (vop == 0x29 || vop == 0x11 || vop == 0x7F) {
                if (!storeVec(state_.xmm[dst], state_.ymmHi[dst])) { fault("VEX VMOV write fault"); return StepOutcome::Fault; }
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            }
            // VADD/VSUB/VMUL/VDIV/VMIN/VMAX/VAND/VOR/VXOR (packed PS/PD + scalar SS/SD)
            if (vop == 0x58 || vop == 0x5C || vop == 0x59 || vop == 0x5E ||
                vop == 0x5D || vop == 0x5F || vop == 0x54 || vop == 0x56 || vop == 0x57) {
                if (!loadVec(srcLo, srcHi)) { fault("VEX ALU read fault"); return StepOutcome::Fault; }
                const XmmReg aLo = state_.xmm[vvvv];
                const XmmReg aHi = vL ? state_.ymmHi[vvvv] : XmmReg{};
                XmmReg outLo{}, outHi{};
                auto applyBitwise = [&](const XmmReg& x, const XmmReg& y) -> XmmReg {
                    XmmReg r{};
                    u64 xl = x.lo64(), xh = x.hi64(), yl = y.lo64(), yh = y.hi64();
                    if (vop == 0x54) { r.setLo64(xl & yl); r.setHi64(xh & yh); }
                    else if (vop == 0x56) { r.setLo64(xl | yl); r.setHi64(xh | yh); }
                    else { r.setLo64(xl ^ yl); r.setHi64(xh ^ yh); }
                    return r;
                };
                const bool daz = (state_.mxcsr & 0x0040u) != 0;
                const bool ftz = (state_.mxcsr & 0x8000u) != 0;
                const bool isMinMax = (vop == 0x5D || vop == 0x5F);
                auto applyF32 = [&](f32 a, f32 b) -> f32 {
                    if (daz) [[unlikely]] { a = flushSubnormalF32(a); b = flushSubnormalF32(b); }
                    f32 r = a;
                    switch (vop) {
                        case 0x58: r = a + b; break;
                        case 0x5C: r = a - b; break;
                        case 0x59: r = a * b; break;
                        case 0x5E: r = a / b; break;
                        case 0x5D: r = a < b ? a : b; break;
                        case 0x5F: r = a > b ? a : b; break;
                        default: break;
                    }
                    if (ftz && !isMinMax) [[unlikely]] r = flushSubnormalF32(r);
                    return r;
                };
                auto applyF64 = [&](f64 a, f64 b) -> f64 {
                    if (daz) [[unlikely]] { a = flushSubnormalF64(a); b = flushSubnormalF64(b); }
                    f64 r = a;
                    switch (vop) {
                        case 0x58: r = a + b; break;
                        case 0x5C: r = a - b; break;
                        case 0x59: r = a * b; break;
                        case 0x5E: r = a / b; break;
                        case 0x5D: r = a < b ? a : b; break;
                        case 0x5F: r = a > b ? a : b; break;
                        default: break;
                    }
                    if (ftz && !isMinMax) [[unlikely]] r = flushSubnormalF64(r);
                    return r;
                };
                if (vop == 0x54 || vop == 0x56 || vop == 0x57) {
                    outLo = applyBitwise(aLo, srcLo);
                    if (vL) outHi = applyBitwise(aHi, srcHi);
                } else if (pp == 2) { // scalar SS
                    outLo = aLo;
                    outLo.setF32At(0, applyF32(aLo.f32At(0), srcLo.f32At(0)));
                } else if (pp == 3) { // scalar SD
                    outLo = aLo;
                    outLo.setF64At(0, applyF64(aLo.f64At(0), srcLo.f64At(0)));
                } else if (pp == 1) { // packed PD
                    for (int k = 0; k < 2; ++k) outLo.setF64At(k, applyF64(aLo.f64At(k), srcLo.f64At(k)));
                    if (vL) for (int k = 0; k < 2; ++k) outHi.setF64At(k, applyF64(aHi.f64At(k), srcHi.f64At(k)));
                } else { // packed PS
                    for (int k = 0; k < 4; ++k) outLo.setF32At(k, applyF32(aLo.f32At(k), srcLo.f32At(k)));
                    if (vL) for (int k = 0; k < 4; ++k) outHi.setF32At(k, applyF32(aHi.f32At(k), srcHi.f32At(k)));
                }
                state_.xmm[dst] = outLo;
                state_.ymmHi[dst] = vL ? outHi : XmmReg{};
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            }
        }
        fault("Unsupported VEX/AVX instruction");
        return StepOutcome::Fault;
    }

    // ---- Fast single-byte ops ----
    switch (op) {
        case 0x90: // NOP (or xchg r8d, eax if REX.B without F3 PAUSE)
            if (rexB && !repF3) {
                u32 tmp = static_cast<u32>(state_.gpr[RAX]);
                state_.gpr[RAX] = static_cast<u32>(state_.gpr[R8]);
                state_.gpr[R8] = tmp;
            }
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        case 0xF4: // HLT
            state_.halted = true;
            state_.rip = ripStart + pos;
            return StepOutcome::Halted;
        case 0xCC: // INT3
            state_.rip = ripStart + pos;
            return StepOutcome::Breakpoint;
        case 0xF8: state_.setFlag(RFlags::CF, false); state_.rip = ripStart + pos; return StepOutcome::Ok;
        case 0xF9: state_.setFlag(RFlags::CF, true);  state_.rip = ripStart + pos; return StepOutcome::Ok;
        case 0xFC: state_.setFlag(RFlags::DF, false); state_.rip = ripStart + pos; return StepOutcome::Ok;
        case 0xFD: state_.setFlag(RFlags::DF, true);  state_.rip = ripStart + pos; return StepOutcome::Ok;
        case 0xC3: { // RET
            u64 target = 0;
            if (!pop64(target)) { fault("RET stack underflow"); return StepOutcome::Fault; }
            state_.rip = target;
            return StepOutcome::Ok;
        }
        case 0xC2: { // RET imm16
            bool ok = false;
            u64 imm = readImm(code, avail, pos, 2, ok);
            if (!ok) { fault("Truncated RET imm16"); return StepOutcome::Fault; }
            u64 target = 0;
            if (!pop64(target)) { fault("RET stack underflow"); return StepOutcome::Fault; }
            state_.gpr[RSP] += imm;
            state_.rip = target;
            return StepOutcome::Ok;
        }
        case 0xC9: { // LEAVE
            state_.gpr[RSP] = state_.gpr[RBP];
            u64 savedRbp = 0;
            if (!pop64(savedRbp)) { fault("LEAVE stack underflow"); return StepOutcome::Fault; }
            state_.gpr[RBP] = savedRbp;
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        case 0x98: { // CBW / CWDE / CDQE
            if (rexW) state_.gpr[RAX] = static_cast<u64>(static_cast<i32>(state_.gpr[RAX]));
            else if (op66) state_.gpr[RAX] = (state_.gpr[RAX] & ~0xFFFFULL) | (static_cast<u16>(static_cast<i8>(state_.gpr[RAX])));
            else state_.gpr[RAX] = static_cast<u32>(static_cast<i16>(state_.gpr[RAX]));
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        case 0x99: { // CWD / CDQ / CQO
            if (rexW) state_.gpr[RDX] = (state_.gpr[RAX] & (1ULL << 63)) ? ~0ULL : 0ULL;
            else if (op66) state_.gpr[RDX] = (state_.gpr[RDX] & ~0xFFFFULL) | ((state_.gpr[RAX] & 0x8000ULL) ? 0xFFFFULL : 0ULL);
            else state_.gpr[RDX] = (state_.gpr[RAX] & 0x80000000ULL) ? 0xFFFFFFFFULL : 0ULL;
            state_.rip = ripStart + pos;
            return StepOutcome::Ok;
        }
        default: break;
    }

    // PUSH r64 (0x50..0x57)
    if (op >= 0x50 && op <= 0x57) {
        int reg = (op - 0x50) | (rexB ? 8 : 0);
        if (!push64(state_.gpr[reg])) { fault("PUSH stack fault"); return StepOutcome::Fault; }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }
    // POP r64 (0x58..0x5F)
    if (op >= 0x58 && op <= 0x5F) {
        int reg = (op - 0x58) | (rexB ? 8 : 0);
        u64 val = 0;
        if (!pop64(val)) { fault("POP stack fault"); return StepOutcome::Fault; }
        state_.gpr[reg] = val;
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // PUSH imm32 / imm8 (0x68 / 0x6A)
    if (op == 0x68 || op == 0x6A) {
        int immSz = (op == 0x6A) ? 1 : 4;
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) { fault("Truncated PUSH imm"); return StepOutcome::Fault; }
        if (!push64(static_cast<u64>(signExtend(imm, immSz)))) { fault("PUSH imm fault"); return StepOutcome::Fault; }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOV r8, imm8 (0xB0..0xB7)
    if (op >= 0xB0 && op <= 0xB7) {
        bool ok = false;
        u64 imm = readImm(code, avail, pos, 1, ok);
        if (!ok) { fault("Truncated MOV r8, imm8"); return StepOutcome::Fault; }
        writeReg((op - 0xB0) | (rexB ? 8 : 0), 1, imm, !rex);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }
    // MOV r, imm (0xB8..0xBF)
    if (op >= 0xB8 && op <= 0xBF) {
        bool ok = false;
        u64 imm = readImm(code, avail, pos, opSize, ok);
        if (!ok) { fault("Truncated MOV r, imm"); return StepOutcome::Fault; }
        writeReg((op - 0xB8) | (rexB ? 8 : 0), opSize, imm);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // XCHG rAX, r (0x91..0x97)
    if (op >= 0x91 && op <= 0x97) {
        int reg = (op - 0x90) | (rexB ? 8 : 0);
        u64 a = readReg(RAX, opSize);
        u64 b = readReg(reg, opSize);
        writeReg(RAX, opSize, b);
        writeReg(reg, opSize, a);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Short Jcc (0x70..0x7F)
    if (op >= 0x70 && op <= 0x7F) {
        mix_.branchOps++;
        bool ok = false;
        i8 disp = static_cast<i8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated Jcc rel8"); return StepOutcome::Fault; }
        VAddr next = ripStart + pos;
        state_.rip = evalCondition(op & 0xF) ? static_cast<VAddr>(static_cast<i64>(next) + disp) : next;
        return StepOutcome::Ok;
    }

    // JMP rel8 (0xEB), JMP rel32 (0xE9), CALL rel32 (0xE8)
    if (op == 0xEB) {
        mix_.branchOps++;
        bool ok = false;
        i8 disp = static_cast<i8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated JMP rel8"); return StepOutcome::Fault; }
        state_.rip = static_cast<VAddr>(static_cast<i64>(ripStart + pos) + disp);
        return StepOutcome::Ok;
    }
    if (op == 0xE9 || op == 0xE8) {
        mix_.branchOps++;
        bool ok = false;
        i32 disp = static_cast<i32>(readImm(code, avail, pos, 4, ok));
        if (!ok) { fault("Truncated JMP/CALL rel32"); return StepOutcome::Fault; }
        VAddr next = ripStart + pos;
        if (op == 0xE8) {
            if (!push64(next)) { fault("CALL stack fault"); return StepOutcome::Fault; }
        }
        state_.rip = static_cast<VAddr>(static_cast<i64>(next) + disp);
        return StepOutcome::Ok;
    }

    // LOOP / JRCXZ (0xE0..0xE3)
    if (op >= 0xE0 && op <= 0xE3) {
        bool ok = false;
        i8 disp = static_cast<i8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated LOOP"); return StepOutcome::Fault; }
        VAddr next = ripStart + pos;
        bool take = false;
        if (op == 0xE3) {
            take = (addr32 ? (state_.gpr[RCX] & 0xFFFFFFFFULL) : state_.gpr[RCX]) == 0;
        } else {
            state_.gpr[RCX]--;
            bool nz = state_.gpr[RCX] != 0;
            if (op == 0xE2) take = nz;
            else if (op == 0xE1) take = nz && state_.flag(RFlags::ZF);
            else take = nz && !state_.flag(RFlags::ZF);
        }
        state_.rip = take ? static_cast<VAddr>(static_cast<i64>(next) + disp) : next;
        return StepOutcome::Ok;
    }

    // ALU r/m, r and r, r/m and AL/rAX, imm (0x00..0x3D)
    if (op <= 0x3D && (op & 0x07) <= 5) {
        mix_.aluOps++;
        u8 aluOp = (op >> 3) & 7;
        u8 sub = op & 7;
        if (sub <= 3) {
            int sz = (sub & 1) ? opSize : 1;
            bool hiByte = (!rex && sz == 1);
            ModRM m{};
            if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
                fault("Bad ALU ModRM"); return StepOutcome::Fault;
            }
            if (m.hasEa) mix_.memOps++;
            int rIdx = m.reg | (rexR ? 8 : 0);
            int rmIdx = m.rm | (rexB ? 8 : 0);
            bool ok = false;
            u64 out = 0; bool wb = false;
            if (sub < 2) {
                u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
                if (!ok) { fault("ALU read fault"); return StepOutcome::Fault; }
                u64 src = readReg(rIdx, sz, hiByte);
                execAlu(aluOp, dst, src, sz, out, wb);
                if (wb && !writeRm(m.mod, rmIdx, m.ea, sz, out, hiByte)) { fault("ALU write fault"); return StepOutcome::Fault; }
            } else {
                u64 src = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
                if (!ok) { fault("ALU read fault"); return StepOutcome::Fault; }
                u64 dst = readReg(rIdx, sz, hiByte);
                execAlu(aluOp, dst, src, sz, out, wb);
                if (wb) writeReg(rIdx, sz, out, hiByte);
            }
        } else {
            int sz = (sub == 5) ? opSize : 1;
            int immSz = (sz == 8) ? 4 : sz;
            bool ok = false;
            u64 imm = readImm(code, avail, pos, immSz, ok);
            if (!ok) { fault("Truncated ALU imm"); return StepOutcome::Fault; }
            if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
            u64 out = 0; bool wb = false;
            execAlu(aluOp, readReg(RAX, sz), imm, sz, out, wb);
            if (wb) writeReg(RAX, sz, out);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Immediate ALU group 1 (0x80, 0x81, 0x83)
    if (op == 0x80 || op == 0x81 || op == 0x83) {
        mix_.aluOps++;
        int sz = (op == 0x80) ? 1 : opSize;
        bool hiByte = (!rex && sz == 1);
        int immSz = (op == 0x81) ? (opSize == 8 ? 4 : opSize) : 1;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, immSz)) {
            fault("Bad GRP1 ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) { fault("Truncated GRP1 imm"); return StepOutcome::Fault; }
        if (immSz < sz) imm = static_cast<u64>(signExtend(imm, immSz));
        int rmIdx = m.rm | (rexB ? 8 : 0);
        u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
        if (!ok) { fault("GRP1 read fault"); return StepOutcome::Fault; }
        u64 out = 0; bool wb = false;
        execAlu(m.reg, dst, imm, sz, out, wb);
        if (wb && !writeRm(m.mod, rmIdx, m.ea, sz, out, hiByte)) { fault("GRP1 write fault"); return StepOutcome::Fault; }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // TEST (0x84/0x85/0xA8/0xA9)
    if (op == 0x84 || op == 0x85) {
        mix_.aluOps++;
        int sz = (op == 0x85) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad TEST ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 a = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, sz, ok, hiByte);
        if (!ok) { fault("TEST read fault"); return StepOutcome::Fault; }
        updateFlagsLogic(a & readReg(m.reg | (rexR ? 8 : 0), sz, hiByte), sz);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }
    if (op == 0xA8 || op == 0xA9) {
        int sz = (op == 0xA9) ? opSize : 1;
        int immSz = (sz == 8) ? 4 : sz;
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) { fault("Truncated TEST imm"); return StepOutcome::Fault; }
        if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
        updateFlagsLogic(readReg(RAX, sz) & imm, sz);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // XCHG r/m, r (0x86/0x87)
    if (op == 0x86 || op == 0x87) {
        int sz = (op == 0x87) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad XCHG ModRM"); return StepOutcome::Fault;
        }
        int rIdx = m.reg | (rexR ? 8 : 0);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        bool ok = false;
        u64 a = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
        if (!ok) { fault("XCHG read fault"); return StepOutcome::Fault; }
        u64 b = readReg(rIdx, sz, hiByte);
        if (!writeRm(m.mod, rmIdx, m.ea, sz, b, hiByte)) { fault("XCHG write fault"); return StepOutcome::Fault; }
        writeReg(rIdx, sz, a, hiByte);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOV r/m, r and r, r/m (0x88..0x8B)
    if (op >= 0x88 && op <= 0x8B) {
        int sz = (op & 1) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOV ModRM"); return StepOutcome::Fault;
        }
        if (m.hasEa) mix_.memOps++;
        int rIdx = m.reg | (rexR ? 8 : 0);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        if (op < 0x8A) {
            if (!writeRm(m.mod, rmIdx, m.ea, sz, readReg(rIdx, sz, hiByte), hiByte)) { fault("MOV write fault"); return StepOutcome::Fault; }
        } else {
            bool ok = false;
            u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
            if (!ok) { fault("MOV read fault"); return StepOutcome::Fault; }
            writeReg(rIdx, sz, v, hiByte);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOV r/m, imm (0xC6 / 0xC7)
    if (op == 0xC6 || op == 0xC7) {
        int sz = (op == 0xC7) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        int immSz = (sz == 8) ? 4 : sz;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, immSz)) {
            fault("Bad MOV imm ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) { fault("Truncated MOV imm"); return StepOutcome::Fault; }
        if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
        if (!writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, sz, imm, hiByte)) { fault("MOV imm write fault"); return StepOutcome::Fault; }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // LEA (0x8D)
    if (op == 0x8D) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad LEA ModRM"); return StepOutcome::Fault;
        }
        writeReg(m.reg | (rexR ? 8 : 0), opSize, m.ea);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOVSXD (0x63)
    if (op == 0x63) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOVSXD ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, 4, ok);
        if (!ok) { fault("MOVSXD read fault"); return StepOutcome::Fault; }
        writeReg(m.reg | (rexR ? 8 : 0), opSize, static_cast<u64>(static_cast<i32>(src)));
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // IMUL r, r/m, imm (0x69 / 0x6B)
    if (op == 0x69 || op == 0x6B) {
        mix_.aluOps++;
        int immSz = (op == 0x6B) ? 1 : (opSize == 8 ? 4 : opSize);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, immSz)) {
            fault("Bad IMUL imm ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) { fault("Truncated IMUL imm"); return StepOutcome::Fault; }
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, opSize, ok);
        if (!ok) { fault("IMUL imm read fault"); return StepOutcome::Fault; }
        i64 immS = signExtend(imm, immSz);
        u64 truncated = 0;
        bool overflow = false;
        if (opSize == 8) {
            i64 prod = 0;
            overflow = __builtin_mul_overflow(static_cast<i64>(src), immS, &prod);
            truncated = static_cast<u64>(prod);
        } else if (opSize == 4) {
            i64 prod = static_cast<i64>(static_cast<i32>(src)) * immS;
            truncated = static_cast<u32>(prod);
            overflow = (static_cast<i64>(static_cast<i32>(truncated)) != prod);
        } else {
            i32 prod = static_cast<i32>(static_cast<i16>(src)) * static_cast<i32>(immS);
            truncated = static_cast<u16>(prod);
            overflow = (static_cast<i32>(static_cast<i16>(truncated)) != prod);
        }
        writeReg(m.reg | (rexR ? 8 : 0), opSize, truncated);
        state_.setFlag(RFlags::CF, overflow);
        state_.setFlag(RFlags::OF, overflow);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Shifts / Rotates (0xC0/C1/D0/D1/D2/D3)
    if (op == 0xC0 || op == 0xC1 || op == 0xD0 || op == 0xD1 || op == 0xD2 || op == 0xD3) {
        mix_.aluOps++;
        int sz = (op & 1) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        bool hasImm = (op == 0xC0 || op == 0xC1);
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, hasImm ? 1 : 0)) {
            fault("Bad Shift ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 count = 1;
        if (hasImm) {
            count = readImm(code, avail, pos, 1, ok);
            if (!ok) { fault("Truncated Shift imm8"); return StepOutcome::Fault; }
        } else if (op == 0xD2 || op == 0xD3) {
            count = state_.gpr[RCX] & 0xFFu;
        }
        int bits = sz * 8;
        count &= (sz == 8 ? 63u : 31u);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
        if (!ok) { fault("Shift read fault"); return StepOutcome::Fault; }
        u64 mask = sizeMask(sz);
        u64 res = v;
        if (count > 0) {
            switch (m.reg) {
                case 0: { // ROL
                    u64 c = count % static_cast<u64>(bits);
                    res = (c == 0) ? (v & mask) : (((v << c) | (v >> (static_cast<u64>(bits) - c))) & mask);
                    state_.setFlag(RFlags::CF, (res & 1) != 0);
                    break;
                }
                case 1: { // ROR
                    u64 c = count % static_cast<u64>(bits);
                    res = (c == 0) ? (v & mask) : (((v >> c) | (v << (static_cast<u64>(bits) - c))) & mask);
                    state_.setFlag(RFlags::CF, (res & signBit(sz)) != 0);
                    break;
                }
                case 4: // SHL
                case 6: {
                    bool cf = count <= static_cast<u64>(bits) && (((v >> (bits - count)) & 1) != 0);
                    res = count < static_cast<u64>(bits) ? ((v << count) & mask) : 0ULL;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                    break;
                }
                case 5: { // SHR
                    bool cf = count <= static_cast<u64>(bits) && (((v >> (count - 1)) & 1) != 0);
                    res = count < static_cast<u64>(bits) ? ((v & mask) >> count) : 0ULL;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                    break;
                }
                case 7: { // SAR
                    i64 sv = signExtend(v, sz);
                    u64 cClamp = std::min<u64>(count, static_cast<u64>(bits - 1));
                    bool cf = ((static_cast<u64>(sv) >> (count <= static_cast<u64>(bits) ? (count - 1) : static_cast<u64>(bits - 1))) & 1) != 0;
                    res = static_cast<u64>(sv >> cClamp) & mask;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                    break;
                }
                default: break;
            }
            if (!writeRm(m.mod, rmIdx, m.ea, sz, res, hiByte)) { fault("Shift write fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Group 3 (0xF6 / 0xF7): TEST, NOT, NEG, MUL, IMUL, DIV, IDIV
    if (op == 0xF6 || op == 0xF7) {
        int sz = (op == 0xF7) ? opSize : 1;
        bool hiByte = (!rex && sz == 1);
        // Peek ModRM reg field to know if imm follows (reg==0 or 1 => TEST)
        if (pos >= avail) { fault("Truncated GRP3"); return StepOutcome::Fault; }
        u8 regField = (code[pos] >> 3) & 7;
        std::size_t immSz = (regField == 0 || regField == 1) ? static_cast<std::size_t>(sz == 8 ? 4 : sz) : 0;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, immSz)) {
            fault("Bad GRP3 ModRM"); return StepOutcome::Fault;
        }
        int rmIdx = m.rm | (rexB ? 8 : 0);
        bool ok = false;
        u64 val = readRm(m.mod, rmIdx, m.ea, sz, ok, hiByte);
        if (!ok) { fault("GRP3 read fault"); return StepOutcome::Fault; }
        u64 mask = sizeMask(sz);
        switch (m.reg) {
            case 0:
            case 1: { // TEST r/m, imm
                u64 imm = readImm(code, avail, pos, static_cast<int>(immSz), ok);
                if (!ok) { fault("Truncated GRP3 TEST imm"); return StepOutcome::Fault; }
                if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
                updateFlagsLogic(val & imm, sz);
                break;
            }
            case 2: // NOT
                if (!writeRm(m.mod, rmIdx, m.ea, sz, (~val) & mask, hiByte)) { fault("NOT write fault"); return StepOutcome::Fault; }
                break;
            case 3: { // NEG
                u64 res = (0ULL - val) & mask;
                updateFlagsSub(0, val, 0, res, sz);
                state_.setFlag(RFlags::CF, val != 0);
                if (!writeRm(m.mod, rmIdx, m.ea, sz, res, hiByte)) { fault("NEG write fault"); return StepOutcome::Fault; }
                break;
            }
            case 4: { // MUL
                if (sz == 1) {
                    u16 r = static_cast<u16>(state_.gpr[RAX] & 0xFFu) * static_cast<u16>(val & 0xFFu);
                    state_.gpr[RAX] = (state_.gpr[RAX] & ~0xFFFFULL) | r;
                } else if (sz == 4) {
                    u64 r = (state_.gpr[RAX] & 0xFFFFFFFFULL) * (val & 0xFFFFFFFFULL);
                    state_.gpr[RAX] = r & 0xFFFFFFFFULL;
                    state_.gpr[RDX] = r >> 32;
                } else if (sz == 8) {
                    unsigned __int128 r = static_cast<unsigned __int128>(state_.gpr[RAX]) * static_cast<unsigned __int128>(val);
                    state_.gpr[RAX] = static_cast<u64>(r);
                    state_.gpr[RDX] = static_cast<u64>(r >> 64);
                } else {
                    u32 r = static_cast<u32>(state_.gpr[RAX] & 0xFFFFu) * static_cast<u32>(val & 0xFFFFu);
                    writeReg(RAX, 2, r & 0xFFFFu);
                    writeReg(RDX, 2, r >> 16);
                }
                break;
            }
            case 5: { // IMUL
                if (sz == 8) {
                    __int128 r = static_cast<__int128>(static_cast<i64>(state_.gpr[RAX])) * static_cast<__int128>(static_cast<i64>(val));
                    state_.gpr[RAX] = static_cast<u64>(r);
                    state_.gpr[RDX] = static_cast<u64>(r >> 64);
                } else if (sz == 4) {
                    i64 r = static_cast<i64>(static_cast<i32>(state_.gpr[RAX])) * static_cast<i64>(static_cast<i32>(val));
                    state_.gpr[RAX] = static_cast<u32>(r);
                    state_.gpr[RDX] = static_cast<u32>(static_cast<u64>(r) >> 32);
                } else if (sz == 2) {
                    i32 r = static_cast<i32>(static_cast<i16>(state_.gpr[RAX])) * static_cast<i32>(static_cast<i16>(val));
                    writeReg(RAX, 2, r & 0xFFFFu);
                    writeReg(RDX, 2, static_cast<u32>(r) >> 16);
                } else {
                    i16 r = static_cast<i16>(static_cast<i8>(state_.gpr[RAX])) * static_cast<i16>(static_cast<i8>(val));
                    writeReg(RAX, 2, static_cast<u16>(r));
                }
                break;
            }
            case 6: { // DIV
                if (val == 0) { fault("Integer divide by zero (#DE)"); return StepOutcome::Fault; }
                if (sz == 8) {
                    if (state_.gpr[RDX] >= val) { fault("Integer divide overflow (#DE)"); return StepOutcome::Fault; }
                    unsigned __int128 num = (static_cast<unsigned __int128>(state_.gpr[RDX]) << 64) | state_.gpr[RAX];
                    state_.gpr[RAX] = static_cast<u64>(num / val);
                    state_.gpr[RDX] = static_cast<u64>(num % val);
                } else if (sz == 4) {
                    u64 hi = state_.gpr[RDX] & 0xFFFFFFFFULL;
                    if (hi >= val) { fault("Integer divide overflow (#DE)"); return StepOutcome::Fault; }
                    u64 num = (hi << 32) | (state_.gpr[RAX] & 0xFFFFFFFFULL);
                    state_.gpr[RAX] = static_cast<u32>(num / val);
                    state_.gpr[RDX] = static_cast<u32>(num % val);
                } else if (sz == 2) {
                    u32 hi = static_cast<u32>(state_.gpr[RDX] & 0xFFFFu);
                    if (hi >= val) { fault("Integer divide overflow (#DE)"); return StepOutcome::Fault; }
                    u32 num = (hi << 16) | static_cast<u32>(state_.gpr[RAX] & 0xFFFFu);
                    writeReg(RAX, 2, num / val);
                    writeReg(RDX, 2, num % val);
                } else {
                    u16 num = static_cast<u16>(state_.gpr[RAX] & 0xFFFFu);
                    if ((num / val) > 0xFFu) { fault("Integer divide overflow (#DE)"); return StepOutcome::Fault; }
                    writeReg(RAX, 2, ((num % val) << 8) | ((num / val) & 0xFFu));
                }
                break;
            }
            case 7: { // IDIV
                if (val == 0) { fault("Signed divide by zero (#DE)"); return StepOutcome::Fault; }
                if (sz == 8) {
                    __int128 num = (static_cast<__int128>(static_cast<i64>(state_.gpr[RDX])) << 64) | state_.gpr[RAX];
                    i64 den = static_cast<i64>(val);
                    __int128 i64Min = static_cast<__int128>(std::numeric_limits<i64>::min());
                    __int128 i64Max = static_cast<__int128>(std::numeric_limits<i64>::max());
                    // Guard host SIGFPE: INT128_MIN / -1 or quotient outside [INT64_MIN, INT64_MAX]
                    __int128 i128Min = static_cast<__int128>(static_cast<unsigned __int128>(1) << 127);
                    if (den == -1 && num == i128Min) {
                        fault("Signed divide overflow (#DE)"); return StepOutcome::Fault;
                    }
                    __int128 q = num / den;
                    if (q < i64Min || q > i64Max) {
                        fault("Signed divide overflow (#DE)"); return StepOutcome::Fault;
                    }
                    state_.gpr[RAX] = static_cast<u64>(q);
                    state_.gpr[RDX] = static_cast<u64>(num % den);
                } else if (sz == 4) {
                    i64 num = (static_cast<i64>(static_cast<i32>(state_.gpr[RDX])) << 32) | (state_.gpr[RAX] & 0xFFFFFFFFULL);
                    i32 den = static_cast<i32>(val);
                    if (den == -1 && num == std::numeric_limits<i64>::min()) {
                        fault("Signed divide overflow (#DE: INT64_MIN/-1)"); return StepOutcome::Fault;
                    }
                    i64 q = num / den;
                    if (q < std::numeric_limits<i32>::min() || q > std::numeric_limits<i32>::max()) {
                        fault("Signed divide overflow (#DE)"); return StepOutcome::Fault;
                    }
                    state_.gpr[RAX] = static_cast<u32>(static_cast<i32>(q));
                    state_.gpr[RDX] = static_cast<u32>(static_cast<i32>(num % den));
                } else if (sz == 2) {
                    i32 num = (static_cast<i32>(static_cast<i16>(state_.gpr[RDX])) << 16) | (state_.gpr[RAX] & 0xFFFFu);
                    i16 den = static_cast<i16>(val);
                    if (den == -1 && num == std::numeric_limits<i32>::min()) {
                        fault("Signed divide overflow (#DE: INT32_MIN/-1)"); return StepOutcome::Fault;
                    }
                    i32 q = num / den;
                    if (q < -32768 || q > 32767) { fault("Signed divide overflow (#DE)"); return StepOutcome::Fault; }
                    writeReg(RAX, 2, static_cast<u16>(q));
                    writeReg(RDX, 2, static_cast<u16>(num % den));
                } else {
                    i16 num = static_cast<i16>(state_.gpr[RAX] & 0xFFFFu);
                    i8 den = static_cast<i8>(val);
                    if (den == -1 && num == -128) { fault("Signed divide overflow (#DE)"); return StepOutcome::Fault; }
                    i16 q = num / den;
                    if (q < -128 || q > 127) { fault("Signed divide overflow (#DE)"); return StepOutcome::Fault; }
                    writeReg(RAX, 2, (static_cast<u16>(static_cast<u8>(num % den)) << 8) | static_cast<u8>(q));
                }
                break;
            }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Group 4/5 (0xFE / 0xFF): INC, DEC, CALL r/m64, JMP r/m64, PUSH r/m64
    if (op == 0xFE || op == 0xFF) {
        int sz = (op == 0xFE) ? 1 : opSize;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad GRP4/5 ModRM"); return StepOutcome::Fault;
        }
        int rmIdx = m.rm | (rexB ? 8 : 0);
        bool ok = false;
        switch (m.reg) {
            case 0: { // INC
                u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok);
                if (!ok) { fault("INC read fault"); return StepOutcome::Fault; }
                bool oldCf = state_.flag(RFlags::CF);
                u64 r = (v + 1) & sizeMask(sz);
                updateFlagsAdd(v, 1, 0, r, sz);
                state_.setFlag(RFlags::CF, oldCf);
                if (!writeRm(m.mod, rmIdx, m.ea, sz, r)) { fault("INC write fault"); return StepOutcome::Fault; }
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            }
            case 1: { // DEC
                u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok);
                if (!ok) { fault("DEC read fault"); return StepOutcome::Fault; }
                bool oldCf = state_.flag(RFlags::CF);
                u64 r = (v - 1) & sizeMask(sz);
                updateFlagsSub(v, 1, 0, r, sz);
                state_.setFlag(RFlags::CF, oldCf);
                if (!writeRm(m.mod, rmIdx, m.ea, sz, r)) { fault("DEC write fault"); return StepOutcome::Fault; }
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            }
            case 2: { // CALL r/m64
                u64 target = readRm(m.mod, rmIdx, m.ea, 8, ok);
                if (!ok) { fault("CALL indirect read fault"); return StepOutcome::Fault; }
                if (!push64(ripStart + pos)) { fault("CALL indirect stack fault"); return StepOutcome::Fault; }
                state_.rip = target;
                return StepOutcome::Ok;
            }
            case 4: { // JMP r/m64
                u64 target = readRm(m.mod, rmIdx, m.ea, 8, ok);
                if (!ok) { fault("JMP indirect read fault"); return StepOutcome::Fault; }
                state_.rip = target;
                return StepOutcome::Ok;
            }
            case 6: { // PUSH r/m64
                u64 v = readRm(m.mod, rmIdx, m.ea, 8, ok);
                if (!ok) { fault("PUSH r/m64 read fault"); return StepOutcome::Fault; }
                if (!push64(v)) { fault("PUSH r/m64 stack fault"); return StepOutcome::Fault; }
                state_.rip = ripStart + pos;
                return StepOutcome::Ok;
            }
            default: break;
        }
    }

    // String ops: MOVS (A4/A5), CMPS (A6/A7), STOS (AA/AB), SCAS (AE/AF)
    if (op == 0xA4 || op == 0xA5 || op == 0xA6 || op == 0xA7 || op == 0xAA || op == 0xAB || op == 0xAE || op == 0xAF) {
        mix_.stringOps++;
        int sz = (op & 1) ? opSize : 1;
        i64 delta = state_.flag(RFlags::DF) ? -sz : sz;
        bool isRep = (repF3 || repF2);
        u64 count = isRep ? state_.gpr[RCX] : 1;

        // Bound single-step REP counts so a runaway guest loop cannot block pause/stop indefinitely
        static constexpr u64 kMaxRepPerSlice = 16ULL * 1024ULL * 1024ULL;
        bool truncated = false;
        if (isRep && count > kMaxRepPerSlice) {
            count = kMaxRepPerSlice;
            truncated = true;
        }

        // Fast bulk path for forward REP STOSB / REP MOVSB / REP STOSQ / REP MOVSQ
        if (isRep && !state_.flag(RFlags::DF) && count > 0) {
            if (op == 0xAA) { // REP STOSB
                u8 fillVal = static_cast<u8>(state_.gpr[RAX] & 0xFFu);
                if (!mem_.fillBytes(state_.gpr[RDI], fillVal, count)) { fault("REP STOSB write fault"); return StepOutcome::Fault; }
                state_.gpr[RDI] += count;
                state_.gpr[RCX] -= count;
                state_.rip = truncated ? ripStart : (ripStart + pos);
                return StepOutcome::Ok;
            }
            if (op == 0xA4) { // REP MOVSB (memmove fast-path only when not forward-overlapping)
                bool fwdOverlap = (state_.gpr[RDI] > state_.gpr[RSI]) && (state_.gpr[RDI] < state_.gpr[RSI] + count);
                if (!fwdOverlap) {
                    if (!mem_.copyWithin(state_.gpr[RDI], state_.gpr[RSI], count)) { fault("REP MOVSB fault"); return StepOutcome::Fault; }
                    state_.gpr[RSI] += count;
                    state_.gpr[RDI] += count;
                    state_.gpr[RCX] -= count;
                    state_.rip = truncated ? ripStart : (ripStart + pos);
                    return StepOutcome::Ok;
                }
            }
            if (op == 0xAB && sz == 8 && ((state_.gpr[RAX] & 0xFFULL) * 0x0101010101010101ULL) == state_.gpr[RAX]) {
                // Uniform byte pattern qword memset
                u64 bytes = count * 8u;
                if (!mem_.fillBytes(state_.gpr[RDI], static_cast<u8>(state_.gpr[RAX] & 0xFFu), bytes)) {
                    fault("REP STOSQ write fault"); return StepOutcome::Fault;
                }
                state_.gpr[RDI] += bytes;
                state_.gpr[RCX] -= count;
                state_.rip = truncated ? ripStart : (ripStart + pos);
                return StepOutcome::Ok;
            }
            if (op == 0xA5 && (sz == 2 || sz == 4 || sz == 8)) {
                u64 bytes = count * static_cast<u64>(sz);
                bool fwdOverlap = (state_.gpr[RDI] > state_.gpr[RSI]) && (state_.gpr[RDI] < state_.gpr[RSI] + bytes);
                if (!fwdOverlap && bytes <= 4u * 1024u * 1024u) {
                    if (!mem_.copyWithin(state_.gpr[RDI], state_.gpr[RSI], bytes)) { fault("REP MOVS fault"); return StepOutcome::Fault; }
                    state_.gpr[RSI] += bytes;
                    state_.gpr[RDI] += bytes;
                    state_.gpr[RCX] -= count;
                    state_.rip = truncated ? ripStart : (ripStart + pos);
                    return StepOutcome::Ok;
                }
            }
        }

        while (count > 0) {
            if (op == 0xA4 || op == 0xA5) {
                u64 v = 0;
                if (!mem_.fastReadBytes(state_.gpr[RSI], &v, static_cast<std::size_t>(sz))) { fault("MOVS read fault"); return StepOutcome::Fault; }
                if (!mem_.fastWriteBytes(state_.gpr[RDI], &v, static_cast<std::size_t>(sz))) { fault("MOVS write fault"); return StepOutcome::Fault; }
                state_.gpr[RSI] = static_cast<u64>(static_cast<i64>(state_.gpr[RSI]) + delta);
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
            } else if (op == 0xAA || op == 0xAB) {
                u64 v = readReg(RAX, sz);
                if (!mem_.fastWriteBytes(state_.gpr[RDI], &v, static_cast<std::size_t>(sz))) { fault("STOS write fault"); return StepOutcome::Fault; }
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
            } else if (op == 0xA6 || op == 0xA7) {
                u64 a = 0, b = 0;
                if (!mem_.fastReadBytes(state_.gpr[RSI], &a, static_cast<std::size_t>(sz)) ||
                    !mem_.fastReadBytes(state_.gpr[RDI], &b, static_cast<std::size_t>(sz))) {
                    fault("CMPS read fault"); return StepOutcome::Fault;
                }
                updateFlagsSub(a, b, 0, (a - b) & sizeMask(sz), sz);
                state_.gpr[RSI] = static_cast<u64>(static_cast<i64>(state_.gpr[RSI]) + delta);
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
                --count;
                if (isRep) state_.gpr[RCX]--;
                if ((repF3 && !state_.flag(RFlags::ZF)) || (repF2 && state_.flag(RFlags::ZF))) { truncated = false; break; }
                continue;
            } else { // SCAS
                u64 a = readReg(RAX, sz), b = 0;
                if (!mem_.fastReadBytes(state_.gpr[RDI], &b, static_cast<std::size_t>(sz))) { fault("SCAS read fault"); return StepOutcome::Fault; }
                updateFlagsSub(a, b, 0, (a - b) & sizeMask(sz), sz);
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
                --count;
                if (isRep) state_.gpr[RCX]--;
                if ((repF3 && !state_.flag(RFlags::ZF)) || (repF2 && state_.flag(RFlags::ZF))) { truncated = false; break; }
                continue;
            }
            --count;
            if (isRep) state_.gpr[RCX]--;
        }
        state_.rip = truncated ? ripStart : (ripStart + pos);
        return StepOutcome::Ok;
    }

    // POP r/m64 (0x8F)
    if (op == 0x8F) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad POP r/m ModRM"); return StepOutcome::Fault;
        }
        u64 v = 0;
        if (!pop64(v)) { fault("POP r/m stack fault"); return StepOutcome::Fault; }
        if (!writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, 8, v)) { fault("POP r/m write fault"); return StepOutcome::Fault; }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOV rAX, moffs (0xA0..0xA3)
    if (op >= 0xA0 && op <= 0xA3) {
        int sz = (op & 1) ? opSize : 1;
        bool ok = false;
        u64 addr = readImm(code, avail, pos, 8, ok);
        if (!ok) { fault("Truncated moffs"); return StepOutcome::Fault; }
        if (op < 0xA2) {
            u64 v = 0;
            if (!mem_.readBytes(addr, &v, static_cast<std::size_t>(sz))) { fault("moffs read fault"); return StepOutcome::Fault; }
            writeReg(RAX, sz, v);
        } else {
            u64 v = readReg(RAX, sz);
            if (!mem_.writeBytes(addr, &v, static_cast<std::size_t>(sz))) { fault("moffs write fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // x87 NOP/basic escape skip? Better: handle cleanly only known safe ops or fault explicitly
    if (op >= 0xD8 && op <= 0xDF) {
        return execX87(code, avail, pos, op, rexB, rexX, addr32, segOverride);
    }

    fault("Unsupported x86-64 opcode 0x" + toHex(op, 2) + " at " + toHex(ripStart));
    return StepOutcome::Fault;
}

StepOutcome X86_64Cpu::execX87(const u8* code, std::size_t avail, std::size_t& pos,
                               u8 escOpcode, bool rexB, bool rexX, bool addr32, u8 segOverride) {
    // Minimal ModRM consumption for FNSTCW/FNINIT/WAIT stubs often seen in CRT prologues
    ModRM m{};
    VAddr ripStart = state_.rip;
    if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
        fault("Truncated x87 instruction"); return StepOutcome::Fault;
    }
    if (escOpcode == 0xD9 && m.reg == 7 && m.mod != 3) {
        u16 defaultCw = 0x037F;
        mem_.write(m.ea, defaultCw);
    }
    state_.rip = ripStart + pos;
    return StepOutcome::Ok;
}

u64 X86_64Cpu::run(u64 maxInstructions, StepOutcome* outStopReason) {
    u64 spinSteps = 0;
    VAddr prevRip = ~0ULL;
    std::array<u64, 16> spinGprSnap{};
    u64 spinRflagsSnap = 0;
    bool wdFired = false;
    return runBatch(maxInstructions, outStopReason, nullptr, nullptr, nullptr, 0,
                    false, 0, spinSteps, prevRip, spinGprSnap, spinRflagsSnap, wdFired);
}

u64 X86_64Cpu::runBatch(u64 maxInstructions, StepOutcome* outStopReason,
                        const std::atomic<bool>* stopFlag,
                        const std::atomic<bool>* pauseFlag,
                        const std::atomic<u64>* flipCounter, u64 flipBaseline,
                        bool watchdogEnabled, u64 watchdogMaxSpinSteps,
                        u64& spinSteps, VAddr& prevRip, std::array<u64, 16>& spinGprSnap,
                        u64& spinRflagsSnap, bool& watchdogFired,
                        std::atomic<bool>* yieldFlag) {
    u64 executed = 0;
    StepOutcome last = StepOutcome::Ok;
    watchdogFired = false;
    if (decodeCacheEnabled_) ensureDecodeCache();
    u64 tlbGen = mem_.tlbGeneration();
    u64 codeGen = mem_.codeGeneration();
    DecodedInst* cachePtr = (decodeCacheEnabled_ && decodeCache_) ? decodeCache_->data() : nullptr;
    u64 lastBackEdgeExec = 0;
    u64 hleCallsSnap = mix_.hleCalls;
    DecodedInst* prevSlot = nullptr;
#if defined(__aarch64__)
    const u32 maxJitCompilesThisSlice = jitBurstCap_.load(std::memory_order_relaxed);
    u32 jitCompilesThisSlice = 0;
    bool isBlockEntry = true;
    auto isBranchOp = [](FastOp k) -> bool {
        return k == FastOp::JccRel || k == FastOp::JmpRel || k == FastOp::CallRel ||
               k == FastOp::Ret || k >= FastOp::FusedAluRImmJcc;
    };
#endif

    while (executed < maxInstructions) {
        if (decodeCacheEnabled_ && cachePtr && !hasBreakpoints_ && !watchdogEnabled) [[likely]] {
            // Ultra-tight burst loop: execute up to 64 cached ops with direct-slot chaining (zero hash on hot edges!)
            u64 burst = std::min<u64>(64, maxInstructions - executed);
            if ((stopFlag && stopFlag->load(std::memory_order_relaxed)) ||
                (pauseFlag && pauseFlag->load(std::memory_order_relaxed)) ||
                (yieldFlag && yieldFlag->load(std::memory_order_relaxed))) [[unlikely]] {
                break;
            }
            if (flipCounter && flipCounter->load(std::memory_order_relaxed) != flipBaseline) [[unlikely]] {
                spinSteps = 0;
                break;
            }
#if defined(__aarch64__)
            const bool jitActive = jitEnabled_ && (jitBackend_ || (ensureJitInitialized(), jitBackend_ != nullptr)) &&
                                   jitBackend_->isNativeHost();
            const bool fastmem = jitActive && jitBackend_->fastmemActive();
#endif
            for (u64 b = 0; b < burst; ++b) {
                const VAddr curRip = state_.rip;
                if (curRip >= kHleTrampolineBase) [[unlikely]] {
                    prevSlot = nullptr;
#if defined(__aarch64__)
                    isBlockEntry = true;
#endif
                    last = stepSlow(curRip);
                    ++executed;
                    if (last == StepOutcome::Halted || last == StepOutcome::Fault || last == StepOutcome::Breakpoint) [[unlikely]] goto done_batch;
                    if ((yieldFlag && yieldFlag->load(std::memory_order_relaxed)) ||
                        (flipCounter && flipCounter->load(std::memory_order_relaxed) != flipBaseline)) [[unlikely]] {
                        spinSteps = 0;
                        goto done_batch;
                    }
                    tlbGen = mem_.tlbGeneration();
                    codeGen = mem_.codeGeneration();
                    continue;
                }
#if defined(__aarch64__)
                // Live Tier-1 Gunther-DynIR AArch64 JIT hot-block execution (only probed at block boundaries!).
                if (jitActive && isBlockEntry) {
                    const u64 fuel = burst - b;
                    jit::AArch64JitBackend::FastBlockRef blkRef{};
                    if (jitBackend_->lookupFast(curRip, codeGen, blkRef)) [[likely]] {
                        if (blkRef.guestInstCount > 0 && blkRef.guestInstCount <= fuel &&
                            (!blkRef.touchesMemory || fastmem)) {
                            u64 rem = jitBackend_->executeRef(blkRef, state_, fuel);
                            u64 ran = (rem <= fuel) ? (fuel - rem) : 0;
                            if (ran > 0) [[likely]] {
                                jitBlockHits_++;
                                executed += ran;
                                state_.instructionsExecuted += ran;
                                state_.cycles += ran;
                                b += (ran - 1);
                                prevSlot = nullptr;
                                isBlockEntry = true;
                                continue;
                            }
                        }
                    } else {
                        if (blockHeat_.size() > 65536u) [[unlikely]] blockHeat_.clear();
                        u32& heat = blockHeat_[curRip];
                        const u32 hotThreshold = jitHotThreshold_.load(std::memory_order_relaxed);
                        if (heat < hotThreshold) {
                            ++heat;
                        }
                        if (heat == hotThreshold && jitCompilesThisSlice < maxJitCompilesThisSlice) [[unlikely]] {
                            ++jitCompilesThisSlice;
                            auto irBlk = jit::liftX86BlockToIr(mem_, curRip, 64);
                            bool compiledOk = false;
                            if (!irBlk.endsWithFallback && !irBlk.endsWithRet && irBlk.guestInstCount >= 2 &&
                                (!irBlk.touchesMemory || fastmem)) {
                                const auto* cb = jitBackend_->compileIrBlock(irBlk, codeGen);
                                if (cb) {
                                    compiledOk = true;
                                    if (cb->guestInstCount > 0 && cb->guestInstCount <= fuel) {
                                        u64 rem = jitBackend_->execute(cb, state_, fuel);
                                        u64 ran = (rem <= fuel) ? (fuel - rem) : 0;
                                        if (ran > 0) {
                                            jitBlockHits_++;
                                            executed += ran;
                                            state_.instructionsExecuted += ran;
                                            state_.cycles += ran;
                                            b += (ran - 1);
                                            prevSlot = nullptr;
                                            isBlockEntry = true;
                                            continue;
                                        }
                                    }
                                }
                            }
                            if (!compiledOk) {
                                // Mark non-liftable / rejected block dormant so we don't re-lift every slice.
                                heat = 0xFFFFFFFFu;
                            }
                        }
                    }
                }
#endif
                DecodedInst* slotPtr = (prevSlot && prevSlot->nextHint &&
                                        prevSlot->nextHint->rip == curRip &&
                                        prevSlot->nextHint->codeGen == codeGen)
                                           ? prevSlot->nextHint
                                           : &cachePtr[cacheIndex(curRip)];
                DecodedInst& slot = *slotPtr;
                if (prevSlot && prevSlot->nextHint != slotPtr && prevSlot->rip != curRip &&
                    slot.rip == curRip && slot.codeGen == codeGen) {
                    prevSlot->nextHint = slotPtr;
                }
                u8 retired = 1;
                if (slot.rip == curRip && slot.codeGen == codeGen) [[likely]] {
                    cacheHits_++;
                    if (slot.kind >= FastOp::FusedAluRImmJcc && (b + 1 >= burst)) [[unlikely]] {
                        last = stepSlow(curRip);
                        tlbGen = mem_.tlbGeneration();
                        codeGen = mem_.codeGeneration();
                        prevSlot = nullptr;
#if defined(__aarch64__)
                        isBlockEntry = true;
#endif
                    } else if (slot.kind != FastOp::None) [[likely]] {
                        retired = execDecoded(slot, tlbGen, codeGen, last);
#if defined(__aarch64__)
                        isBlockEntry = isBranchOp(slot.kind);
#endif
                        prevSlot = slotPtr;
                    } else {
                        last = stepSlow(curRip);
                        tlbGen = mem_.tlbGeneration();
                        codeGen = mem_.codeGeneration();
                        prevSlot = nullptr;
#if defined(__aarch64__)
                        isBlockEntry = true;
#endif
                    }
                } else {
                    cacheMisses_++;
                    const bool allowFuse = (b + 1 < burst);
                    slot.nextHint = nullptr;
                    if (tryPopulateCache(curRip, codeGen, tlbGen, slot, allowFuse)) [[likely]] {
                        if (prevSlot && prevSlot->rip != curRip) prevSlot->nextHint = slotPtr;
                        retired = execDecoded(slot, tlbGen, codeGen, last);
#if defined(__aarch64__)
                        isBlockEntry = isBranchOp(slot.kind);
#endif
                        prevSlot = slotPtr;
                    } else {
                        last = stepSlow(curRip);
                        tlbGen = mem_.tlbGeneration();
                        codeGen = mem_.codeGeneration();
                        prevSlot = nullptr;
#if defined(__aarch64__)
                        isBlockEntry = true;
#endif
                    }
                }
                executed += retired;
                b += (retired - 1);
                if (last == StepOutcome::Halted || last == StepOutcome::Fault || last == StepOutcome::Breakpoint) [[unlikely]] goto done_batch;
            }
            continue;
        }

        if ((executed & 63u) == 0 && executed > 0) {
            if ((stopFlag && stopFlag->load(std::memory_order_relaxed)) ||
                (pauseFlag && pauseFlag->load(std::memory_order_relaxed)) ||
                (yieldFlag && yieldFlag->load(std::memory_order_relaxed))) {
                break;
            }
            if (flipCounter && flipCounter->load(std::memory_order_relaxed) != flipBaseline) {
                spinSteps = 0;
                break;
            }
        }
        if (state_.halted) { last = StepOutcome::Halted; break; }
        if (state_.faulted) { last = StepOutcome::Fault; break; }

        const VAddr curRip = state_.rip;
        if (watchdogEnabled) {
            const bool backEdge = (curRip <= prevRip) && (prevRip - curRip <= 16);
            prevRip = curRip;
            if (backEdge) {
                if (mix_.hleCalls != hleCallsSnap) {
                    hleCallsSnap = mix_.hleCalls;
                    spinSteps = 0;
                } else if (spinSteps == 0 || (executed - lastBackEdgeExec) > 8) {
                    spinGprSnap = state_.gpr;
                    spinRflagsSnap = state_.rflags;
                    spinSteps = 1;
                } else {
                    spinSteps += (executed - lastBackEdgeExec);
                    if (state_.gpr != spinGprSnap || state_.rflags != spinRflagsSnap) {
                        spinGprSnap = state_.gpr;
                        spinRflagsSnap = state_.rflags;
                        spinSteps = 1;
                    } else if (spinSteps >= watchdogMaxSpinSteps) {
                        watchdogFired = true;
                        state_.faulted = true;
                        state_.faultReason = "Watchdog halted tight spin loop at " + toHex(curRip);
                        last = StepOutcome::Fault;
                        break;
                    }
                }
                lastBackEdgeExec = executed;
            }
        }

        if (curRip >= kHleTrampolineBase) {
            prevSlot = nullptr;
            last = stepSlow(curRip);
            ++executed;
            if (last == StepOutcome::Halted || last == StepOutcome::Fault || last == StepOutcome::Breakpoint) break;
            if ((yieldFlag && yieldFlag->load(std::memory_order_relaxed)) ||
                (flipCounter && flipCounter->load(std::memory_order_relaxed) != flipBaseline)) {
                spinSteps = 0;
                break;
            }
            // HLE calls can modify guest memory or mappings; refresh epochs
            tlbGen = mem_.tlbGeneration();
            codeGen = mem_.codeGeneration();
            continue;
        }
        if (hasBreakpoints_ && breakpoints_.find(curRip) != breakpoints_.end()) {
            last = StepOutcome::Breakpoint;
            break;
        }

        if (cachePtr) {
            DecodedInst& slot = cachePtr[cacheIndex(curRip)];
            u8 retired = 1;
            if (slot.rip == curRip && slot.codeGen == codeGen) {
                cacheHits_++;
                if (slot.kind >= FastOp::FusedAluRImmJcc) {
                    last = stepSlow(curRip);
                    tlbGen = mem_.tlbGeneration();
                    codeGen = mem_.codeGeneration();
                } else if (slot.kind != FastOp::None) {
                    retired = execDecoded(slot, tlbGen, codeGen, last);
                } else {
                    last = stepSlow(curRip);
                    tlbGen = mem_.tlbGeneration();
                    codeGen = mem_.codeGeneration();
                }
            } else {
                cacheMisses_++;
                if (tryPopulateCache(curRip, codeGen, tlbGen, slot, /*allowFusion=*/false)) {
                    retired = execDecoded(slot, tlbGen, codeGen, last);
                } else {
                    last = stepSlow(curRip);
                    tlbGen = mem_.tlbGeneration();
                    codeGen = mem_.codeGeneration();
                }
            }
            executed += retired;
        } else {
            last = stepSlow(curRip);
            tlbGen = mem_.tlbGeneration();
            codeGen = mem_.codeGeneration();
            ++executed;
        }
        if (last == StepOutcome::Halted || last == StepOutcome::Fault || last == StepOutcome::Breakpoint) {
            break;
        }
    }
done_batch:
    if (outStopReason) *outStopReason = last;
    return executed;
}

bool X86_64Cpu::callGuest(VAddr entry, u64 arg0, u64 arg1, u64 arg2, u64 arg3, u64 maxInstructions) {
    CpuState saved = state_;
    state_.gpr[RDI] = arg0;
    state_.gpr[RSI] = arg1;
    state_.gpr[RDX] = arg2;
    state_.gpr[RCX] = arg3;
    state_.halted = false;
    state_.faulted = false;
    push64(kExitSentinelAddr);
    state_.rip = entry;
    StepOutcome reason = StepOutcome::Ok;
    run(maxInstructions, &reason);
    u64 retVal = state_.gpr[RAX];
    state_ = saved;
    state_.gpr[RAX] = retVal;
    return reason == StepOutcome::Halted;
}

std::string X86_64Cpu::disassembleAt(VAddr addr, std::size_t* outLen) const {
    if (addr == kExitSentinelAddr) {
        if (outLen) *outLen = 1;
        return "hlt  ; <exit sentinel>";
    }
    if (addr >= kHleTrampolineBase && addr < kHleTrampolineBase + kHleTrampolineSize) {
        if (outLen) *outLen = 8;
        return "hle_trap  ; Orbis HLE thunk";
    }
    u8 b[15]{};
    std::size_t n = 0;
    for (std::size_t i = 0; i < 15; ++i) {
        if (!mem_.read(addr + i, b[i])) break;
        n = i + 1;
    }
    if (n == 0) {
        if (outLen) *outLen = 1;
        return "db ??  ; unmapped";
    }
    std::size_t pos = 0;
    bool rexW = false, rexR = false, rexB = false, op66 = false, repF3 = false, repF2 = false;
    std::string prefix;
    while (pos < n) {
        u8 c = b[pos];
        if (c == 0x66) { op66 = true; ++pos; }
        else if (c == 0xF3) { repF3 = true; ++pos; }
        else if (c == 0xF2) { repF2 = true; ++pos; }
        else if (c == 0x64) { prefix = "fs:"; ++pos; }
        else if (c == 0x65) { prefix = "gs:"; ++pos; }
        else if (c >= 0x40 && c <= 0x4F) {
            rexW = (c & 8) != 0; rexR = (c & 4) != 0; rexB = (c & 1) != 0; ++pos;
        } else break;
    }
    if (pos >= n) { if (outLen) *outLen = pos; return "prefix"; }
    u8 op = b[pos++];
    char buf[128];

    if (op == 0x90) { std::snprintf(buf, sizeof(buf), "nop"); }
    else if (op == 0xC3) { std::snprintf(buf, sizeof(buf), "ret"); }
    else if (op == 0xC9) { std::snprintf(buf, sizeof(buf), "leave"); }
    else if (op == 0xF4) { std::snprintf(buf, sizeof(buf), "hlt"); }
    else if (op >= 0x50 && op <= 0x57) { std::snprintf(buf, sizeof(buf), "push %s", gprName64((op - 0x50) | (rexB ? 8 : 0))); }
    else if (op >= 0x58 && op <= 0x5F) { std::snprintf(buf, sizeof(buf), "pop %s", gprName64((op - 0x58) | (rexB ? 8 : 0))); }
    else if (op == 0xE8 && pos + 4 <= n) {
        i32 d = static_cast<i32>(readLE32(b + pos)); pos += 4;
        std::snprintf(buf, sizeof(buf), "call 0x%llx", static_cast<unsigned long long>(addr + pos + d));
    } else if (op == 0xE9 && pos + 4 <= n) {
        i32 d = static_cast<i32>(readLE32(b + pos)); pos += 4;
        std::snprintf(buf, sizeof(buf), "jmp 0x%llx", static_cast<unsigned long long>(addr + pos + d));
    } else if (op == 0xEB && pos + 1 <= n) {
        i8 d = static_cast<i8>(b[pos++]);
        std::snprintf(buf, sizeof(buf), "jmp 0x%llx", static_cast<unsigned long long>(addr + pos + d));
    } else if (op >= 0x70 && op <= 0x7F && pos + 1 <= n) {
        static constexpr const char* kCc[16] = {"o","no","b","ae","e","ne","be","a","s","ns","p","np","l","ge","le","g"};
        i8 d = static_cast<i8>(b[pos++]);
        std::snprintf(buf, sizeof(buf), "j%s 0x%llx", kCc[op & 0xF], static_cast<unsigned long long>(addr + pos + d));
    } else if (op >= 0xB8 && op <= 0xBF) {
        int r = (op - 0xB8) | (rexB ? 8 : 0);
        if (rexW && pos + 8 <= n) {
            u64 imm = readLE64(b + pos); pos += 8;
            std::snprintf(buf, sizeof(buf), "mov %s, 0x%llx", gprName64(r), static_cast<unsigned long long>(imm));
        } else if (pos + 4 <= n) {
            u32 imm = readLE32(b + pos); pos += 4;
            std::snprintf(buf, sizeof(buf), "mov %s, 0x%x", gprName64(r), imm);
        } else std::snprintf(buf, sizeof(buf), "mov %s, ...", gprName64(r));
    } else if (op == 0x0F && pos < n) {
        u8 op2 = b[pos++];
        if (op2 == 0x05) std::snprintf(buf, sizeof(buf), "syscall");
        else if (op2 == 0xA2) std::snprintf(buf, sizeof(buf), "cpuid");
        else if (op2 == 0x31) std::snprintf(buf, sizeof(buf), "rdtsc");
        else if (op2 >= 0x80 && op2 <= 0x8F && pos + 4 <= n) {
            static constexpr const char* kCc[16] = {"o","no","b","ae","e","ne","be","a","s","ns","p","np","l","ge","le","g"};
            i32 d = static_cast<i32>(readLE32(b + pos)); pos += 4;
            std::snprintf(buf, sizeof(buf), "j%s 0x%llx", kCc[op2 & 0xF], static_cast<unsigned long long>(addr + pos + d));
        } else if (op2 == 0x10 || op2 == 0x11) {
            const char* mnem = repF3 ? "movss" : (repF2 ? "movsd" : "movups");
            std::snprintf(buf, sizeof(buf), "%s %s...", mnem, prefix.c_str());
        } else if (op2 == 0x58) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "addss" : (repF2 ? "addsd" : (op66 ? "addpd" : "addps")));
        } else if (op2 == 0x59) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "mulss" : (repF2 ? "mulsd" : (op66 ? "mulpd" : "mulps")));
        } else if (op2 == 0x5C) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "subss" : (repF2 ? "subsd" : (op66 ? "subpd" : "subps")));
        } else if (op2 == 0x5E) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "divss" : (repF2 ? "divsd" : (op66 ? "divpd" : "divps")));
        } else if (op2 == 0x51) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "sqrtss" : (repF2 ? "sqrtsd" : (op66 ? "sqrtpd" : "sqrtps")));
        } else if (op2 == 0x52) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "rsqrtss" : "rsqrtps");
        } else if (op2 == 0x53) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "rcpss" : "rcpps");
        } else if (op2 == 0x5D) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "minss" : (repF2 ? "minsd" : (op66 ? "minpd" : "minps")));
        } else if (op2 == 0x5F) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "maxss" : (repF2 ? "maxsd" : (op66 ? "maxpd" : "maxps")));
        } else if (op2 == 0x7C && (repF2 || op66)) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF2 ? "haddps" : "haddpd");
        } else if (op2 == 0x7D && (repF2 || op66)) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF2 ? "hsubps" : "hsubpd");
        } else if (op2 == 0xB6 || op2 == 0xB7) {
            std::snprintf(buf, sizeof(buf), "movzx ...");
        } else if (op2 == 0xBE || op2 == 0xBF) {
            std::snprintf(buf, sizeof(buf), "movsx ...");
        } else if (op2 >= 0x40 && op2 <= 0x4F) {
            static constexpr const char* kCc[16] = {"o","no","b","ae","e","ne","be","a","s","ns","p","np","l","ge","le","g"};
            std::snprintf(buf, sizeof(buf), "cmov%s ...", kCc[op2 & 0xF]);
        } else if (op2 >= 0x90 && op2 <= 0x9F) {
            static constexpr const char* kCc[16] = {"o","no","b","ae","e","ne","be","a","s","ns","p","np","l","ge","le","g"};
            std::snprintf(buf, sizeof(buf), "set%s ...", kCc[op2 & 0xF]);
        } else if (op2 == 0xAF) {
            std::snprintf(buf, sizeof(buf), "imul r, r/m");
        } else if (op2 == 0xC8 || (op2 >= 0xC8 && op2 <= 0xCF)) {
            std::snprintf(buf, sizeof(buf), "bswap %s", gprName64((op2 - 0xC8) | (rexB ? 8 : 0)));
        } else if (op2 == 0xB8 && repF3) {
            std::snprintf(buf, sizeof(buf), "popcnt ...");
        } else if (op2 == 0xBC) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "tzcnt" : "bsf");
        } else if (op2 == 0xBD) {
            std::snprintf(buf, sizeof(buf), "%s ...", repF3 ? "lzcnt" : "bsr");
        } else if (op2 == 0xAE) {
            std::snprintf(buf, sizeof(buf), "fence/mxcsr");
        } else if (op2 == 0x38) {
            std::snprintf(buf, sizeof(buf), "sse4/crc32/movbe");
        } else if (op2 == 0x3A) {
            std::snprintf(buf, sizeof(buf), "sse4 imm");
        } else {
            std::snprintf(buf, sizeof(buf), "op0f %02x", op2);
        }
    } else if (op == 0x89 || op == 0x8B) {
        if (pos < n) {
            u8 modrm = b[pos++];
            int r = ((modrm >> 3) & 7) | (rexR ? 8 : 0);
            int rm = (modrm & 7) | (rexB ? 8 : 0);
            if ((modrm >> 6) == 3) {
                std::snprintf(buf, sizeof(buf), "mov %s, %s",
                              op == 0x89 ? gprName64(rm) : gprName64(r),
                              op == 0x89 ? gprName64(r) : gprName64(rm));
            } else {
                std::snprintf(buf, sizeof(buf), "mov %s%s [mem]", prefix.c_str(), gprName64(r));
            }
        } else std::snprintf(buf, sizeof(buf), "mov ...");
    } else if (op == 0x8D) {
        std::snprintf(buf, sizeof(buf), "lea ...");
    } else if (op == 0x83 || op == 0x81) {
        static constexpr const char* kAlu[8] = {"add","or","adc","sbb","and","sub","xor","cmp"};
        u8 sub = pos < n ? ((b[pos] >> 3) & 7) : 0;
        std::snprintf(buf, sizeof(buf), "%s r/m, imm", kAlu[sub]);
    } else if (op == 0xFF) {
        u8 sub = pos < n ? ((b[pos] >> 3) & 7) : 0;
        std::snprintf(buf, sizeof(buf), "%s [mem]", sub == 2 ? "call" : (sub == 4 ? "jmp" : "grp5"));
    } else {
        std::snprintf(buf, sizeof(buf), "op 0x%02x", op);
    }

    if (outLen) *outLen = pos > 0 ? pos : 1;
    return std::string(buf);
}

std::vector<std::pair<VAddr, std::string>> X86_64Cpu::disassembleRange(VAddr startAddr, std::size_t count) const {
    std::vector<std::pair<VAddr, std::string>> out;
    out.reserve(count);
    VAddr cur = startAddr;
    for (std::size_t i = 0; i < count; ++i) {
        std::size_t len = 1;
        std::string txt = disassembleAt(cur, &len);
        out.emplace_back(cur, std::move(txt));
        cur += len > 0 ? len : 1;
    }
    return out;
}

} // namespace gunther
