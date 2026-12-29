#include "gunther/cpu/jit/jit_backend.h"
#include "gunther/common/logger.h"
#include "gunther/memory/memory_manager.h"

#include <cstddef>
#include <cstring>
#include <fstream>

namespace gunther::jit {

namespace {
constexpr u32 gprByteOffset(u8 idx) {
    return static_cast<u32>(offsetof(CpuState, gpr) + static_cast<std::size_t>(idx & 15u) * 8u);
}
constexpr u32 ripByteOffset() {
    return static_cast<u32>(offsetof(CpuState, rip));
}
constexpr u32 xmmByteOffset(u8 idx) {
    return static_cast<u32>(offsetof(CpuState, xmm) + static_cast<std::size_t>(idx & 15u) * sizeof(XmmReg));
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

    // Simple per-SSA register allocator using scratch pool X0..X7 for scalar temps
    // and V16..V31 pinned to guest XMM0..XMM15.
    auto vregFor = [](ValueId id) -> u8 {
        return static_cast<u8>(id % 8u); // X0..X7
    };

    for (const auto& ins : block.insts) {
        if (ins.dead || ins.op == IrOp::Nop) continue;
        switch (ins.op) {
            case IrOp::Const64:
                em.movImm64(vregFor(ins.dst), ins.imm);
                break;

            case IrOp::ReadGpr:
                em.ldrUnsigned(vregFor(ins.dst), kRegCpuState, gprByteOffset(ins.reg), 8);
                break;

            case IrOp::WriteGpr:
                em.strUnsigned(vregFor(ins.a), kRegCpuState, gprByteOffset(ins.reg), 8);
                break;

            case IrOp::ReadXmm:
                em.ldrQ(static_cast<u8>(16u + (ins.reg & 15u)), kRegCpuState, xmmByteOffset(ins.reg));
                break;

            case IrOp::WriteXmm:
                em.strQ(static_cast<u8>(16u + (ins.reg & 15u)), kRegCpuState, xmmByteOffset(ins.reg));
                break;

            case IrOp::Add:
                em.addReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8, false);
                break;

            case IrOp::Sub:
                em.subReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8, false);
                break;

            case IrOp::Mul:
            case IrOp::IMul:
                em.mulReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8);
                break;

            case IrOp::And:
                em.andReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8, false);
                break;

            case IrOp::Or:
                em.orrReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8);
                break;

            case IrOp::Xor:
                em.eorReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8);
                break;

            case IrOp::Shl:
                em.lslReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8);
                break;

            case IrOp::Shr:
                em.lsrReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8);
                break;

            case IrOp::Sar:
                em.asrReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8);
                break;

            case IrOp::Ror:
                em.rorReg(vregFor(ins.dst), vregFor(ins.a), vregFor(ins.b), ins.byteSize == 8);
                break;

            case IrOp::Clz:
                em.clz(vregFor(ins.dst), vregFor(ins.a), ins.byteSize == 8);
                break;

            case IrOp::Bswap:
                em.rev(vregFor(ins.dst), vregFor(ins.a), ins.byteSize == 8);
                break;

            case IrOp::Fence:
                em.dmbIsh();
                break;

            case IrOp::Load:
                if (fastmem_) {
                    em.ldrRegOffset(vregFor(ins.dst), kRegMemBase, vregFor(ins.a), ins.byteSize);
                } else {
                    em.nop();
                }
                break;

            case IrOp::Store:
                if (fastmem_) {
                    em.strRegOffset(vregFor(ins.b), kRegMemBase, vregFor(ins.a), ins.byteSize);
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

            default:
                em.nop();
                break;
        }
    }

    // Write back end RIP & decrement slice fuel counter
    em.movImm64(kRegTmp0, block.endRip);
    em.strUnsigned(kRegTmp0, kRegCpuState, ripByteOffset(), 8);
    u16 stepCost = static_cast<u16>(std::min<u32>(block.guestInstCount > 0 ? block.guestInstCount : 1u, 4095u));
    em.subsImm(kRegFuel, kRegFuel, stepCost, true);
    em.emitEpilogue();
}

const CompiledBlock* AArch64JitBackend::compileIrBlock(IrBlock& block, u64 codeGen) {
    IrOptStats opt = optimizeIrBlock(block);
    AArch64Emitter em;
    lowerIrToAArch64(block, em);
    const std::size_t bytes = em.byteSize();

    std::lock_guard<std::mutex> lock(mutex_);
    if (arena_.valid()) {
        if (writeCursor_ + bytes > arena_.size) {
            // Simple full flush when the 32 MiB W^X ring fills up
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
    // Future fast-edge direct branch patching hook when successor RIP is already compiled.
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
    u32 magic = 0x54494A47u; // "GJIT"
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
