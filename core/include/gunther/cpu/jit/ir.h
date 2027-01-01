#pragma once

#include "gunther/common/types.h"

#include <array>
#include <cstdint>
#include <vector>

namespace gunther::jit {

using ValueId = u32;
constexpr ValueId kInvalidValue = ~0u;

enum class IrType : u8 {
    Void = 0,
    U1,
    U8,
    U16,
    U32,
    U64,
    F32,
    F64,
    V128,
    V256,
};

// Flag bitmask matching x86 RFLAGS subset used for dead-flag elimination.
namespace IrFlag {
constexpr u8 None = 0;
constexpr u8 CF   = 1 << 0;
constexpr u8 PF   = 1 << 1;
constexpr u8 AF   = 1 << 2;
constexpr u8 ZF   = 1 << 3;
constexpr u8 SF   = 1 << 4;
constexpr u8 OF   = 1 << 5;
constexpr u8 All  = CF | PF | AF | ZF | SF | OF;
} // namespace IrFlag

enum class IrOp : u16 {
    Nop = 0,
    Const64,
    ReadGpr,
    WriteGpr,
    ReadXmm,
    WriteXmm,
    ReadYmmHi,
    WriteYmmHi,
    ZeroUpperYmm,
    ReadFlag,
    WriteFlag,
    // Integer ALU
    Add,
    Sub,
    Mul,
    IMul,
    And,
    Or,
    Xor,
    Not,
    Neg,
    Shl,
    Shr,
    Sar,
    Ror,
    Rol,
    Ctz,
    Clz,
    Popcnt,
    Bswap,
    Select,
    ZExt,
    SExt,
    // Lazy flag producer / consumer
    ComputeFlagsAdd,
    ComputeFlagsSub,
    ComputeFlagsLogic,
    TestCond,
    // Guest memory (Fastmem/TLB lowered by backend)
    Load,
    Store,
    Fence,
    AtomicCas,
    // Vector/SIMD (1:1 NEON lowering on AArch64)
    VecAddF32,
    VecSubF32,
    VecMulF32,
    VecDivF32,
    VecFmaF32,
    VecMinF32,
    VecMaxF32,
    VecSqrtF32,
    VecAnd,
    VecOr,
    VecXor,
    VecAddI32,
    VecSubI32,
    VecRsqrtF32,
    VecRcpF32,
    VecShuffleF32,
    // Block control / exits
    FallbackStep,
    BranchIf,
    ExitBlock,
    ExitHle,
    ExitSyscall,
    ExitHalt,
};

struct IrInst {
    IrOp op = IrOp::Nop;
    IrType type = IrType::Void;
    ValueId dst = kInvalidValue;
    ValueId a = kInvalidValue;
    ValueId b = kInvalidValue;
    ValueId c = kInvalidValue;
    u64 imm = 0;
    u8 reg = 0;         // GPR / XMM index / condition code
    u8 byteSize = 8;    // 1, 2, 4, 8, 16, 32
    u8 flagsRead = 0;
    u8 flagsWritten = 0;
    bool dead = false;
};

struct IrBlock {
    VAddr startRip = 0;
    VAddr endRip = 0;
    u64 guestBytes = 0;
    u32 guestInstCount = 0;
    VAddr takenTarget = 0;
    VAddr fallthroughTarget = 0;
    bool hasCondBranch = false;
    bool endsWithRet = false;
    bool endsWithCall = false;
    bool endsWithFallback = false;
    bool touchesMemory = false;
    u8 liveFlagsOut = IrFlag::All; // Flags potentially live past block exit
    std::vector<IrInst> insts;
    std::vector<u64> constPool;
    std::vector<u64> pagesTouched;

    ValueId emit(IrInst inst) {
        if (inst.type != IrType::Void && inst.dst == kInvalidValue) {
            inst.dst = static_cast<ValueId>(insts.size());
        }
        insts.push_back(inst);
        return inst.dst;
    }

    std::size_t liveInstCount() const {
        std::size_t n = 0;
        for (const auto& i : insts) {
            if (!i.dead && i.op != IrOp::Nop) ++n;
        }
        return n;
    }
};

struct IrOptStats {
    u32 deadFlagsEliminated = 0;
    u32 constantsFolded = 0;
    u32 algebraicSimplified = 0;
    u32 deadInstsRemoved = 0;
};

// Runs lazy dead-flag elimination, constant folding, algebraic identities, and DCE.
IrOptStats optimizeIrBlock(IrBlock& block);

} // namespace gunther::jit
