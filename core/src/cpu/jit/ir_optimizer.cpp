#include "gunther/cpu/jit/ir.h"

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

} // namespace

IrOptStats optimizeIrBlock(IrBlock& block) {
    IrOptStats stats{};
    auto& insts = block.insts;
    if (insts.empty()) return stats;

    // Pass 1: Constant tracking + folding + algebraic identities (e.g. x ^ x -> 0, x + 0 -> x)
    std::unordered_map<ValueId, u64> constMap;
    std::unordered_map<ValueId, ValueId> aliasMap;
    auto resolveAlias = [&](ValueId v) -> ValueId {
        for (int hops = 0; hops < 8; ++hops) {
            auto it = aliasMap.find(v);
            if (it == aliasMap.end() || it->second == v) break;
            v = it->second;
        }
        return v;
    };

    for (auto& ins : insts) {
        if (ins.dead) continue;
        if (ins.a != kInvalidValue) ins.a = resolveAlias(ins.a);
        if (ins.b != kInvalidValue) ins.b = resolveAlias(ins.b);
        if (ins.c != kInvalidValue) ins.c = resolveAlias(ins.c);

        const u64 mask = maskForSize(ins.byteSize);
        if (ins.op == IrOp::Const64) {
            constMap[ins.dst] = ins.imm & mask;
            continue;
        }

        // Algebraic identities for binary ops
        if (ins.op == IrOp::Xor && ins.a == ins.b && ins.a != kInvalidValue) {
            ins.op = IrOp::Const64;
            ins.a = ins.b = kInvalidValue;
            ins.imm = 0;
            constMap[ins.dst] = 0;
            stats.algebraicSimplified++;
            continue;
        }
        if (ins.op == IrOp::Sub && ins.a == ins.b && ins.a != kInvalidValue) {
            ins.op = IrOp::Const64;
            ins.a = ins.b = kInvalidValue;
            ins.imm = 0;
            constMap[ins.dst] = 0;
            stats.algebraicSimplified++;
            continue;
        }
        auto ca = constMap.find(ins.a);
        auto cb = constMap.find(ins.b);
        if (ca != constMap.end() && cb != constMap.end()) {
            u64 av = ca->second;
            u64 bv = cb->second;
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
                case IrOp::Shl: out = (av << (bv & (ins.byteSize == 8 ? 63u : 31u))) & mask; break;
                case IrOp::Shr: out = ((av & mask) >> (bv & (ins.byteSize == 8 ? 63u : 31u))) & mask; break;
                default: folded = false; break;
            }
            if (folded) {
                ins.op = IrOp::Const64;
                ins.a = ins.b = kInvalidValue;
                ins.imm = out;
                constMap[ins.dst] = out;
                stats.constantsFolded++;
                continue;
            }
        }
        if ((ins.op == IrOp::Add || ins.op == IrOp::Sub || ins.op == IrOp::Or || ins.op == IrOp::Xor) &&
            cb != constMap.end() && cb->second == 0 && ins.a != kInvalidValue) {
            aliasMap[ins.dst] = ins.a;
            ins.dead = true;
            stats.algebraicSimplified++;
            continue;
        }
        if ((ins.op == IrOp::Add || ins.op == IrOp::Or || ins.op == IrOp::Xor) &&
            ca != constMap.end() && ca->second == 0 && ins.b != kInvalidValue) {
            aliasMap[ins.dst] = ins.b;
            ins.dead = true;
            stats.algebraicSimplified++;
            continue;
        }
        if ((ins.op == IrOp::And || ins.op == IrOp::Or) && ins.a == ins.b && ins.a != kInvalidValue) {
            aliasMap[ins.dst] = ins.a;
            ins.dead = true;
            stats.algebraicSimplified++;
            continue;
        }
        if (ins.op == IrOp::And && ((cb != constMap.end() && cb->second == 0) || (ca != constMap.end() && ca->second == 0))) {
            ins.op = IrOp::Const64;
            ins.a = ins.b = kInvalidValue;
            ins.imm = 0;
            constMap[ins.dst] = 0;
            stats.algebraicSimplified++;
            continue;
        }
        if ((ins.op == IrOp::Mul || ins.op == IrOp::IMul) &&
            ((cb != constMap.end() && cb->second == 0) || (ca != constMap.end() && ca->second == 0))) {
            ins.op = IrOp::Const64;
            ins.a = ins.b = kInvalidValue;
            ins.imm = 0;
            constMap[ins.dst] = 0;
            stats.algebraicSimplified++;
            continue;
        }
        if ((ins.op == IrOp::Mul || ins.op == IrOp::IMul) && cb != constMap.end() && cb->second == 1 && ins.a != kInvalidValue) {
            aliasMap[ins.dst] = ins.a;
            ins.dead = true;
            stats.algebraicSimplified++;
            continue;
        }
        if ((ins.op == IrOp::Mul || ins.op == IrOp::IMul) && ca != constMap.end() && ca->second == 1 && ins.b != kInvalidValue) {
            aliasMap[ins.dst] = ins.b;
            ins.dead = true;
            stats.algebraicSimplified++;
            continue;
        }
        if (ca != constMap.end() && (ins.op == IrOp::Not || ins.op == IrOp::Neg)) {
            u64 out = (ins.op == IrOp::Not) ? ((~ca->second) & mask) : ((0ULL - ca->second) & mask);
            ins.op = IrOp::Const64;
            ins.a = ins.b = kInvalidValue;
            ins.imm = out;
            constMap[ins.dst] = out;
            stats.constantsFolded++;
            continue;
        }
    }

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
