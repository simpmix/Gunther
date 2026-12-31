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
    // Load existing rflags, clear CF|ZF|SF|OF, pack current ARM64 NZCV bits back in!
    // Uses kRegTmp0 (rflags), kRegTmp1 (bit scratch), kRegTmp2 (mask)
    constexpr u64 kClearMask = ~(RFlags::CF | RFlags::ZF | RFlags::SF | RFlags::OF);
    em.ldrUnsigned(kRegTmp0, kRegCpuState, rflagsByteOffset(), 8);
    em.movImm64(kRegTmp2, kClearMask);
    em.andReg(kRegTmp0, kRegTmp0, kRegTmp2, true, false);

    // ZF (bit 6) <- EQ
    em.cset(kRegTmp1, A64Cond::EQ, true);
    em.movz(kRegTmp2, 6, 0, true);
    em.lslReg(kRegTmp1, kRegTmp1, kRegTmp2, true);
    em.orrReg(kRegTmp0, kRegTmp0, kRegTmp1, true);

    // SF (bit 7) <- MI
    em.cset(kRegTmp1, A64Cond::MI, true);
    em.movz(kRegTmp2, 7, 0, true);
    em.lslReg(kRegTmp1, kRegTmp1, kRegTmp2, true);
    em.orrReg(kRegTmp0, kRegTmp0, kRegTmp1, true);

    // CF (bit 0) <- CS (ADD) or CC (SUB, ARM64 inverted borrow!)
    em.cset(kRegTmp1, isSub ? A64Cond::CC : A64Cond::CS, true);
    em.orrReg(kRegTmp0, kRegTmp0, kRegTmp1, true);

    // OF (bit 11) <- VS
    em.cset(kRegTmp1, A64Cond::VS, true);
    em.movz(kRegTmp2, 11, 0, true);
    em.lslReg(kRegTmp1, kRegTmp1, kRegTmp2, true);
    em.orrReg(kRegTmp0, kRegTmp0, kRegTmp1, true);

    em.strUnsigned(kRegTmp0, kRegCpuState, rflagsByteOffset(), 8);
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
    vm::freeJitArena(arena_);
}

void AArch64JitBackend::flushAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_.clear();
    pageToBlocks_.clear();
    writeCursor_ = 0;
    stats_.invalidations++;
}

void AArch64JitBackend::lowerIrToAArch64(const IrBlock& block, AArch64Emitter& em) {
    em.emitPrologue();

    // Load ONLY the specific XMM registers touched by this block into V16..V31
    // (cuts vector prologue/epilogue memory traffic by up to 8x on scalar/2-reg loops).
    u16 usedXmmMask = 0;
    for (const auto& ins : block.insts) {
        if (ins.dead) continue;
        if (ins.op == IrOp::ReadXmm || ins.op == IrOp::WriteXmm) {
            usedXmmMask |= static_cast<u16>(1u << (ins.reg & 15u));
        } else if (ins.op >= IrOp::VecAddF32 && ins.op <= IrOp::VecSubI32) {
            usedXmmMask |= static_cast<u16>(1u << (ins.reg & 15u));
            usedXmmMask |= static_cast<u16>(1u << ((ins.imm >> 0) & 15u));
            if (ins.op != IrOp::VecSqrtF32) {
                usedXmmMask |= static_cast<u16>(1u << ((ins.imm >> 4) & 15u));
            }
        }
    }
    for (u8 r = 0; r < 16; ++r) {
        if (usedXmmMask & (1u << r)) {
            em.ldrQ(static_cast<u8>(16u + r), kRegCpuState, xmmByteOffset(r));
        }
    }

    LinearRegAlloc ra;
    ra.analyze(block);
    bool lastFlagsSub = false;
    bool flagsValid = false;
    bool rflagsDirty = false;
    bool needsFallback = false;
    bool hasLiveBranch = false;
    std::size_t branchPatchIdx = 0;
    u8 branchCc = 0;
    VAddr branchTaken = 0;

    for (std::size_t i = 0; i < block.insts.size(); ++i) {
        const auto& ins = block.insts[i];
        if (ins.dead || ins.op == IrOp::Nop) continue;
        bool is64 = (ins.byteSize == 8);
        switch (ins.op) {
            case IrOp::Const64:
                em.movImm64(ra.alloc(ins.dst), ins.imm);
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
                em.addReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64, false);
                break;

            case IrOp::Sub:
                em.subReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64, false);
                break;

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

            case IrOp::Shl:
                em.lslReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64);
                break;

            case IrOp::Shr:
                em.lsrReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64);
                break;

            case IrOp::Sar:
                em.asrReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64);
                break;

            case IrOp::Ror:
                em.rorReg(ra.alloc(ins.dst), ra.get(ins.a), ra.get(ins.b), is64);
                break;

            case IrOp::Clz:
                em.clz(ra.alloc(ins.dst), ra.get(ins.a), is64);
                break;

            case IrOp::Bswap:
                em.rev(ra.alloc(ins.dst), ra.get(ins.a), is64);
                break;

            case IrOp::ComputeFlagsAdd:
                em.addReg(kXzr, ra.get(ins.a), ra.get(ins.b), is64, true);
                lastFlagsSub = false;
                flagsValid = true;
                rflagsDirty = true;
                break;

            case IrOp::ComputeFlagsSub:
                em.subReg(kXzr, ra.get(ins.a), ra.get(ins.b), is64, true);
                lastFlagsSub = true;
                flagsValid = true;
                rflagsDirty = true;
                break;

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
            case IrOp::VecMinF32:
                em.fmin4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecMaxF32:
                em.fmax4s(static_cast<u8>(16u + (ins.reg & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 0) & 15u)),
                          static_cast<u8>(16u + ((ins.imm >> 4) & 15u)));
                break;
            case IrOp::VecSqrtF32:
                em.fsqrt4s(static_cast<u8>(16u + (ins.reg & 15u)),
                           static_cast<u8>(16u + ((ins.imm >> 0) & 15u)));
                break;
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

            case IrOp::BranchIf:
                if (!flagsValid || (!lastFlagsSub && ((ins.reg & 0xFu) == 0x6u || (ins.reg & 0xFu) == 0x7u))) {
                    // Do not branch on stale NZCV, nor emit ARM64 LS/HI after ADD/LOGIC (where C is not inverted).
                    needsFallback = true;
                    break;
                }
                hasLiveBranch = true;
                branchCc = ins.reg;
                branchTaken = ins.imm;
                branchPatchIdx = em.emitPlaceholder();
                break;

            default:
                em.nop();
                break;
        }
        ra.expire(i);
    }

    for (u8 r = 0; r < 16; ++r) {
        if (usedXmmMask & (1u << r)) {
            em.strQ(static_cast<u8>(16u + r), kRegCpuState, xmmByteOffset(r));
        }
    }

    // Write back target RIP (fallthrough vs taken) + lazily flush RFLAGS once before subsImm clobbers NZCV!
    if (hasLiveBranch) {
        em.movImm64(kRegTmp0, block.fallthroughTarget);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
        std::size_t skipTaken = em.emitPlaceholder();
        std::size_t takenIdx = em.wordOffset();
        em.movImm64(kRegTmp0, branchTaken);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
        std::size_t exitIdx = em.wordOffset();
        em.patchBCond(branchPatchIdx, x86CcToA64(branchCc, lastFlagsSub), takenIdx);
        em.patchB(skipTaken, exitIdx);
    } else {
        VAddr nextRip = block.takenTarget != 0 ? block.takenTarget : block.endRip;
        em.movImm64(kRegTmp0, nextRip);
        em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
    }

    if (rflagsDirty) {
        emitMaterializeRflags(em, lastFlagsSub);
    }

    u16 stepCost = static_cast<u16>(std::min<u32>(block.guestInstCount > 0 ? block.guestInstCount : 1u, 4095u));
    em.subsImm(kRegFuel, kRegFuel, stepCost, true);
    em.emitEpilogue();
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
    return &it->second;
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
