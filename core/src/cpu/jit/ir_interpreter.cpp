#include "gunther/cpu/jit/ir_interpreter.h"
#include "gunther/memory/memory_manager.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace gunther::jit {

namespace {

inline f32 flushSubnormalF32(f32 x) {
    u32 bits = std::bit_cast<u32>(x);
    if ((bits & 0x7F800000u) == 0u && (bits & 0x007FFFFFu) != 0u) [[unlikely]] {
        return std::bit_cast<f32>(bits & 0x80000000u);
    }
    return x;
}

u64 maskSize(u64 v, u8 sz) {
    switch (sz) {
        case 1: return v & 0xFFULL;
        case 2: return v & 0xFFFFULL;
        case 4: return v & 0xFFFFFFFFULL;
        default: return v;
    }
}

bool evenParity(u8 b) {
    b ^= b >> 4;
    b ^= b >> 2;
    b ^= b >> 1;
    return (b & 1u) == 0;
}

bool evalCc(const CpuState& st, u8 cc) {
    bool cf = st.flag(RFlags::CF);
    bool pf = st.flag(RFlags::PF);
    bool zf = st.flag(RFlags::ZF);
    bool sf = st.flag(RFlags::SF);
    bool of = st.flag(RFlags::OF);
    switch (cc & 0xFu) {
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

void updateLogicFlags(CpuState& st, u64 res, u8 sz) {
    u64 m = maskSize(res, sz);
    u64 signBit = 1ULL << (sz * 8 - 1);
    st.setFlag(RFlags::CF, false);
    st.setFlag(RFlags::OF, false);
    st.setFlag(RFlags::AF, false);
    st.setFlag(RFlags::ZF, m == 0);
    st.setFlag(RFlags::SF, (m & signBit) != 0);
    st.setFlag(RFlags::PF, evenParity(static_cast<u8>(m & 0xFFu)));
}

void updateAddFlags(CpuState& st, u64 a, u64 b, u64 res, u8 sz) {
    u64 am = maskSize(a, sz), bm = maskSize(b, sz), rm = maskSize(res, sz);
    u64 signBit = 1ULL << (sz * 8 - 1);
    st.setFlag(RFlags::CF, rm < am);
    st.setFlag(RFlags::OF, ((~(am ^ bm) & (am ^ rm)) & signBit) != 0);
    st.setFlag(RFlags::AF, (((am ^ bm ^ rm) & 0x10u) != 0));
    st.setFlag(RFlags::ZF, rm == 0);
    st.setFlag(RFlags::SF, (rm & signBit) != 0);
    st.setFlag(RFlags::PF, evenParity(static_cast<u8>(rm & 0xFFu)));
}

void updateSubFlags(CpuState& st, u64 a, u64 b, u64 res, u8 sz) {
    u64 am = maskSize(a, sz), bm = maskSize(b, sz), rm = maskSize(res, sz);
    u64 signBit = 1ULL << (sz * 8 - 1);
    st.setFlag(RFlags::CF, am < bm);
    st.setFlag(RFlags::OF, (((am ^ bm) & (am ^ rm)) & signBit) != 0);
    st.setFlag(RFlags::AF, (((am ^ bm ^ rm) & 0x10u) != 0));
    st.setFlag(RFlags::ZF, rm == 0);
    st.setFlag(RFlags::SF, (rm & signBit) != 0);
    st.setFlag(RFlags::PF, evenParity(static_cast<u8>(rm & 0xFFu)));
}

} // namespace

IrExecResult executeIrBlock(const IrBlock& block, CpuState& state, MemoryManager& mem) {
    IrExecResult out{};
    out.ok = true;
    out.nextRip = block.endRip;
    std::unordered_map<ValueId, u64> vals;
    vals.reserve(block.insts.size() + 4);

    auto getVal = [&](ValueId id) -> u64 {
        auto it = vals.find(id);
        return it == vals.end() ? 0 : it->second;
    };

    for (const auto& ins : block.insts) {
        if (ins.dead || ins.op == IrOp::Nop) continue;
        out.instsExecuted++;
        switch (ins.op) {
            case IrOp::Const64:
                vals[ins.dst] = maskSize(ins.imm, ins.byteSize);
                break;

            case IrOp::ReadGpr:
                vals[ins.dst] = maskSize(state.gpr[ins.reg & 15u], ins.byteSize);
                break;

            case IrOp::WriteGpr:
                if (ins.byteSize == 8) {
                    state.gpr[ins.reg & 15u] = getVal(ins.a);
                } else if (ins.byteSize == 4) {
                    state.gpr[ins.reg & 15u] = maskSize(getVal(ins.a), 4);
                } else {
                    u64 m = maskSize(~0ULL, ins.byteSize);
                    state.gpr[ins.reg & 15u] = (state.gpr[ins.reg & 15u] & ~m) | (getVal(ins.a) & m);
                }
                break;

            case IrOp::Add:
                vals[ins.dst] = maskSize(getVal(ins.a) + getVal(ins.b), ins.byteSize);
                break;

            case IrOp::Sub:
                vals[ins.dst] = maskSize(getVal(ins.a) - getVal(ins.b), ins.byteSize);
                break;

            case IrOp::Mul:
            case IrOp::IMul:
                vals[ins.dst] = maskSize(getVal(ins.a) * getVal(ins.b), ins.byteSize);
                break;

            case IrOp::And:
                vals[ins.dst] = maskSize(getVal(ins.a) & getVal(ins.b), ins.byteSize);
                break;

            case IrOp::Or:
                vals[ins.dst] = maskSize(getVal(ins.a) | getVal(ins.b), ins.byteSize);
                break;

            case IrOp::Xor:
                vals[ins.dst] = maskSize(getVal(ins.a) ^ getVal(ins.b), ins.byteSize);
                break;

            case IrOp::Not:
                vals[ins.dst] = maskSize(~getVal(ins.a), ins.byteSize);
                break;

            case IrOp::Neg:
                vals[ins.dst] = maskSize(0ULL - getVal(ins.a), ins.byteSize);
                break;

            case IrOp::ZExt:
                vals[ins.dst] = maskSize(getVal(ins.a), static_cast<u8>(ins.imm)) & maskSize(~0ULL, ins.byteSize);
                break;

            case IrOp::SExt: {
                u64 v = getVal(ins.a);
                i64 sv = 0;
                if (ins.imm == 1) sv = static_cast<i8>(v & 0xFFu);
                else if (ins.imm == 2) sv = static_cast<i16>(v & 0xFFFFu);
                else if (ins.imm == 4) sv = static_cast<i32>(v & 0xFFFFFFFFu);
                else sv = static_cast<i64>(v);
                vals[ins.dst] = maskSize(static_cast<u64>(sv), ins.byteSize);
                break;
            }

            case IrOp::Select: {
                bool cond = false;
                if (ins.c != kInvalidValue) {
                    const u8 condSz = ins.imm ? static_cast<u8>(ins.imm) : ins.byteSize;
                    cond = (maskSize(getVal(ins.c), condSz) == 0);
                } else {
                    cond = evalCc(state, ins.reg);
                }
                vals[ins.dst] = cond
                                    ? maskSize(getVal(ins.a), ins.byteSize)
                                    : maskSize(getVal(ins.b), ins.byteSize);
                break;
            }

            case IrOp::Ctz: {
                const u64 m = maskSize(getVal(ins.a), ins.byteSize);
                const u32 bits = static_cast<u32>(ins.byteSize) * 8u;
                vals[ins.dst] = (m == 0) ? bits : static_cast<u64>(std::countr_zero(m));
                break;
            }

            case IrOp::Clz: {
                const u64 m = maskSize(getVal(ins.a), ins.byteSize);
                const u32 bits = static_cast<u32>(ins.byteSize) * 8u;
                vals[ins.dst] = (m == 0) ? bits : static_cast<u64>(std::countl_zero(m) - (64 - static_cast<int>(bits)));
                break;
            }

            case IrOp::WriteFlag:
                if (ins.reg == IrFlag::ZF) {
                    state.setFlag(RFlags::ZF, maskSize(getVal(ins.a), ins.byteSize) == 0);
                } else {
                    out.hitFallback = true;
                }
                break;

            case IrOp::Shl: {
                u32 sh = static_cast<u32>(getVal(ins.b)) & (ins.byteSize == 8 ? 63u : 31u);
                vals[ins.dst] = maskSize(getVal(ins.a) << sh, ins.byteSize);
                break;
            }
            case IrOp::Shr: {
                u32 sh = static_cast<u32>(getVal(ins.b)) & (ins.byteSize == 8 ? 63u : 31u);
                vals[ins.dst] = maskSize(getVal(ins.a), ins.byteSize) >> sh;
                break;
            }
            case IrOp::Sar: {
                u32 sh = static_cast<u32>(getVal(ins.b)) & (ins.byteSize == 8 ? 63u : 31u);
                if (ins.byteSize == 8) vals[ins.dst] = static_cast<u64>(static_cast<i64>(getVal(ins.a)) >> sh);
                else vals[ins.dst] = static_cast<u32>(static_cast<i32>(getVal(ins.a)) >> sh);
                break;
            }
            case IrOp::Ror: {
                u32 bits = (ins.byteSize == 8) ? 64u : 32u;
                u32 sh = static_cast<u32>(getVal(ins.b)) & (bits - 1u);
                u64 v = maskSize(getVal(ins.a), ins.byteSize);
                vals[ins.dst] = (sh == 0) ? v : maskSize((v >> sh) | (v << (bits - sh)), ins.byteSize);
                break;
            }
            case IrOp::Bswap: {
                if (ins.byteSize == 8) {
                    u64 v = getVal(ins.a);
                    vals[ins.dst] =
                        ((v & 0x00000000000000FFULL) << 56) | ((v & 0x000000000000FF00ULL) << 40) |
                        ((v & 0x0000000000FF0000ULL) << 24) | ((v & 0x00000000FF000000ULL) << 8)  |
                        ((v & 0x000000FF00000000ULL) >> 8)  | ((v & 0x0000FF0000000000ULL) >> 24) |
                        ((v & 0x00FF000000000000ULL) >> 40) | ((v & 0xFF00000000000000ULL) >> 56);
                } else {
                    u32 v = static_cast<u32>(getVal(ins.a));
                    vals[ins.dst] = ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) | ((v & 0xFF0000u) >> 8) | ((v >> 24) & 0xFFu);
                }
                break;
            }
            case IrOp::ComputeFlagsAdd:
                updateAddFlags(state, getVal(ins.a), getVal(ins.b), getVal(ins.c), ins.byteSize);
                break;

            case IrOp::ComputeFlagsSub:
                updateSubFlags(state, getVal(ins.a), getVal(ins.b), getVal(ins.c), ins.byteSize);
                break;

            case IrOp::ComputeFlagsLogic:
                updateLogicFlags(state, getVal(ins.c), ins.byteSize);
                break;

            case IrOp::Load: {
                u64 addr = getVal(ins.a);
                u64 v = 0;
                if (!mem.readBytes(addr, &v, ins.byteSize)) { out.ok = false; return out; }
                vals[ins.dst] = maskSize(v, ins.byteSize);
                break;
            }
            case IrOp::Store: {
                u64 addr = getVal(ins.a);
                u64 v = maskSize(getVal(ins.b), ins.byteSize);
                if (!mem.writeBytes(addr, &v, ins.byteSize)) { out.ok = false; return out; }
                break;
            }

            case IrOp::VecAddF32:
            case IrOp::VecSubF32:
            case IrOp::VecMulF32:
            case IrOp::VecDivF32:
            case IrOp::VecFmaF32:
            case IrOp::VecMinF32:
            case IrOp::VecMaxF32:
            case IrOp::VecSqrtF32:
            case IrOp::VecRsqrtF32:
            case IrOp::VecRcpF32:
            case IrOp::VecAnd:
            case IrOp::VecOr:
            case IrOp::VecXor:
            case IrOp::VecAddI32:
            case IrOp::VecSubI32:
            case IrOp::VecShuffleF32: {
                u8 dst = ins.reg & 15u;
                u8 aIdx = static_cast<u8>(ins.imm & 15u);
                u8 bIdx = static_cast<u8>((ins.imm >> 4) & 15u);
                const XmmReg a = state.xmm[aIdx];
                const XmmReg b = state.xmm[bIdx];
                XmmReg r{};
                if (ins.op == IrOp::VecAnd) { r.setLo64(a.lo64() & b.lo64()); r.setHi64(a.hi64() & b.hi64()); }
                else if (ins.op == IrOp::VecOr) { r.setLo64(a.lo64() | b.lo64()); r.setHi64(a.hi64() | b.hi64()); }
                else if (ins.op == IrOp::VecXor) { r.setLo64(a.lo64() ^ b.lo64()); r.setHi64(a.hi64() ^ b.hi64()); }
                else if (ins.op == IrOp::VecAddI32) {
                    for (int k = 0; k < 4; ++k) r.setU32At(k, a.u32At(k) + b.u32At(k));
                } else if (ins.op == IrOp::VecSubI32) {
                    for (int k = 0; k < 4; ++k) r.setU32At(k, a.u32At(k) - b.u32At(k));
                } else if (ins.op == IrOp::VecShuffleF32) {
                    u8 imm8 = static_cast<u8>((ins.imm >> 8) & 0xFFu);
                    r.setU32At(0, a.u32At(imm8 & 3u));
                    r.setU32At(1, a.u32At((imm8 >> 2) & 3u));
                    r.setU32At(2, b.u32At((imm8 >> 4) & 3u));
                    r.setU32At(3, b.u32At((imm8 >> 6) & 3u));
                } else {
                    const bool daz = (state.mxcsr & 0x0040u) != 0;
                    const bool ftz = (state.mxcsr & 0x8000u) != 0;
                    const XmmReg dPrev = state.xmm[dst];
                    for (int k = 0; k < 4; ++k) {
                        f32 x = a.f32At(k), y = b.f32At(k);
                        if (daz) [[unlikely]] {
                            x = flushSubnormalF32(x);
                            y = flushSubnormalF32(y);
                        }
                        f32 z = x;
                        bool applyFtz = ftz;
                        switch (ins.op) {
                            case IrOp::VecAddF32: z = x + y; break;
                            case IrOp::VecSubF32: z = x - y; break;
                            case IrOp::VecMulF32: z = x * y; break;
                            case IrOp::VecDivF32: z = x / y; break;
                            case IrOp::VecFmaF32:
                                z = std::fmaf(x, y, daz ? flushSubnormalF32(dPrev.f32At(k)) : dPrev.f32At(k));
                                break;
                            // Exact x86 MINPS/MAXPS semantics: return second operand (y) on NaN or equal signed zero.
                            case IrOp::VecMinF32: z = x < y ? x : y; applyFtz = false; break;
                            case IrOp::VecMaxF32: z = x > y ? x : y; applyFtz = false; break;
                            case IrOp::VecSqrtF32: z = std::sqrt(x); break;
                            case IrOp::VecRsqrtF32: z = 1.0f / std::sqrt(x); break;
                            case IrOp::VecRcpF32: z = 1.0f / x; break;
                            default: break;
                        }
                        if (applyFtz) [[unlikely]] z = flushSubnormalF32(z);
                        r.setF32At(k, z);
                    }
                }
                state.xmm[dst] = r;
                break;
            }

            case IrOp::BranchIf:
                if (evalCc(state, ins.reg)) {
                    out.nextRip = ins.imm;
                } else {
                    out.nextRip = block.fallthroughTarget;
                }
                state.rip = out.nextRip;
                return out;

            case IrOp::ExitHalt:
                out.halted = true;
                state.halted = true;
                state.rip = block.endRip;
                return out;

            case IrOp::FallbackStep:
                out.hitFallback = true;
                break;

            default:
                break;
        }
    }

    if (block.endsWithRet) {
        VAddr target = 0;
        if (!mem.read(state.gpr[RSP], target)) { out.ok = false; return out; }
        state.gpr[RSP] += 8;
        out.nextRip = target;
    } else if (!block.hasCondBranch && block.takenTarget != 0) {
        out.nextRip = block.takenTarget;
    }
    state.rip = out.nextRip;
    return out;
}

} // namespace gunther::jit
