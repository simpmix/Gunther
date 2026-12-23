#include "gunther/cpu/x86_64_cpu.h"
#include "gunther/common/endian.h"
#include "gunther/common/logger.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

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

} // namespace

X86_64Cpu::X86_64Cpu(MemoryManager& mem) : mem_(mem) {}

void X86_64Cpu::reset() {
    state_.reset();
}

void X86_64Cpu::setHleDispatcher(HleDispatchFn fn) {
    hleDispatcher_ = std::move(fn);
}

void X86_64Cpu::setSyscallDispatcher(SyscallDispatchFn fn) {
    syscallDispatcher_ = std::move(fn);
}

void X86_64Cpu::addBreakpoint(VAddr addr) {
    breakpoints_.insert(addr);
}

void X86_64Cpu::removeBreakpoint(VAddr addr) {
    breakpoints_.erase(addr);
}

void X86_64Cpu::clearBreakpoints() {
    breakpoints_.clear();
}

bool X86_64Cpu::hasBreakpoint(VAddr addr) const {
    return breakpoints_.find(addr) != breakpoints_.end();
}

void X86_64Cpu::fault(const std::string& msg) {
    state_.faulted = true;
    state_.faultReason = msg;
    LOG_ERROR("cpu", "CPU fault at RIP=%s: %s", toHex(state_.rip).c_str(), msg.c_str());
}

u64 X86_64Cpu::readReg(int reg, int size) const {
    int idx = reg & 15;
    if (size == 1 && idx >= 4 && idx <= 7) {
        // Without REX handled at call site by passing idx+16? We keep helper clean:
        // Caller uses readRegHigh8 if needed.
    }
    return state_.gpr[idx] & sizeMask(size);
}

void X86_64Cpu::writeReg(int reg, int size, u64 val) {
    int idx = reg & 15;
    if (size == 8) {
        state_.gpr[idx] = val;
    } else if (size == 4) {
        // x86-64: 32-bit write zero-extends upper 32 bits!
        state_.gpr[idx] = val & 0xFFFFFFFFULL;
    } else if (size == 2) {
        state_.gpr[idx] = (state_.gpr[idx] & ~0xFFFFULL) | (val & 0xFFFFULL);
    } else if (size == 1) {
        state_.gpr[idx] = (state_.gpr[idx] & ~0xFFULL) | (val & 0xFFULL);
    }
}

u64 X86_64Cpu::readRm(int mod, int rm, u64 ea, int size, bool& ok) const {
    if (mod == 3) {
        ok = true;
        return readReg(rm, size);
    }
    u64 val = 0;
    ok = mem_.readBytes(ea, &val, static_cast<std::size_t>(size));
    return val & sizeMask(size);
}

bool X86_64Cpu::writeRm(int mod, int rm, u64 ea, int size, u64 val) {
    if (mod == 3) {
        writeReg(rm, size, val);
        return true;
    }
    return mem_.writeBytes(ea, &val, static_cast<std::size_t>(size));
}

bool X86_64Cpu::push64(u64 val) {
    state_.gpr[RSP] -= 8;
    return mem_.write(state_.gpr[RSP], val);
}

bool X86_64Cpu::pop64(u64& out) {
    if (!mem_.read(state_.gpr[RSP], out)) return false;
    state_.gpr[RSP] += 8;
    return true;
}

bool X86_64Cpu::evalCondition(u8 cc) const {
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

void X86_64Cpu::updateFlagsParity(u8 lowByte) {
    u8 v = lowByte;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    state_.setFlag(RFlags::PF, (v & 1) == 0);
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

    // Multi-byte NOP (0F 1F /r)
    if (op2 == 0x1F) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad NOP ModRM"); return StepOutcome::Fault;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // RDTSC (0F 31)
    if (op2 == 0x31) {
        u64 t = state_.cycles * 16 + state_.instructionsExecuted;
        state_.gpr[RAX] = t & 0xFFFFFFFFULL;
        state_.gpr[RDX] = (t >> 32) & 0xFFFFFFFFULL;
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // CPUID (0F A2)
    if (op2 == 0xA2) {
        u32 leaf = static_cast<u32>(state_.gpr[RAX]);
        if (leaf == 0) {
            state_.gpr[RAX] = 1;
            state_.gpr[RBX] = 0x68747541u; // "Auth"
            state_.gpr[RDX] = 0x69746E65u; // "enti"
            state_.gpr[RCX] = 0x444D4163u; // "cAMD" (PS4 Jaguar!)
        } else if (leaf == 1) {
            state_.gpr[RAX] = 0x00730F01u; // AMD Jaguar family
            state_.gpr[RBX] = 0;
            state_.gpr[RCX] = (1u << 0) | (1u << 9) | (1u << 19) | (1u << 20); // SSE3/SSSE3/SSE4.1/SSE4.2
            state_.gpr[RDX] = (1u << 25) | (1u << 26); // SSE/SSE2
        } else {
            state_.gpr[RAX] = state_.gpr[RBX] = state_.gpr[RCX] = state_.gpr[RDX] = 0;
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Jcc rel32 (0F 80..8F)
    if (op2 >= 0x80 && op2 <= 0x8F) {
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
        if (!writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, 1, evalCondition(op2 & 0xF) ? 1 : 0)) {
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
        if (evalCondition(op2 & 0xF)) {
            writeReg(m.reg | (rexR ? 8 : 0), opSize, src);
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
        i64 a = signExtend(readReg(dstReg, opSize), opSize);
        i64 b = signExtend(src, opSize);
        i64 res = a * b;
        writeReg(dstReg, opSize, static_cast<u64>(res));
        bool overflow = (signExtend(static_cast<u64>(res), opSize) != res);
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
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, srcSz, ok);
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
        bool ok = false;
        u64 src = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, srcSz, ok);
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
            u64 cnt = 0;
            u64 tmp = src;
            while (tmp) { cnt += (tmp & 1); tmp >>= 1; }
            writeReg(dstReg, opSize, cnt);
            state_.setFlag(RFlags::ZF, src == 0);
        } else if (repF3 && (op2 == 0xBC || op2 == 0xBD)) {
            // TZCNT (F3 0F BC) / LZCNT (F3 0F BD)
            u64 bits = static_cast<u64>(opSize * 8);
            if (src == 0) {
                writeReg(dstReg, opSize, bits);
                state_.setFlag(RFlags::CF, true);
                state_.setFlag(RFlags::ZF, false);
            } else {
                u64 idx = 0;
                if (op2 == 0xBC) {
                    while (((src >> idx) & 1) == 0) ++idx;
                } else {
                    u64 msb = bits - 1;
                    while (((src >> (msb - idx)) & 1) == 0) ++idx;
                }
                writeReg(dstReg, opSize, idx);
                state_.setFlag(RFlags::CF, false);
                state_.setFlag(RFlags::ZF, idx == 0);
            }
        } else if (src == 0) {
            state_.setFlag(RFlags::ZF, true);
        } else {
            state_.setFlag(RFlags::ZF, false);
            u64 idx = 0;
            if (op2 == 0xBC) {
                while (((src >> idx) & 1) == 0) ++idx;
            } else {
                idx = static_cast<u64>(opSize * 8 - 1);
                while (((src >> idx) & 1) == 0) --idx;
            }
            writeReg(dstReg, opSize, idx);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // CMPXCHG r/m, r (0F B0 / B1)
    if (op2 == 0xB0 || op2 == 0xB1) {
        int sz = (op2 == 0xB1) ? opSize : 1;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad CMPXCHG ModRM"); return StepOutcome::Fault;
        }
        int rmIdx = m.rm | (rexB ? 8 : 0);
        int rIdx = m.reg | (rexR ? 8 : 0);
        bool ok = false;
        u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok);
        if (!ok) { fault("CMPXCHG read fault"); return StepOutcome::Fault; }
        u64 acc = readReg(RAX, sz);
        u64 diff = (acc - dst) & sizeMask(sz);
        updateFlagsSub(acc, dst, 0, diff, sz);
        if (acc == dst) {
            state_.setFlag(RFlags::ZF, true);
            if (!writeRm(m.mod, rmIdx, m.ea, sz, readReg(rIdx, sz))) { fault("CMPXCHG write fault"); return StepOutcome::Fault; }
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
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad XADD ModRM"); return StepOutcome::Fault;
        }
        int rmIdx = m.rm | (rexB ? 8 : 0);
        int rIdx = m.reg | (rexR ? 8 : 0);
        bool ok = false;
        u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok);
        if (!ok) { fault("XADD read fault"); return StepOutcome::Fault; }
        u64 src = readReg(rIdx, sz);
        u64 sum = (dst + src) & sizeMask(sz);
        updateFlagsAdd(dst, src, 0, sum, sz);
        writeReg(rIdx, sz, dst);
        if (!writeRm(m.mod, rmIdx, m.ea, sz, sum)) { fault("XADD write fault"); return StepOutcome::Fault; }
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
        if (op66 && op3 == 0x40) { // PMULLD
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

    // ---- SSE / SSE2 instructions ----
    auto loadXmmRm = [&](const ModRM& m, int srcX, int bytes, XmmReg& out) -> bool {
        if (m.mod == 3) { out = state_.xmm[srcX]; return true; }
        out = XmmReg{};
        return mem_.readBytes(m.ea, out.bytes, static_cast<std::size_t>(bytes));
    };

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
        auto applyF32 = [&](f32 a, f32 b) -> f32 {
            switch (op2) {
                case 0x51: return std::sqrt(b);
                case 0x52: return 1.0f / std::sqrt(b);
                case 0x53: return 1.0f / b;
                case 0x58: return a + b;
                case 0x59: return a * b;
                case 0x5C: return a - b;
                case 0x5D: return std::min(a, b);
                case 0x5E: return a / b;
                case 0x5F: return std::max(a, b);
                default: return a;
            }
        };
        auto applyF64 = [&](f64 a, f64 b) -> f64 {
            switch (op2) {
                case 0x51: return std::sqrt(b);
                case 0x58: return a + b;
                case 0x59: return a * b;
                case 0x5C: return a - b;
                case 0x5D: return std::min(a, b);
                case 0x5E: return a / b;
                case 0x5F: return std::max(a, b);
                default: return a;
            }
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
            i64 iv = 0;
            if (repF2) {
                f64 v = s.f64At(0);
                iv = (op2 == 0x2C) ? static_cast<i64>(v) : static_cast<i64>(std::llrint(v));
            } else {
                f32 v = s.f32At(0);
                iv = (op2 == 0x2C) ? static_cast<i64>(v) : static_cast<i64>(std::llrint(v));
            }
            writeReg(rIdx, rexW ? 8 : 4, static_cast<u64>(iv));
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
        if (!loadXmmRm(m, rmX, repF2 ? 8 : 4, s)) { fault("CVTSS2SD read fault"); return StepOutcome::Fault; }
        if (repF3) state_.xmm[rx].setF64At(0, static_cast<f64>(s.f32At(0)));
        else if (repF2) state_.xmm[rx].setF32At(0, static_cast<f32>(s.f64At(0)));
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
                state_.xmm[rx].setU32At(0, d.u32At(0));
                state_.xmm[rx].setU32At(1, s.u32At(0));
                state_.xmm[rx].setU32At(2, d.u32At(1));
                state_.xmm[rx].setU32At(3, s.u32At(1));
            } else if (op2 == 0x15) {
                state_.xmm[rx].setU32At(0, d.u32At(2));
                state_.xmm[rx].setU32At(1, s.u32At(2));
                state_.xmm[rx].setU32At(2, d.u32At(3));
                state_.xmm[rx].setU32At(3, s.u32At(3));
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
        for (int i = 0; i < 4; ++i) {
            if (repF3) state_.xmm[rx].setU32At(i, static_cast<u32>(static_cast<i32>(s.f32At(i))));
            else if (op66) state_.xmm[rx].setU32At(i, static_cast<u32>(static_cast<i32>(std::lrint(s.f32At(i)))));
            else state_.xmm[rx].setF32At(i, static_cast<f32>(static_cast<i32>(s.u32At(i))));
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

    // PSHUFD (66 0F 70) / SHUFPS (0F C6)
    if ((op66 && op2 == 0x70) || op2 == 0xC6) {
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
            for (int i = 0; i < 4; ++i) state_.xmm[rx].setU32At(i, s.u32At((imm >> (i * 2)) & 3));
        } else {
            state_.xmm[rx].setU32At(0, dst.u32At(imm & 3));
            state_.xmm[rx].setU32At(1, dst.u32At((imm >> 2) & 3));
            state_.xmm[rx].setU32At(2, s.u32At((imm >> 4) & 3));
            state_.xmm[rx].setU32At(3, s.u32At((imm >> 6) & 3));
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // PSLLD/PSRLD/PSRAD imm8 (66 0F 72)
    if (op66 && op2 == 0x72) {
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, 1)) {
            fault("Bad PSHIFT ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u8 imm = static_cast<u8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated PSHIFT imm8"); return StepOutcome::Fault; }
        int rmX = m.rm | (rexB ? 8 : 0);
        for (int i = 0; i < 4; ++i) {
            u32 v = state_.xmm[rmX].u32At(i);
            if (m.reg == 2) state_.xmm[rmX].setU32At(i, imm < 32 ? (v >> imm) : 0);
            else if (m.reg == 4) state_.xmm[rmX].setU32At(i, imm < 32 ? static_cast<u32>(static_cast<i32>(v) >> imm) : (v & 0x80000000u ? 0xFFFFFFFFu : 0));
            else if (m.reg == 6) state_.xmm[rmX].setU32At(i, imm < 32 ? (v << imm) : 0);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    fault("Unsupported 0F opcode 0x" + toHex(op2, 2));
    return StepOutcome::Fault;
}

StepOutcome X86_64Cpu::step() {
    if (state_.halted) return StepOutcome::Halted;
    if (state_.faulted) return StepOutcome::Fault;

    VAddr ripStart = state_.rip;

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
            // Simulate RET from the HLE thunk
            u64 retAddr = 0;
            if (!pop64(retAddr)) {
                fault("Stack underflow returning from HLE call");
                return StepOutcome::Fault;
            }
            state_.rip = retAddr;
            state_.instructionsExecuted++;
            state_.cycles += 4;
            return StepOutcome::HleCall;
        }
    }

    if (!breakpoints_.empty() && breakpoints_.find(ripStart) != breakpoints_.end()) {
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

    // ---- Fast single-byte ops ----
    switch (op) {
        case 0x90: // NOP (or xchg r8d, eax if rexB)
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
        writeReg((op - 0xB0) | (rexB ? 8 : 0), 1, imm);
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
        bool ok = false;
        i8 disp = static_cast<i8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated Jcc rel8"); return StepOutcome::Fault; }
        VAddr next = ripStart + pos;
        state_.rip = evalCondition(op & 0xF) ? static_cast<VAddr>(static_cast<i64>(next) + disp) : next;
        return StepOutcome::Ok;
    }

    // JMP rel8 (0xEB), JMP rel32 (0xE9), CALL rel32 (0xE8)
    if (op == 0xEB) {
        bool ok = false;
        i8 disp = static_cast<i8>(readImm(code, avail, pos, 1, ok));
        if (!ok) { fault("Truncated JMP rel8"); return StepOutcome::Fault; }
        state_.rip = static_cast<VAddr>(static_cast<i64>(ripStart + pos) + disp);
        return StepOutcome::Ok;
    }
    if (op == 0xE9 || op == 0xE8) {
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
        u8 aluOp = (op >> 3) & 7;
        u8 sub = op & 7;
        if (sub <= 3) {
            int sz = (sub & 1) ? opSize : 1;
            ModRM m{};
            if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
                fault("Bad ALU ModRM"); return StepOutcome::Fault;
            }
            int rIdx = m.reg | (rexR ? 8 : 0);
            int rmIdx = m.rm | (rexB ? 8 : 0);
            bool ok = false;
            u64 out = 0; bool wb = false;
            if (sub < 2) {
                u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok);
                if (!ok) { fault("ALU read fault"); return StepOutcome::Fault; }
                u64 src = readReg(rIdx, sz);
                execAlu(aluOp, dst, src, sz, out, wb);
                if (wb && !writeRm(m.mod, rmIdx, m.ea, sz, out)) { fault("ALU write fault"); return StepOutcome::Fault; }
            } else {
                u64 src = readRm(m.mod, rmIdx, m.ea, sz, ok);
                if (!ok) { fault("ALU read fault"); return StepOutcome::Fault; }
                u64 dst = readReg(rIdx, sz);
                execAlu(aluOp, dst, src, sz, out, wb);
                if (wb) writeReg(rIdx, sz, out);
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
        int sz = (op == 0x80) ? 1 : opSize;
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
        u64 dst = readRm(m.mod, rmIdx, m.ea, sz, ok);
        if (!ok) { fault("GRP1 read fault"); return StepOutcome::Fault; }
        u64 out = 0; bool wb = false;
        execAlu(m.reg, dst, imm, sz, out, wb);
        if (wb && !writeRm(m.mod, rmIdx, m.ea, sz, out)) { fault("GRP1 write fault"); return StepOutcome::Fault; }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // TEST (0x84/0x85/0xA8/0xA9)
    if (op == 0x84 || op == 0x85) {
        int sz = (op == 0x85) ? opSize : 1;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad TEST ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 a = readRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, sz, ok);
        if (!ok) { fault("TEST read fault"); return StepOutcome::Fault; }
        updateFlagsLogic(a & readReg(m.reg | (rexR ? 8 : 0), sz), sz);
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
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad XCHG ModRM"); return StepOutcome::Fault;
        }
        int rIdx = m.reg | (rexR ? 8 : 0);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        bool ok = false;
        u64 a = readRm(m.mod, rmIdx, m.ea, sz, ok);
        if (!ok) { fault("XCHG read fault"); return StepOutcome::Fault; }
        u64 b = readReg(rIdx, sz);
        if (!writeRm(m.mod, rmIdx, m.ea, sz, b)) { fault("XCHG write fault"); return StepOutcome::Fault; }
        writeReg(rIdx, sz, a);
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOV r/m, r and r, r/m (0x88..0x8B)
    if (op >= 0x88 && op <= 0x8B) {
        int sz = (op & 1) ? opSize : 1;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart)) {
            fault("Bad MOV ModRM"); return StepOutcome::Fault;
        }
        int rIdx = m.reg | (rexR ? 8 : 0);
        int rmIdx = m.rm | (rexB ? 8 : 0);
        if (op < 0x8A) {
            if (!writeRm(m.mod, rmIdx, m.ea, sz, readReg(rIdx, sz))) { fault("MOV write fault"); return StepOutcome::Fault; }
        } else {
            bool ok = false;
            u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok);
            if (!ok) { fault("MOV read fault"); return StepOutcome::Fault; }
            writeReg(rIdx, sz, v);
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // MOV r/m, imm (0xC6 / 0xC7)
    if (op == 0xC6 || op == 0xC7) {
        int sz = (op == 0xC7) ? opSize : 1;
        int immSz = (sz == 8) ? 4 : sz;
        ModRM m{};
        if (!decodeModRM(code, avail, pos, rexB, rexX, addr32, segOverride, m, ripStart, immSz)) {
            fault("Bad MOV imm ModRM"); return StepOutcome::Fault;
        }
        bool ok = false;
        u64 imm = readImm(code, avail, pos, immSz, ok);
        if (!ok) { fault("Truncated MOV imm"); return StepOutcome::Fault; }
        if (sz == 8) imm = static_cast<u64>(signExtend(imm, 4));
        if (!writeRm(m.mod, m.rm | (rexB ? 8 : 0), m.ea, sz, imm)) { fault("MOV imm write fault"); return StepOutcome::Fault; }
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
        i64 res = signExtend(src, opSize) * signExtend(imm, immSz);
        writeReg(m.reg | (rexR ? 8 : 0), opSize, static_cast<u64>(res));
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Shifts / Rotates (0xC0/C1/D0/D1/D2/D3)
    if (op == 0xC0 || op == 0xC1 || op == 0xD0 || op == 0xD1 || op == 0xD2 || op == 0xD3) {
        int sz = (op & 1) ? opSize : 1;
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
        u64 v = readRm(m.mod, rmIdx, m.ea, sz, ok);
        if (!ok) { fault("Shift read fault"); return StepOutcome::Fault; }
        u64 mask = sizeMask(sz);
        u64 res = v;
        if (count > 0) {
            switch (m.reg) {
                case 0: { // ROL
                    u64 c = count % static_cast<u64>(bits);
                    res = ((v << c) | (v >> (bits - c))) & mask;
                    state_.setFlag(RFlags::CF, (res & 1) != 0);
                    break;
                }
                case 1: { // ROR
                    u64 c = count % static_cast<u64>(bits);
                    res = ((v >> c) | (v << (bits - c))) & mask;
                    state_.setFlag(RFlags::CF, (res & signBit(sz)) != 0);
                    break;
                }
                case 4: // SHL
                case 6:
                    state_.setFlag(RFlags::CF, ((v >> (bits - count)) & 1) != 0);
                    res = (v << count) & mask;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, ((v >> (bits - count)) & 1) != 0);
                    break;
                case 5: { // SHR
                    bool cf = ((v >> (count - 1)) & 1) != 0;
                    res = (v & mask) >> count;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                    break;
                }
                case 7: { // SAR
                    i64 sv = signExtend(v, sz);
                    bool cf = ((static_cast<u64>(sv) >> (count - 1)) & 1) != 0;
                    res = static_cast<u64>(sv >> count) & mask;
                    updateFlagsLogic(res, sz);
                    state_.setFlag(RFlags::CF, cf);
                    break;
                }
                default: break;
            }
            if (!writeRm(m.mod, rmIdx, m.ea, sz, res)) { fault("Shift write fault"); return StepOutcome::Fault; }
        }
        state_.rip = ripStart + pos;
        return StepOutcome::Ok;
    }

    // Group 3 (0xF6 / 0xF7): TEST, NOT, NEG, MUL, IMUL, DIV, IDIV
    if (op == 0xF6 || op == 0xF7) {
        int sz = (op == 0xF7) ? opSize : 1;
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
        u64 val = readRm(m.mod, rmIdx, m.ea, sz, ok);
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
                if (!writeRm(m.mod, rmIdx, m.ea, sz, (~val) & mask)) { fault("NOT write fault"); return StepOutcome::Fault; }
                break;
            case 3: { // NEG
                u64 res = (0ULL - val) & mask;
                updateFlagsSub(0, val, 0, res, sz);
                state_.setFlag(RFlags::CF, val != 0);
                if (!writeRm(m.mod, rmIdx, m.ea, sz, res)) { fault("NEG write fault"); return StepOutcome::Fault; }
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
                if (val == 0) { fault("Integer divide by zero"); return StepOutcome::Fault; }
                if (sz == 8) {
                    unsigned __int128 num = (static_cast<unsigned __int128>(state_.gpr[RDX]) << 64) | state_.gpr[RAX];
                    state_.gpr[RAX] = static_cast<u64>(num / val);
                    state_.gpr[RDX] = static_cast<u64>(num % val);
                } else if (sz == 4) {
                    u64 num = ((state_.gpr[RDX] & 0xFFFFFFFFULL) << 32) | (state_.gpr[RAX] & 0xFFFFFFFFULL);
                    state_.gpr[RAX] = static_cast<u32>(num / val);
                    state_.gpr[RDX] = static_cast<u32>(num % val);
                } else if (sz == 2) {
                    u32 num = ((state_.gpr[RDX] & 0xFFFFu) << 16) | (state_.gpr[RAX] & 0xFFFFu);
                    writeReg(RAX, 2, num / val);
                    writeReg(RDX, 2, num % val);
                } else {
                    u16 num = static_cast<u16>(state_.gpr[RAX] & 0xFFFFu);
                    writeReg(RAX, 2, ((num % val) << 8) | ((num / val) & 0xFFu));
                }
                break;
            }
            case 7: { // IDIV
                if (val == 0) { fault("Signed divide by zero"); return StepOutcome::Fault; }
                if (sz == 8) {
                    __int128 num = (static_cast<__int128>(static_cast<i64>(state_.gpr[RDX])) << 64) | state_.gpr[RAX];
                    i64 den = static_cast<i64>(val);
                    state_.gpr[RAX] = static_cast<u64>(num / den);
                    state_.gpr[RDX] = static_cast<u64>(num % den);
                } else if (sz == 4) {
                    i64 num = (static_cast<i64>(static_cast<i32>(state_.gpr[RDX])) << 32) | (state_.gpr[RAX] & 0xFFFFFFFFULL);
                    i32 den = static_cast<i32>(val);
                    state_.gpr[RAX] = static_cast<u32>(static_cast<i32>(num / den));
                    state_.gpr[RDX] = static_cast<u32>(static_cast<i32>(num % den));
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
        int sz = (op & 1) ? opSize : 1;
        i64 delta = state_.flag(RFlags::DF) ? -sz : sz;
        bool isRep = (repF3 || repF2);
        u64 count = isRep ? state_.gpr[RCX] : 1;
        while (count > 0) {
            if (op == 0xA4 || op == 0xA5) {
                u64 v = 0;
                if (!mem_.readBytes(state_.gpr[RSI], &v, static_cast<std::size_t>(sz))) { fault("MOVS read fault"); return StepOutcome::Fault; }
                if (!mem_.writeBytes(state_.gpr[RDI], &v, static_cast<std::size_t>(sz))) { fault("MOVS write fault"); return StepOutcome::Fault; }
                state_.gpr[RSI] = static_cast<u64>(static_cast<i64>(state_.gpr[RSI]) + delta);
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
            } else if (op == 0xAA || op == 0xAB) {
                u64 v = readReg(RAX, sz);
                if (!mem_.writeBytes(state_.gpr[RDI], &v, static_cast<std::size_t>(sz))) { fault("STOS write fault"); return StepOutcome::Fault; }
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
            } else if (op == 0xA6 || op == 0xA7) {
                u64 a = 0, b = 0;
                if (!mem_.readBytes(state_.gpr[RSI], &a, static_cast<std::size_t>(sz)) ||
                    !mem_.readBytes(state_.gpr[RDI], &b, static_cast<std::size_t>(sz))) {
                    fault("CMPS read fault"); return StepOutcome::Fault;
                }
                updateFlagsSub(a, b, 0, (a - b) & sizeMask(sz), sz);
                state_.gpr[RSI] = static_cast<u64>(static_cast<i64>(state_.gpr[RSI]) + delta);
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
                --count;
                if (isRep) state_.gpr[RCX] = count;
                if ((repF3 && !state_.flag(RFlags::ZF)) || (repF2 && state_.flag(RFlags::ZF))) break;
                continue;
            } else { // SCAS
                u64 a = readReg(RAX, sz), b = 0;
                if (!mem_.readBytes(state_.gpr[RDI], &b, static_cast<std::size_t>(sz))) { fault("SCAS read fault"); return StepOutcome::Fault; }
                updateFlagsSub(a, b, 0, (a - b) & sizeMask(sz), sz);
                state_.gpr[RDI] = static_cast<u64>(static_cast<i64>(state_.gpr[RDI]) + delta);
                --count;
                if (isRep) state_.gpr[RCX] = count;
                if ((repF3 && !state_.flag(RFlags::ZF)) || (repF2 && state_.flag(RFlags::ZF))) break;
                continue;
            }
            --count;
            if (isRep) state_.gpr[RCX] = count;
        }
        state_.rip = ripStart + pos;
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
    u64 executed = 0;
    StepOutcome last = StepOutcome::Ok;
    while (executed < maxInstructions) {
        last = step();
        ++executed;
        if (last == StepOutcome::Halted || last == StepOutcome::Fault || last == StepOutcome::Breakpoint) {
            break;
        }
    }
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
