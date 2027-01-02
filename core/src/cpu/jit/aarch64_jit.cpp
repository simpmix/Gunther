#include "gunther/cpu/jit/jit_backend.h"
#include "gunther/common/logger.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <unordered_map>

namespace gunther::jit {

namespace {

constexpr u32 gprByteOffset(u8 idx) {
    return static_cast<u32>(offsetof(CpuState, gpr) + static_cast<std::size_t>(idx & 15u) * 8u);
}
constexpr u32 ripByteOffset() {
    return static_cast<u32>(offsetof(CpuState, rip));
}
constexpr u32 rflagsByteOffset() {
    return static_cast<u32>(offsetof(CpuState, rflags));
}
constexpr u32 xmmByteOffset(u8 idx) {
    return static_cast<u32>(offsetof(CpuState, xmm) + static_cast<std::size_t>(idx & 15u) * sizeof(XmmReg));
}
static_assert((offsetof(CpuState, xmm) % 16) == 0, "CpuState::xmm must be 16-byte aligned for AArch64 LDR/STR Q");

A64Cond x86CcToA64(u8 cc, bool isSub) {
    switch (cc & 0xFu) {
        case 0x0: return A64Cond::VS; // O
        case 0x1: return A64Cond::VC; // NO
        case 0x2: return isSub ? A64Cond::CC : A64Cond::CS; // B/C (inverted borrow on ARM64 SUBS)
        case 0x3: return isSub ? A64Cond::CS : A64Cond::CC; // AE/NC
        case 0x4: return A64Cond::EQ; // E/Z
        case 0x5: return A64Cond::NE; // NE/NZ
        case 0x6: return A64Cond::LS; // BE
        case 0x7: return A64Cond::HI; // A
        case 0x8: return A64Cond::MI; // S
        case 0x9: return A64Cond::PL; // NS
        case 0xC: return A64Cond::LT; // L
        case 0xD: return A64Cond::GE; // GE
        case 0xE: return A64Cond::LE; // LE
        case 0xF: return A64Cond::GT; // G
        default:  return A64Cond::AL;
    }
}

bool isShiftOp(IrOp op) {
    return op == IrOp::Shl || op == IrOp::Shr || op == IrOp::Sar || op == IrOp::Ror;
}

bool isVecOp(IrOp op) {
    return op >= IrOp::VecAddF32 && op <= IrOp::VecShuffleF32;
}

bool isUnaryVecOp(IrOp op) {
    return op == IrOp::VecSqrtF32 || op == IrOp::VecRsqrtF32 || op == IrOp::VecRcpF32;
}

bool fitsImm12(u64 val) {
    return val <= 4095ULL;
}

bool fitsNegImm12(u64 val, u8 byteSize, u16& outPosMag) {
    i64 s = (byteSize == 4) ? static_cast<i64>(static_cast<i32>(val)) : static_cast<i64>(val);
    if (s >= -4095 && s < 0) {
        outPosMag = static_cast<u16>(-s);
        return true;
    }
    return false;
}

// Last-use linear-scan register allocator over caller-saved AArch64 GPRs X0..X7, X13..X15 (11 regs).
// Keeps X9..X12 free as internal emitter temporaries and X26..X28 pinned (fuel, memBase, CpuState*).
class LinearRegAlloc {
public:
    LinearRegAlloc() {
        free_ = {0, 1, 2, 3, 4, 5, 6, 7, 13, 14, 15};
    }

    void analyze(const IrBlock& block) {
        lastUse_.clear();
        for (std::size_t i = 0; i < block.insts.size(); ++i) {
            const auto& ins = block.insts[i];
            if (ins.dead) continue;
            if (ins.a != kInvalidValue) lastUse_[ins.a] = i;
            if (ins.b != kInvalidValue) lastUse_[ins.b] = i;
            if (ins.c != kInvalidValue) lastUse_[ins.c] = i;
        }
    }

    u8 get(ValueId id) const {
        auto it = assigned_.find(id);
        return it == assigned_.end() ? kRegTmp0 : it->second;
    }

    bool has(ValueId id) const {
        return assigned_.find(id) != assigned_.end();
    }

    u8 alloc(ValueId id) {
        auto it = assigned_.find(id);
        if (it != assigned_.end()) return it->second;
        u8 reg = 0;
        if (!free_.empty()) {
            reg = free_.back();
            free_.pop_back();
        } else {
            // Do not silently clobber live caller-saved GPRs; signal fallback to interpreter.
            overflowed_ = true;
            reg = kRegTmp0;
        }
        assigned_[id] = reg;
        return reg;
    }

    bool overflowed() const { return overflowed_; }

    void expire(std::size_t curIdx) {
        for (auto it = assigned_.begin(); it != assigned_.end();) {
            auto lu = lastUse_.find(it->first);
            if (lu == lastUse_.end() || lu->second <= curIdx) {
                free_.push_back(it->second);
                it = assigned_.erase(it);
            } else {
                ++it;
            }
        }
    }

private:
    std::vector<u8> free_;
    std::unordered_map<ValueId, u8> assigned_;
    std::unordered_map<ValueId, std::size_t> lastUse_;
    bool overflowed_ = false;
};

void emitMaterializeRflags(AArch64Emitter& em, bool isSub) {
    // Load existing rflags, clear CF|ZF|SF|OF, pack current ARM64 NZCV bits back in using shifted ORR.
    constexpr u64 kClearMask = ~(RFlags::CF | RFlags::ZF | RFlags::SF | RFlags::OF);
    em.ldrUnsigned(kRegTmp0, kRegCpuState, rflagsByteOffset(), 8);
    em.movImm64(kRegTmp2, kClearMask);
    em.andReg(kRegTmp0, kRegTmp0, kRegTmp2, true, false);

    // ZF (bit 6) <- EQ
    em.cset(kRegTmp1, A64Cond::EQ, true);
    em.orrRegLsl(kRegTmp0, kRegTmp0, kRegTmp1, 6, true);

    // SF (bit 7) <- MI
    em.cset(kRegTmp1, A64Cond::MI, true);
    em.orrRegLsl(kRegTmp0, kRegTmp0, kRegTmp1, 7, true);

    // CF (bit 0) <- CS (ADD) or CC (SUB, ARM64 inverted borrow!)
    em.cset(kRegTmp1, isSub ? A64Cond::CC : A64Cond::CS, true);
    em.orrReg(kRegTmp0, kRegTmp0, kRegTmp1, true);

    // OF (bit 11) <- VS
    em.cset(kRegTmp1, A64Cond::VS, true);
    em.orrRegLsl(kRegTmp0, kRegTmp0, kRegTmp1, 11, true);

    em.strUnsigned(kRegTmp0, kRegCpuState, rflagsByteOffset(), 8);
}

void emitStoreUsedXmm(AArch64Emitter& em, u16 usedXmmMask) {
    for (u8 r = 0; r < 16; ++r) {
        if (usedXmmMask & (1u << r)) {
            em.strQ(static_cast<u8>(16u + r), kRegCpuState, xmmByteOffset(r));
        }
    }
}

} // namespace

AArch64JitBackend::AArch64JitBackend(MemoryManager& mem) : mem_(mem) {}

AArch64JitBackend::~AArch64JitBackend() {
    shutdown();
}

bool AArch64JitBackend::isNativeHost() const {
#if defined(__aarch64__)
    return true;
#else
    return false;
#endif
}

bool AArch64JitBackend::init(u64 arenaBytes, bool enableFastmem) {
    shutdown();
    if (isNativeHost()) {
        arena_ = vm::allocJitArena(arenaBytes);
        if (!arena_.valid()) {
            LOG_WARN("jit", "AArch64 JIT arena allocation failed; staying on interpreter Tier 0");
            return false;
        }
    }
    fastmem_ = enableFastmem && mem_.arenaActive();
    stats_ = JitStats{};
    stats_.codeBytesCap = arenaBytes;
    stats_.fastmemActive = fastmem_;
    stats_.nativeExecEnabled = isNativeHost() && arena_.valid();
    LOG_INFO("jit", "Gunther-DynIR initialized (native=%s fastmem=%s arena=%llu MiB dualView=%s)",
             stats_.nativeExecEnabled ? "yes" : "encoder-only",
             fastmem_ ? "on" : "off",
             static_cast<unsigned long long>(arenaBytes / (1024ULL * 1024ULL)),
             arena_.dualView ? "yes" : "no");
    return true;
}

void AArch64JitBackend::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_.clear();
    pageToBlocks_.clear();
    writeCursor_ = 0;
    jitGen_.fetch_add(1, std::memory_order_release);
    vm::freeJitArena(arena_);
}

void AArch64JitBackend::flushAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_.clear();
    pageToBlocks_.clear();
    writeCursor_ = 0;
    jitGen_.fetch_add(1, std::memory_order_release);
    stats_.invalidations++;
}

void AArch64JitBackend::lowerIrToAArch64(const IrBlock& block, AArch64Emitter& em) {
    em.emitPrologue();

    // Load ONLY the specific XMM registers touched by this block into V16..V31
    u16 usedXmmMask = 0;
    std::unordered_map<ValueId, u64> constVals;
    std::unordered_map<ValueId, bool> constNeedsReg;
    constVals.reserve(block.insts.size());

    for (const auto& ins : block.insts) {
        if (ins.dead || ins.op == IrOp::Nop) continue;
        if (ins.op == IrOp::Const64) {
            u64 m = (ins.byteSize == 4) ? 0xFFFFFFFFULL : ~0ULL;
            constVals[ins.dst] = ins.imm & m;
        }
        if (ins.op == IrOp::ReadXmm || ins.op == IrOp::WriteXmm) {
            usedXmmMask |= static_cast<u16>(1u << (ins.reg & 15u));
        } else if (isVecOp(ins.op)) {
            usedXmmMask |= static_cast<u16>(1u << (ins.reg & 15u));
            usedXmmMask |= static_cast<u16>(1u << ((ins.imm >> 0) & 15u));
            if (!isUnaryVecOp(ins.op)) {
                usedXmmMask |= static_cast<u16>(1u << ((ins.imm >> 4) & 15u));
            }
        }
    }

    auto findNextLive = [&](std::size_t idx) -> std::size_t {
        for (std::size_t j = idx + 1; j < block.insts.size(); ++j) {
            if (!block.insts[j].dead && block.insts[j].op != IrOp::Nop) return j;
        }
        return block.insts.size();
    };

    // Determine which Const64 values can stay purely inline as ARM64 immediates (zero register pressure!)
    for (std::size_t idx = 0; idx < block.insts.size(); ++idx) {
        const auto& ins = block.insts[idx];
        if (ins.dead || ins.op == IrOp::Nop) continue;
        if (ins.a != kInvalidValue && constVals.count(ins.a)) {
            constNeedsReg[ins.a] = true;
        }
        if (ins.c != kInvalidValue && constVals.count(ins.c)) {
            constNeedsReg[ins.c] = true;
        }
        if (ins.b != kInvalidValue) {
            auto cit = constVals.find(ins.b);
            if (cit != constVals.end()) {
                u16 negMag = 0;
                bool inlineOk = false;
                if (isShiftOp(ins.op)) {
                    inlineOk = true;
                } else if (ins.op == IrOp::Add || ins.op == IrOp::Sub) {
                    inlineOk = fitsImm12(cit->second);
                    if (!inlineOk && fitsNegImm12(cit->second, ins.byteSize, negMag)) {
                        const std::size_t nextIdx = findNextLive(idx);
                        bool willFuse = false;
                        if (nextIdx < block.insts.size()) {
                            const auto& nx = block.insts[nextIdx];
                            IrOp expectedFlg = (ins.op == IrOp::Sub) ? IrOp::ComputeFlagsSub : IrOp::ComputeFlagsAdd;
                            willFuse = (nx.op == expectedFlg && nx.a == ins.a && nx.b == ins.b &&
                                        nx.c == ins.dst && nx.byteSize == ins.byteSize);
                        }
                        inlineOk = !willFuse;
                    }
                } else if (ins.op == IrOp::ComputeFlagsAdd || ins.op == IrOp::ComputeFlagsSub) {
                    inlineOk = fitsImm12(cit->second);
                }
                if (!inlineOk) {
                    constNeedsReg[ins.b] = true;
                }
            }
        }
    }

    for (u8 r = 0; r < 16; ++r) {
        if (usedXmmMask & (1u << r)) {
            em.ldrQ(static_cast<u8>(16u + r), kRegCpuState, xmmByteOffset(r));
        }
    }

    // Safe intra-block loop entry label (after XMM loads so vector state stays resident in V16..V31!)
    const std::size_t bodyLabel = em.wordOffset();

    LinearRegAlloc ra;
    ra.analyze(block);
    bool lastFlagsSub = false;
    bool flagsValid = false;
    bool rflagsDirty = false;
    bool needsFallback = false;
    bool hasLiveBranch = false;
    u8 branchCc = 0;
    VAddr branchTaken = 0;

    for (std::size_t i = 0; i < block.insts.size(); ++i) {
        const auto& ins = block.insts[i];
        if (ins.dead || ins.op == IrOp::Nop) continue;
        if (hasLiveBranch) {
            // No live instruction may follow BranchIf inside a single compiled block.
            needsFallback = true;
            break;
        }
        bool is64 = (ins.byteSize == 8);
        switch (ins.op) {
            case IrOp::Const64:
                if (constNeedsReg[ins.dst]) {
                    em.movImm64(ra.alloc(ins.dst), ins.imm);
                }
                break;

            case IrOp::ReadGpr:
                em.ldrUnsigned(ra.alloc(ins.dst), kRegCpuState, gprByteOffset(ins.reg), is64 ? 8 : 4);
                break;

            case IrOp::WriteGpr:
                if (is64) {
                    em.strUnsigned(ra.get(ins.a), kRegCpuState, gprByteOffset(ins.reg), 8);
                } else {
                    // x86-64 32-bit GPR writes zero-extend upper 32 bits!
                    em.movReg(kRegTmp0, ra.get(ins.a), false);
                    em.strUnsigned(kRegTmp0, kRegCpuState, gprByteOffset(ins.reg), 8);
                }
                break;

            case IrOp::ReadXmm:
                em.ldrQ(static_cast<u8>(16u + (ins.reg & 15u)), kRegCpuState, xmmByteOffset(ins.reg));
                break;

            case IrOp::WriteXmm:
                em.strQ(static_cast<u8>(16u + (ins.reg & 15u)), kRegCpuState, xmmByteOffset(ins.reg));
                break;

            case IrOp::Add:
            case IrOp::Sub: {
                const bool isSub = (ins.op == IrOp::Sub);
                const std::size_t nextIdx = findNextLive(i);
                bool fuseFlags = false;
                if (nextIdx < block.insts.size()) {
                    const auto& nx = block.insts[nextIdx];
                    IrOp expectedFlg = isSub ? IrOp::ComputeFlagsSub : IrOp::ComputeFlagsAdd;
                    if (nx.op == expectedFlg && nx.a == ins.a && nx.b == ins.b && nx.c == ins.dst &&
                        nx.byteSize == ins.byteSize) {
                        fuseFlags = true;
                    }
                }
                u8 dstReg = ra.alloc(ins.dst);
                u8 lhsReg = ra.get(ins.a);
                auto cit = constVals.find(ins.b);
                u16 negMag = 0;
                if (cit != constVals.end() && fitsImm12(cit->second) && lhsReg != kXzr && !ra.has(ins.b)) {
                    if (fuseFlags) {
                        if (isSub) em.subsImm(dstReg, lhsReg, static_cast<u16>(cit->second), is64);
                        else em.addsImm(dstReg, lhsReg, static_cast<u16>(cit->second), is64);
                    } else {
                        if (isSub) em.subImm(dstReg, lhsReg, static_cast<u16>(cit->second), is64);
                        else em.addImm(dstReg, lhsReg, static_cast<u16>(cit->second), is64);
                    }
                } else if (!fuseFlags && cit != constVals.end() && fitsNegImm12(cit->second, ins.byteSize, negMag) && lhsReg != kXzr) {
                    if (isSub) em.addImm(dstReg, lhsReg, negMag, is64);
                    else em.subImm(dstReg, lhsReg, negMag, is64);
                } else {
                    if (isSub) em.subReg(dstReg, lhsReg, ra.get(ins.b), is64, fuseFlags);
                    else em.addReg(dstReg, lhsReg, ra.get(ins.b), is64, fuseFlags);
                }
                if (fuseFlags) {
                    lastFlagsSub = isSub;
                    flagsValid = true;
                    rflagsDirty = true;
                    ra.expire(i);
                    i = nextIdx;
                }
                break;
            }

            case IrOp::Mul:
            case IrOp::IMul:
                em.mulReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64);
                break;

            case IrOp::And:
                em.andReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64, false);
                break;

            case IrOp::Or:
                em.orrReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64);
                break;

            case IrOp::Xor:
                em.eorReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64);
                break;

            case IrOp::Not:
                em.mvnReg(ra.alloc(ins.dst), ra.get(ins.a), is64);
                break;

            case IrOp::Neg:
                em.subReg(ra.alloc(ins.dst), kXzr, ra.get(ins.a), is64, false);
                break;

            case IrOp::ZExt:
                em.uxt(ra.alloc(ins.dst), ra.get(ins.a), static_cast<u8>(ins.imm));
                break;

            case IrOp::SExt:
                em.sxt(ra.alloc(ins.dst), ra.get(ins.a), static_cast<u8>(ins.imm), is64);
                break;

            case IrOp::Select: {
                if (ins.c != kInvalidValue) {
                    if (rflagsDirty) {
                        emitMaterializeRflags(em, lastFlagsSub);
                        rflagsDirty = false;
                    }
                    const bool condIs64 = (ins.imm == 8);
                    em.addsImm(kXzr, ra.get(ins.c), 0, condIs64);
                    flagsValid = false;
                    em.csel(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), A64Cond::EQ, is64);
                    break;
                }
                u8 cc = ins.reg & 0xFu;
                if (!flagsValid || (!lastFlagsSub && (cc == 0x6u || cc == 0x7u))) {
                    needsFallback = true;
                    break;
                }
                em.csel(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), x86CcToA64(cc, lastFlagsSub), is64);
                break;
            }

            case IrOp::Shl:
            case IrOp::Shr:
            case IrOp::Sar:
            case IrOp::Ror: {
                u8 dstReg = ra.alloc(ins.dst);
                u8 lhsReg = ra.get(ins.a);
                auto cit = constVals.find(ins.b);
                if (cit != constVals.end() && !ra.has(ins.b)) {
                    u8 sh = static_cast<u8>(cit->second & (is64 ? 63u : 31u));
                    if (ins.op == IrOp::Shl) em.lslImm(dstReg, lhsReg, sh, is64);
                    else if (ins.op == IrOp::Shr) em.lsrImm(dstReg, lhsReg, sh, is64);
                    else if (ins.op == IrOp::Sar) em.asrImm(dstReg, lhsReg, sh, is64);
                    else em.rorImm(dstReg, lhsReg, sh, is64);
                } else {
                    u8 rhsReg = ra.get(ins.b);
                    if (ins.op == IrOp::Shl) em.lslReg(dstReg, lhsReg, rhsReg, is64);
                    else if (ins.op == IrOp::Shr) em.lsrReg(dstReg, lhsReg, rhsReg, is64);
                    else if (ins.op == IrOp::Sar) em.asrReg(dstReg, lhsReg, rhsReg, is64);
                    else em.rorReg(dstReg, lhsReg, rhsReg, is64);
                }
                break;
            }

            case IrOp::Ctz: {
                u8 dstReg = ra.alloc(ins.dst);
                u8 srcReg = ra.get(ins.a);
                em.rbit(kRegTmp0, srcReg, is64);
                em.clz(dstReg, kRegTmp0, is64);
                break;
            }

            case IrOp::Clz:
                em.clz(ra.alloc(ins.dst), ra.get(ins.a), is64);
                break;

            case IrOp::WriteFlag: {
                if (ins.reg != IrFlag::ZF || ins.a == kInvalidValue) {
                    needsFallback = true;
                    break;
                }
                if (rflagsDirty) {
                    emitMaterializeRflags(em, lastFlagsSub);
                    rflagsDirty = false;
                }
                em.addsImm(kXzr, ra.get(ins.a), 0, is64);
                flagsValid = false;
                em.ldrUnsigned(kRegTmp0, kRegCpuState, rflagsByteOffset(), 8);
                em.movImm64(kRegTmp2, ~RFlags::ZF);
                em.andReg(kRegTmp0, kRegTmp0, kRegTmp2, true, false);
                em.cset(kRegTmp1, A64Cond::EQ, true);
                em.orrRegLsl(kRegTmp0, kRegTmp0, kRegTmp1, 6, true);
                em.strUnsigned(kRegTmp0, kRegCpuState, rflagsByteOffset(), 8);
                break;
            }

            case IrOp::Bswap:
                em.rev(ra.alloc(ins.dst), ra.get(ins.a), is64);
                break;

            case IrOp::ComputeFlagsAdd:
            case IrOp::ComputeFlagsSub: {
                const bool isSub = (ins.op == IrOp::ComputeFlagsSub);
                u8 lhsReg = ra.get(ins.a);
                auto cit = constVals.find(ins.b);
                if (cit != constVals.end() && fitsImm12(cit->second) && lhsReg != kXzr && !ra.has(ins.b)) {
                    if (isSub) em.subsImm(kXzr, lhsReg, static_cast<u16>(cit->second), is64);
                    else em.addsImm(kXzr, lhsReg, static_cast<u16>(cit->second), is64);
                } else {
                    if (isSub) em.subReg(kXzr, lhsReg, ra.get(ins.b), is64, true);
                    else em.addReg(kXzr, lhsReg, ra.get(ins.b), is64, true);
                }
                lastFlagsSub = isSub;
                flagsValid = true;
                rflagsDirty = true;
                break;
            }

            case IrOp::ComputeFlagsLogic:
                // Use ADDS XZR, Xc, #0 so ARM64 NZCV.C and NZCV.V are cleared to 0 (matching x86 TEST/AND/OR/XOR)
                // while ANDS would leak stale C/V bits into RFLAGS and subsequent conditional branches.
                em.addsImm(kXzr, ra.get(ins.c), 0, is64);
                lastFlagsSub = false;
                flagsValid = true;
                rflagsDirty = true;
                break;

            case IrOp::Fence:
                em.dmbIsh();
                break;

            case IrOp::Load:
                if (fastmem_) {
                    em.ldrRegOffset(ra.alloc(ins.dst), kRegMemBase, ra.get(ins.a), ins.byteSize);
                } else {
                    em.movImm64(ra.alloc(ins.dst), 0);
                }
                break;

            case IrOp::Store:
                if (fastmem_) {
                    em.strRegOffset(ra.get(ins.b), kRegMemBase, ra.get(ins.a), ins.byteSize);
                } else {
                    em.nop();
                }
                break;

            case IrOp::VecAddF32:
                em.fadd4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecSubF32:
                em.fsub4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecMulF32:
                em.fmul4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecDivF32:
                em.fdiv4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecFmaF32:
                em.fmla4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecMinF32: {
                // Exact x86 MINPS semantics (returns second operand on NaN or equal signed zero);
                // ARM64 FMIN differs (minNum/-0.0). V0 is free caller-saved NEON scratch (XMM0..15 -> V16..31).
                const u8 vd = static_cast<u8>(16u + (ins.reg & 15u));
                const u8 vn = static_cast<u8>(16u + ((ins.imm >> 0) & 15u));
                const u8 vm = static_cast<u8>(16u + ((ins.imm >> 4) & 15u));
                em.fcmgt4s(0, vm, vn);   // mask = (src > dst) <=> (dst < src); false on NaN & ±0.0
                em.bsl16b(0, vn, vm);    // V0 = mask ? dst : src (preserves exact NaN payload / sign of 0)
                em.vorr16b(vd, 0, 0);    // alias-safe writeback
                break;
            }
            case IrOp::VecMaxF32: {
                // Exact x86 MAXPS semantics (returns second operand on NaN or equal signed zero).
                const u8 vd = static_cast<u8>(16u + (ins.reg & 15u));
                const u8 vn = static_cast<u8>(16u + ((ins.imm >> 0) & 15u));
                const u8 vm = static_cast<u8>(16u + ((ins.imm >> 4) & 15u));
                em.fcmgt4s(0, vn, vm);   // mask = (dst > src); false on NaN & ±0.0
                em.bsl16b(0, vn, vm);    // V0 = mask ? dst : src
                em.vorr16b(vd, 0, 0);    // alias-safe writeback
                break;
            }
            case IrOp::VecSqrtF32:
                em.fsqrt4s(static_cast<u8>(16u + (ins.reg & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 0) & 15u)));
                break;
            case IrOp::VecRsqrtF32: {
                // Exact IEEE-754 1.0f / sqrt(x) matching X86_64Cpu and IrInterpreter (alias-safe via V0/V1).
                const u8 vd = static_cast<u8>(16u + (ins.reg & 15u));
                const u8 vn = static_cast<u8>(16u + ((ins.imm >> 0) & 15u));
                em.fsqrt4s(0, vn);
                em.fmovOne4s(1);
                em.fdiv4s(vd, 1, 0);
                break;
            }
            case IrOp::VecRcpF32: {
                // Exact IEEE-754 1.0f / x matching X86_64Cpu and IrInterpreter (alias-safe via V0).
                const u8 vd = static_cast<u8>(16u + (ins.reg & 15u));
                const u8 vn = static_cast<u8>(16u + ((ins.imm >> 0) & 15u));
                em.fmovOne4s(0);
                em.fdiv4s(vd, 0, vn);
                break;
            }
            case IrOp::VecAnd:
                em.vand16b(static_cast<u8>(16u + (ins.reg & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecOr:
                em.vorr16b(static_cast<u8>(16u + (ins.reg & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecXor:
                em.veor16b(static_cast<u8>(16u + (ins.reg & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecAddI32:
                em.vadd4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecSubI32:
                em.vsub4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecShuffleF32: {
                // SHUFPS dst, src, imm8 — alias-safe assembly into V0 then MOV to Vd.
                const u8 vd = static_cast<u8>(16u + (ins.reg & 15u));
                const u8 vn = static_cast<u8>(16u + ((ins.imm >> 0) & 15u));
                const u8 vm = static_cast<u8>(16u + ((ins.imm >> 4) & 15u));
                const u8 imm8 = static_cast<u8>((ins.imm >> 8) & 0xFFu);
                em.movLaneS(0, 0, vn, static_cast<u8>(imm8 & 3u));
                em.movLaneS(0, 1, vn, static_cast<u8>((imm8 >> 2) & 3u));
                em.movLaneS(0, 2, vm, static_cast<u8>((imm8 >> 4) & 3u));
                em.movLaneS(0, 3, vm, static_cast<u8>((imm8 >> 6) & 3u));
                em.vorr16b(vd, 0, 0);
                break;
            }

            case IrOp::BranchIf:
                if (!flagsValid || (!lastFlagsSub && ((ins.reg & 0xFu) == 0x6u || (ins.reg & 0xFu) == 0x7u))) {
                    // Do not branch on stale NZCV, nor emit ARM64 LS/HI after ADD/LOGIC (where C is not inverted).
                    needsFallback = true;
                    break;
                }
                hasLiveBranch = true;
                branchCc = ins.reg;
                branchTaken = ins.imm;
                break;

            default:
                em.nop();
                break;
        }
        ra.expire(i);
    }

    const u16 stepCost = static_cast<u16>(std::min<u32>(block.guestInstCount > 0 ? block.guestInstCount : 1u, 4095u));
    const bool canSelfLoop = hasLiveBranch && !block.touchesMemory &&
                             branchTaken == block.startRip && stepCost > 0 &&
                             (em.wordOffset() - bodyLabel) < 4096u;

    if (canSelfLoop) {
        // Pure-register self-loop fast path: stays entirely in native ARM64 until branch exits or fuel runs out.
        // SUB / TBZ do NOT modify NZCV, so flags remain intact for both exits!
        em.subImm(kRegFuel, kRegFuel, stepCost, true);
        std::size_t exitFtBr = em.emitPlaceholder();
        em.subImm(kRegTmp0, kRegFuel, stepCost, true);
        std::size_t loopBr = em.emitPlaceholder();

        // Exit taken (fuel exhausted while loop still active)
        em.movImm64(kRegTmp0, branchTaken);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
        if (rflagsDirty) emitMaterializeRflags(em, lastFlagsSub);
        emitStoreUsedXmm(em, usedXmmMask);
        em.emitEpilogue();

        // Exit fallthrough (loop terminated)
        std::size_t exitFtIdx = em.wordOffset();
        em.movImm64(kRegTmp0, block.fallthroughTarget);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
        if (rflagsDirty) emitMaterializeRflags(em, lastFlagsSub);
        emitStoreUsedXmm(em, usedXmmMask);
        em.emitEpilogue();

        A64Cond takenCond = x86CcToA64(branchCc, lastFlagsSub);
        A64Cond invCond = static_cast<A64Cond>(static_cast<u8>(takenCond) ^ 1u);
        em.patchBCond(exitFtBr, invCond, exitFtIdx);
        em.patchTbz(loopBr, kRegTmp0, 63, false, bodyLabel);
    } else if (hasLiveBranch) {
        std::size_t takenBr = em.emitPlaceholder();
        emitStoreUsedXmm(em, usedXmmMask);
        em.movImm64(kRegTmp0, block.fallthroughTarget);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
        std::size_t skipTaken = em.emitPlaceholder();
        std::size_t takenIdx = em.wordOffset();
        emitStoreUsedXmm(em, usedXmmMask);
        em.movImm64(kRegTmp0, branchTaken);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
        std::size_t exitIdx = em.wordOffset();
        em.patchBCond(takenBr, x86CcToA64(branchCc, lastFlagsSub), takenIdx);
        em.patchB(skipTaken, exitIdx);
        if (rflagsDirty) emitMaterializeRflags(em, lastFlagsSub);
        em.subsImm(kRegFuel, kRegFuel, stepCost, true);
        em.emitEpilogue();
    } else {
        emitStoreUsedXmm(em, usedXmmMask);
        VAddr nextRip = block.takenTarget != 0 ? block.takenTarget : block.endRip;
        em.movImm64(kRegTmp0, nextRip);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
        if (rflagsDirty) emitMaterializeRflags(em, lastFlagsSub);
        em.subsImm(kRegFuel, kRegFuel, stepCost, true);
        em.emitEpilogue();
    }

    if (ra.overflowed() || needsFallback) {
        // Signal compileIrBlock() to stay on the safe interpreter path for this block.
        em = AArch64Emitter{};
    }
}

const CompiledBlock* AArch64JitBackend::compileIrBlock(IrBlock& block, u64 codeGen) {
    IrOptStats opt = optimizeIrBlock(block);
    AArch64Emitter em;
    lowerIrToAArch64(block, em);
    const std::size_t bytes = em.byteSize();
    if (bytes == 0) {
        return nullptr;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (arena_.valid()) {
        if (writeCursor_ + bytes > arena_.size) {
            blocks_.clear();
            pageToBlocks_.clear();
            writeCursor_ = 0;
            jitGen_.fetch_add(1, std::memory_order_release);
            stats_.invalidations++;
        }
        vm::setJitArenaWritable(arena_, writeCursor_, bytes, true);
        std::memcpy(static_cast<u8*>(arena_.rwBase) + writeCursor_, em.code().data(), bytes);
        vm::setJitArenaWritable(arena_, writeCursor_, bytes, false);
        vm::flushJitInstructionCache(static_cast<u8*>(arena_.rxBase) + writeCursor_, bytes);
    }

    CompiledBlock cb;
    cb.startRip = block.startRip;
    cb.endRip = block.endRip;
    cb.codeGen = codeGen;
    cb.arenaOffset = writeCursor_;
    cb.codeSize = bytes;
    cb.guestInstCount = block.guestInstCount;
    cb.touchesMemory = block.touchesMemory;
    cb.pages = block.pagesTouched;
    cb.hostWords = em.code();

    writeCursor_ += alignUp(bytes, 16);
    for (u64 pg : cb.pages) {
        pageToBlocks_[pg].push_back(cb.startRip);
    }
    stats_.compiledBlocks++;
    stats_.codeBytesUsed = writeCursor_;
    stats_.deadFlagsEliminated += opt.deadFlagsEliminated;
    stats_.constantsFolded += opt.constantsFolded;

    auto [it, _] = blocks_.insert_or_assign(cb.startRip, std::move(cb));
    linkBlockLocked(it->second);
    const auto& stored = it->second;
    auto& slot = l1Cache_[l1Index(stored.startRip)];
    slot.rip = stored.startRip;
    slot.codeGen = stored.codeGen;
    slot.jitGen = jitGen_.load(std::memory_order_relaxed);
    slot.arenaOffset = stored.arenaOffset;
    slot.codeSize = stored.codeSize;
    slot.guestInstCount = stored.guestInstCount;
    slot.touchesMemory = stored.touchesMemory;
    return &stored;
}

void AArch64JitBackend::linkBlockLocked(CompiledBlock& blk) {
    blk.linkedTaken = (blocks_.find(blk.endRip) != blocks_.end());
}

u64 AArch64JitBackend::execute(const CompiledBlock* blk, CpuState& state, u64 fuel) {
#if defined(__aarch64__)
    if (!blk || !arena_.valid() || blk->arenaOffset + blk->codeSize > arena_.size) return fuel;
    using JitFn = u64 (*)(CpuState*, u8*, u64);
    auto fn = reinterpret_cast<JitFn>(static_cast<u8*>(arena_.rxBase) + blk->arenaOffset);
    u8* base = fastmem_ ? mem_.arena().guestBase() : nullptr;
    return fn(&state, base, fuel);
#else
    (void)blk;
    (void)state;
    return fuel;
#endif
}

u64 AArch64JitBackend::executeRef(const FastBlockRef& blk, CpuState& state, u64 fuel) const {
#if defined(__aarch64__)
    if (!arena_.valid() || blk.arenaOffset + blk.codeSize > arena_.size) return fuel;
    using JitFn = u64 (*)(CpuState*, u8*, u64);
    auto fn = reinterpret_cast<JitFn>(static_cast<u8*>(arena_.rxBase) + blk.arenaOffset);
    u8* base = fastmem_ ? mem_.arena().guestBase() : nullptr;
    return fn(&state, base, fuel);
#else
    (void)blk;
    (void)state;
    return fuel;
#endif
}

bool AArch64JitBackend::lookupFast(VAddr rip, u64 codeGen, FastBlockRef& out) const {
    const u64 curJitGen = jitGen_.load(std::memory_order_acquire);
    auto& slot = l1Cache_[l1Index(rip)];
    if (slot.rip == rip && slot.codeGen == codeGen && slot.jitGen == curJitGen) [[likely]] {
        out.arenaOffset = slot.arenaOffset;
        out.codeSize = slot.codeSize;
        out.guestInstCount = slot.guestInstCount;
        out.touchesMemory = slot.touchesMemory;
        return true;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(rip);
    if (it != blocks_.end() && it->second.codeGen == codeGen) {
        const auto& cb = it->second;
        slot.rip = cb.startRip;
        slot.codeGen = cb.codeGen;
        slot.jitGen = jitGen_.load(std::memory_order_relaxed);
        slot.arenaOffset = cb.arenaOffset;
        slot.codeSize = cb.codeSize;
        slot.guestInstCount = cb.guestInstCount;
        slot.touchesMemory = cb.touchesMemory;
        out.arenaOffset = cb.arenaOffset;
        out.codeSize = cb.codeSize;
        out.guestInstCount = cb.guestInstCount;
        out.touchesMemory = cb.touchesMemory;
        return true;
    }
    return false;
}

const CompiledBlock* AArch64JitBackend::lookup(VAddr rip, u64 codeGen) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = blocks_.find(rip);
    if (it != blocks_.end() && it->second.codeGen == codeGen) {
        return &it->second;
    }
    return nullptr;
}

void AArch64JitBackend::invalidatePage(u64 pageIdx) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pageToBlocks_.find(pageIdx);
    if (it == pageToBlocks_.end()) return;
    for (VAddr rip : it->second) {
        blocks_.erase(rip);
    }
    pageToBlocks_.erase(it);
    jitGen_.fetch_add(1, std::memory_order_release);
    stats_.invalidations++;
}

bool AArch64JitBackend::saveProfile(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    u32 magic = 0x54494A47u;
    u32 count = static_cast<u32>(blocks_.size());
    ofs.write(reinterpret_cast<const char*>(&magic), 4);
    ofs.write(reinterpret_cast<const char*>(&count), 4);
    for (const auto& [rip, _] : blocks_) {
        ofs.write(reinterpret_cast<const char*>(&rip), 8);
    }
    return ofs.good();
}

std::vector<VAddr> AArch64JitBackend::loadProfile(const std::string& path) const {
    std::vector<VAddr> out;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return out;
    u32 magic = 0, count = 0;
    if (!ifs.read(reinterpret_cast<char*>(&magic), 4) || !ifs.read(reinterpret_cast<char*>(&count), 4)) return out;
    if (magic != 0x54494A47u || count > 262144u) return out;
    out.resize(count);
    ifs.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(count) * 8);
    return out;
}

JitStats AArch64JitBackend::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

} // namespace gunther::jit
