#include "gunther/cpu/jit/ir.h"

#include <array>
#include <bit>
#include <unordered_map>

namespace gunther::jit {

namespace {

bool hasSideEffect(IrOp op) {
    switch (op) {
        case IrOp::WriteGpr:
        case IrOp::WriteXmm:
        case IrOp::WriteYmmHi:
        case IrOp::ZeroUpperYmm:
        case IrOp::WriteFlag:
        case IrOp::Store:
        case IrOp::Fence:
        case IrOp::AtomicCas:
        case IrOp::FallbackStep:
        case IrOp::BranchIf:
        case IrOp::ExitBlock:
        case IrOp::ExitHle:
        case IrOp::ExitSyscall:
        case IrOp::ExitHalt:
        case IrOp::ComputeFlagsAdd:
        case IrOp::ComputeFlagsSub:
        case IrOp::ComputeFlagsLogic:
        case IrOp::VecAddF32:
        case IrOp::VecSubF32:
        case IrOp::VecMulF32:
        case IrOp::VecDivF32:
        case IrOp::VecFmaF32:
        case IrOp::VecMinF32:
        case IrOp::VecMaxF32:
        case IrOp::VecSqrtF32:
        case IrOp::VecAnd:
        case IrOp::VecOr:
        case IrOp::VecXor:
        case IrOp::VecAddI32:
        case IrOp::VecSubI32:
        case IrOp::VecRsqrtF32:
        case IrOp::VecRcpF32:
        case IrOp::VecShuffleF32:
            return true;
        default:
            return false;
    }
}

bool isFlagProducer(IrOp op) {
    return op == IrOp::ComputeFlagsAdd ||
           op == IrOp::ComputeFlagsSub ||
           op == IrOp::ComputeFlagsLogic ||
           op == IrOp::WriteFlag;
}

u64 maskForSize(u8 byteSize) {
    switch (byteSize) {
        case 1: return 0xFFULL;
        case 2: return 0xFFFFULL;
        case 4: return 0xFFFFFFFFULL;
        default: return ~0ULL;
    }
}

u64 signExtendVal(u64 val, u8 fromBytes, u8 toBytes) {
    i64 s = 0;
    if (fromBytes == 1) s = static_cast<i8>(val & 0xFFu);
    else if (fromBytes == 2) s = static_cast<i16>(val & 0xFFFFu);
    else if (fromBytes == 4) s = static_cast<i32>(val & 0xFFFFFFFFu);
    else s = static_cast<i64>(val);
    return static_cast<u64>(s) & maskForSize(toBytes);
}

u64 bswapVal(u64 v, u8 sz) {
    if (sz == 8) {
        return ((v & 0x00000000000000FFULL) << 56) | ((v & 0x000000000000FF00ULL) << 40) |
               ((v & 0x0000000000FF0000ULL) << 24) | ((v & 0x00000000FF000000ULL) << 8)  |
               ((v & 0x000000FF00000000ULL) >> 8)  | ((v & 0x0000FF0000000000ULL) >> 24) |
               ((v & 0x00FF000000000000ULL) >> 40) | ((v & 0xFF00000000000000ULL) >> 56);
    }
    u32 x = static_cast<u32>(v);
    return ((x & 0xFFu) << 24) | ((x & 0xFF00u) << 8) | ((x & 0xFF0000u) >> 8) | ((x >> 24) & 0xFFu);
}

} // namespace

IrOptStats optimizeIrBlock(IrBlock& block) {
    IrOptStats stats{};
    auto& insts = block.insts;
    if (insts.empty()) return stats;

    ValueId nextValId = static_cast<ValueId>(insts.size());
    for (const auto& ins : insts) {
        if (ins.dst != kInvalidValue && ins.dst >= nextValId) nextValId = ins.dst + 1;
    }

    // Pass 1: Store-to-load GPR forwarding, ReadGpr CSE, dead WriteGpr overwrite elimination,
    // constant tracking + folding, algebraic identities, and power-of-2 strength reduction.
    std::unordered_map<ValueId, u64> constMap;
    std::unordered_map<ValueId, ValueId> aliasMap;
    std::unordered_map<ValueId, u8> defSize;
    constMap.reserve(insts.size());
    aliasMap.reserve(insts.size());
    defSize.reserve(insts.size());

    struct GprDef {
        ValueId val = kInvalidValue;
        u8 byteSize = 0;
    };
    constexpr std::size_t kNoWrite = ~std::size_t{0};
    std::array<GprDef, 16> lastGprVal{};
    std::array<std::size_t, 16> pendingWriteIdx{};
    pendingWriteIdx.fill(kNoWrite);

    auto clearGprState = [&]() {
        lastGprVal.fill(GprDef{});
        pendingWriteIdx.fill(kNoWrite);
    };

    auto resolveAlias = [&](ValueId v) -> ValueId {
        for (int hops = 0; hops < 16; ++hops) {
            auto it = aliasMap.find(v);
            if (it == aliasMap.end() || it->second == v) break;
            v = it->second;
        }
        return v;
    };

    std::vector<IrInst> outInsts;
    outInsts.reserve(insts.size() + 8);
    auto pushOut = [&](const IrInst& x) {
        if (x.dst != kInvalidValue) defSize[x.dst] = x.byteSize;
        outInsts.push_back(x);
    };

    for (auto ins : insts) {
        if (ins.dead) {
            outInsts.push_back(ins);
            continue;
        }
        if (ins.a != kInvalidValue) ins.a = resolveAlias(ins.a);
        if (ins.b != kInvalidValue) ins.b = resolveAlias(ins.b);
        if (ins.c != kInvalidValue) ins.c = resolveAlias(ins.c);

        if (ins.op == IrOp::FallbackStep || ins.op == IrOp::ExitHle ||
            ins.op == IrOp::ExitSyscall || ins.op == IrOp::ExitBlock ||
            ins.op == IrOp::ExitHalt || ins.op == IrOp::BranchIf) {
            clearGprState();
            outInsts.push_back(ins);
            continue;
        }

        if (ins.op == IrOp::ReadGpr) {
            u8 r = ins.reg & 15u;
            const auto& prev = lastGprVal[r];
            if (prev.val != kInvalidValue) {
                ValueId pv = resolveAlias(prev.val);
                auto cit = constMap.find(pv);
                if (cit != constMap.end() && prev.byteSize >= 4) {
                    u64 cval = cit->second & maskForSize(prev.byteSize) & maskForSize(ins.byteSize);
                    ins.op = IrOp::Const64;
                    ins.imm = cval;
                    constMap[ins.dst] = cval;
                    stats.constantsFolded++;
                    pushOut(ins);
                    continue;
                }
                if (prev.byteSize == ins.byteSize) {
                    // Only alias directly when pv cannot carry dirty upper bits beyond ins.byteSize.
                    auto dit = defSize.find(pv);
                    if (ins.byteSize == 8 || (dit != defSize.end() && dit->second <= ins.byteSize)) {
                        aliasMap[ins.dst] = pv;
                        stats.algebraicSimplified++;
                        continue;
                    }
                }
            }
            // Genuine load from CpuState: any prior pending write to this GPR is observable and must stay live.
            pendingWriteIdx[r] = kNoWrite;
            lastGprVal[r] = GprDef{ins.dst, ins.byteSize};
            pushOut(ins);
            continue;
        }

        if (ins.op == IrOp::WriteGpr) {
            u8 r = ins.reg & 15u;
            if (ins.byteSize >= 4) {
                // Full 32-bit or 64-bit write supersedes any unread prior WriteGpr to the same register.
                if (pendingWriteIdx[r] != kNoWrite) {
                    outInsts[pendingWriteIdx[r]].dead = true;
                    stats.deadInstsRemoved++;
                }
                pendingWriteIdx[r] = outInsts.size();
                lastGprVal[r] = GprDef{ins.a, ins.byteSize};
            } else {
                // Partial 8/16-bit write merges with prior bits; keep prior write live and stop forwarding.
                pendingWriteIdx[r] = kNoWrite;
                lastGprVal[r] = GprDef{};
            }
            outInsts.push_back(ins);
            continue;
        }

        const u64 mask = maskForSize(ins.byteSize);
        if (ins.op == IrOp::Const64) {
            constMap[ins.dst] = ins.imm & mask;
            pushOut(ins);
            continue;
        }

        // Algebraic identities for binary ops
        if ((ins.op == IrOp::Xor || ins.op == IrOp::Sub) && ins.a == ins.b && ins.a != kInvalidValue) {
            ins.op = IrOp::Const64;
            ins.a = ins.b = kInvalidValue;
            ins.imm = 0;
            constMap[ins.dst] = 0;
            stats.algebraicSimplified++;
            pushOut(ins);
            continue;
        }
        auto ca = constMap.find(ins.a);
        auto cb = constMap.find(ins.b);
        if (ca != constMap.end() && cb != constMap.end()) {
            u64 av = ca->second;
            u64 bv = cb->second;
            u32 bits = (ins.byteSize == 8) ? 64u : 32u;
            u32 sh = static_cast<u32>(bv) & (bits - 1u);
            bool folded = true;
            u64 out = 0;
            switch (ins.op) {
                case IrOp::Add: out = (av + bv) & mask; break;
                case IrOp::Sub: out = (av - bv) & mask; break;
                case IrOp::Mul:
                case IrOp::IMul: out = (av * bv) & mask; break;
                case IrOp::And: out = (av & bv) & mask; break;
                case IrOp::Or:  out = (av | bv) & mask; break;
                case IrOp::Xor: out = (av ^ bv) & mask; break;
                case IrOp::Shl: out = (av << sh) & mask; break;
                case IrOp::Shr: out = ((av & mask) >> sh) & mask; break;
                case IrOp::Sar:
                    out = (ins.byteSize == 8)
                              ? static_cast<u64>(static_cast<i64>(av) >> sh)
                              : static_cast<u32>(static_cast<i32>(av) >> sh);
                    break;
                case IrOp::Ror: {
                    u64 vm = av & mask;
                    out = (sh == 0) ? vm : (((vm >> sh) | (vm << (bits - sh))) & mask);
                    break;
                }
                default: folded = false; break;
            }
            if (folded) {
                ins.op = IrOp::Const64;
                ins.a = ins.b = kInvalidValue;
                ins.imm = out;
                constMap[ins.dst] = out;
                stats.constantsFolded++;
                pushOut(ins);
                continue;
            }
        }
        if ((ins.op == IrOp::Add || ins.op == IrOp::Sub || ins.op == IrOp::Or || ins.op == IrOp::Xor) &&
            cb != constMap.end() && cb->second == 0 && ins.a != kInvalidValue) {
            aliasMap[ins.dst] = ins.a;
            stats.algebraicSimplified++;
            continue;
        }
        if ((ins.op == IrOp::Add || ins.op == IrOp::Or || ins.op == IrOp::Xor) &&
            ca != constMap.end() && ca->second == 0 && ins.b != kInvalidValue) {
            aliasMap[ins.dst] = ins.b;
            stats.algebraicSimplified++;
            continue;
        }
        if ((ins.op == IrOp::And || ins.op == IrOp::Or) && ins.a == ins.b && ins.a != kInvalidValue) {
            aliasMap[ins.dst] = ins.a;
            stats.algebraicSimplified++;
            continue;
        }
        if (ins.op == IrOp::And && ((cb != constMap.end() && cb->second == mask) && ins.a != kInvalidValue)) {
            aliasMap[ins.dst] = ins.a;
            stats.algebraicSimplified++;
            continue;
        }
        if (ins.op == IrOp::And && ((ca != constMap.end() && ca->second == mask) && ins.b != kInvalidValue)) {
            aliasMap[ins.dst] = ins.b;
            stats.algebraicSimplified++;
            continue;
        }
        if (ins.op == IrOp::And && ((cb != constMap.end() && cb->second == 0) || (ca != constMap.end() && ca->second == 0))) {
            ins.op = IrOp::Const64;
            ins.a = ins.b = kInvalidValue;
            ins.imm = 0;
            constMap[ins.dst] = 0;
            stats.algebraicSimplified++;
            pushOut(ins);
            continue;
        }
        if ((ins.op == IrOp::Shl || ins.op == IrOp::Shr || ins.op == IrOp::Sar || ins.op == IrOp::Ror) &&
            cb != constMap.end() && ins.a != kInvalidValue) {
            u32 shMask = (ins.byteSize == 8) ? 63u : 31u;
            if ((cb->second & shMask) == 0) {
                aliasMap[ins.dst] = ins.a;
                stats.algebraicSimplified++;
                continue;
            }
        }
        if ((ins.op == IrOp::Mul || ins.op == IrOp::IMul)) {
            if ((cb != constMap.end() && cb->second == 0) || (ca != constMap.end() && ca->second == 0)) {
                ins.op = IrOp::Const64;
                ins.a = ins.b = kInvalidValue;
                ins.imm = 0;
                constMap[ins.dst] = 0;
                stats.algebraicSimplified++;
                pushOut(ins);
                continue;
            }
            if (cb != constMap.end() && cb->second == 1 && ins.a != kInvalidValue) {
                aliasMap[ins.dst] = ins.a;
                stats.algebraicSimplified++;
                continue;
            }
            if (ca != constMap.end() && ca->second == 1 && ins.b != kInvalidValue) {
                aliasMap[ins.dst] = ins.b;
                stats.algebraicSimplified++;
                continue;
            }
            // Strength reduction: multiply by power of 2 -> add (for *2) or shl (for *2^k)
            const bool rhsPow2 = (cb != constMap.end() && cb->second > 1 && std::has_single_bit(cb->second & mask));
            const bool lhsPow2 = (!rhsPow2 && ca != constMap.end() && ca->second > 1 && std::has_single_bit(ca->second & mask));
            if (rhsPow2 || lhsPow2) {
                ValueId xVal = rhsPow2 ? ins.a : ins.b;
                u64 factor = (rhsPow2 ? cb->second : ca->second) & mask;
                u32 shift = static_cast<u32>(std::countr_zero(factor));
                if (shift == 1) {
                    ins.op = IrOp::Add;
                    ins.a = xVal;
                    ins.b = xVal;
                    stats.algebraicSimplified++;
                    pushOut(ins);
                    continue;
                }
                IrInst shC{};
                shC.op = IrOp::Const64;
                shC.type = ins.type;
                shC.dst = nextValId++;
                shC.imm = shift;
                shC.byteSize = ins.byteSize;
                constMap[shC.dst] = shift;
                pushOut(shC);

                ins.op = IrOp::Shl;
                ins.a = xVal;
                ins.b = shC.dst;
                stats.algebraicSimplified++;
                pushOut(ins);
                continue;
            }
        }
        if (ca != constMap.end()) {
            if (ins.op == IrOp::Not || ins.op == IrOp::Neg || ins.op == IrOp::Bswap ||
                ins.op == IrOp::ZExt || ins.op == IrOp::SExt) {
                u64 out = 0;
                if (ins.op == IrOp::Not) out = (~ca->second) & mask;
                else if (ins.op == IrOp::Neg) out = (0ULL - ca->second) & mask;
                else if (ins.op == IrOp::Bswap) out = bswapVal(ca->second, ins.byteSize);
                else if (ins.op == IrOp::ZExt) out = ca->second & maskForSize(static_cast<u8>(ins.imm));
                else out = signExtendVal(ca->second, static_cast<u8>(ins.imm), ins.byteSize);
                ins.op = IrOp::Const64;
                ins.a = ins.b = kInvalidValue;
                ins.imm = out;
                constMap[ins.dst] = out;
                stats.constantsFolded++;
                pushOut(ins);
                continue;
            }
        }
        pushOut(ins);
    }
    insts.swap(outInsts);

    // Pass 2: Reverse Lazy Dead-Flag Elimination
    u8 liveFlags = block.liveFlagsOut;
    for (std::size_t idx = insts.size(); idx-- > 0;) {
        auto& ins = insts[idx];
        if (ins.dead) continue;
        if (ins.op == IrOp::FallbackStep || ins.op == IrOp::ExitHle || ins.op == IrOp::ExitSyscall) {
            liveFlags = IrFlag::All;
            continue;
        }
        if (isFlagProducer(ins.op)) {
            if ((ins.flagsWritten & liveFlags) == 0) {
                ins.dead = true;
                stats.deadFlagsEliminated++;
                continue;
            }
            // Kill flags fully overwritten by this instruction before propagating upward
            liveFlags = static_cast<u8>((liveFlags & ~ins.flagsWritten) | ins.flagsRead);
        } else {
            liveFlags |= ins.flagsRead;
        }
    }

    // Pass 3: Dead Instruction Elimination (for pure SSA values with zero uses)
    std::unordered_map<ValueId, u32> useCount;
    useCount.reserve(insts.size());
    for (const auto& ins : insts) {
        if (ins.dead) continue;
        if (ins.a != kInvalidValue) useCount[ins.a]++;
        if (ins.b != kInvalidValue) useCount[ins.b]++;
        if (ins.c != kInvalidValue) useCount[ins.c]++;
    }
    for (std::size_t idx = insts.size(); idx-- > 0;) {
        auto& ins = insts[idx];
        if (ins.dead || hasSideEffect(ins.op)) continue;
        if (ins.dst != kInvalidValue && useCount[ins.dst] == 0) {
            ins.dead = true;
            stats.deadInstsRemoved++;
            if (ins.a != kInvalidValue && useCount[ins.a] > 0) useCount[ins.a]--;
            if (ins.b != kInvalidValue && useCount[ins.b] > 0) useCount[ins.b]--;
            if (ins.c != kInvalidValue && useCount[ins.c] > 0) useCount[ins.c]--;
        }
    }

    return stats;
}

} // namespace gunther::jit
