#pragma once

#include "gunther/common/types.h"
#include "gunther/cpu/jit/jit_backend.h"
#include "gunther/cpu/x86_64_state.h"
#include "gunther/diagnostics/flight_recorder.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

class MemoryManager;

enum class StepOutcome : u8 {
    Ok = 0,
    HleCall = 1,
    Syscall = 2,
    Halted = 3,
    Breakpoint = 4,
    Fault = 5,
};

using HleDispatchFn = std::function<bool(VAddr thunkAddr, CpuState& state)>;
using SyscallDispatchFn = std::function<bool(u64 syscallNum, CpuState& state)>;

class X86_64Cpu {
public:
    explicit X86_64Cpu(MemoryManager& mem);

    void reset();
    CpuState& state() { return state_; }
    const CpuState& state() const { return state_; }

    void setHleDispatcher(HleDispatchFn fn);
    void setSyscallDispatcher(SyscallDispatchFn fn);

    void addBreakpoint(VAddr addr);
    void removeBreakpoint(VAddr addr);
    void clearBreakpoints();
    bool hasBreakpoint(VAddr addr) const;

    // Execute one instruction at state_.rip
    StepOutcome step();

    // Execute up to maxInstructions; returns number actually executed
    u64 run(u64 maxInstructions, StepOutcome* outStopReason = nullptr);

    // High-speed batched loop used by Emulator::workerLoop() and runSync()
    u64 runBatch(u64 maxInstructions, StepOutcome* outStopReason,
                 const std::atomic<bool>* stopFlag,
                 const std::atomic<bool>* pauseFlag,
                 const std::atomic<u64>* flipCounter, u64 flipBaseline,
                 bool watchdogEnabled, u64 watchdogMaxSpinSteps,
                 u64& spinSteps, VAddr& prevRip, std::array<u64, 16>& spinGprSnap,
                 u64& spinRflagsSnap, bool& watchdogFired,
                 std::atomic<bool>* yieldFlag = nullptr);

    // Pre-decoded instruction cache controls (exact SMC invalidation via MemoryManager codeGen)
    void setDecodeCacheEnabled(bool enabled) { decodeCacheEnabled_ = enabled; }
    bool decodeCacheEnabled() const { return decodeCacheEnabled_; }
    void invalidateDecodeCache();
    u64 decodeCacheHits() const { return cacheHits_; }
    u64 decodeCacheMisses() const { return cacheMisses_; }
    u64 fusedInstructionHits() const { return fusedHits_; }

    // Live Gunther-DynIR AArch64 JIT controls & telemetry (active on __aarch64__ hosts)
    void setJitEnabled(bool enabled);
    bool jitEnabled() const { return jitEnabled_; }
    void setJitHotThreshold(u32 hits) { jitHotThreshold_.store(hits > 0 ? hits : 1u, std::memory_order_relaxed); }
    void setJitTuning(u32 hotThreshold, u32 burstCap) {
        jitHotThreshold_.store(hotThreshold < 4u ? 4u : (hotThreshold > 256u ? 256u : hotThreshold), std::memory_order_relaxed);
        jitBurstCap_.store(burstCap < 1u ? 1u : (burstCap > 32u ? 32u : burstCap), std::memory_order_relaxed);
    }
    u32 jitHotThreshold() const { return jitHotThreshold_.load(std::memory_order_relaxed); }
    u32 jitBurstCap() const { return jitBurstCap_.load(std::memory_order_relaxed); }
    jit::JitStats jitStats() const { return jitBackend_ ? jitBackend_->stats() : jit::JitStats{}; }
    u64 jitBlockHits() const { return jitBlockHits_; }

    // Invoke a guest function synchronously from host (saves/restores return sentinel)
    bool callGuest(VAddr entry, u64 arg0 = 0, u64 arg1 = 0, u64 arg2 = 0, u64 arg3 = 0, u64 maxInstructions = 1000000);

    // Clean disassembler for debugger UI (reads up to 15 bytes from memory)
    std::string disassembleAt(VAddr addr, std::size_t* outLen = nullptr) const;
    std::vector<std::pair<VAddr, std::string>> disassembleRange(VAddr startAddr, std::size_t count) const;

    CpuMixStats mixStats() const { return mix_; }
    void resetMixStats() { mix_ = CpuMixStats{}; }

private:
    u64 readReg(int reg, int size, bool highByte = false) const;
    void writeReg(int reg, int size, u64 val, bool highByte = false);
    u64 readRm(int mod, int rm, u64 ea, int size, bool& ok, bool highByte = false) const;
    bool writeRm(int mod, int rm, u64 ea, int size, u64 val, bool highByte = false);

    bool push64(u64 val);
    bool pop64(u64& out);

    bool evalCondition(u8 cc) const;
    void updateFlagsLogic(u64 result, int size);
    void updateFlagsAdd(u64 a, u64 b, u64 carryIn, u64 res, int size);
    void updateFlagsSub(u64 a, u64 b, u64 borrowIn, u64 res, int size);
    void updateFlagsParity(u8 lowByte);

    struct ModRM {
        u8 mod = 0;
        u8 reg = 0;
        u8 rm = 0;
        bool hasEa = false;
        u64 ea = 0;
        bool ripRelative = false;
        i64 ripDisp = 0;
        std::size_t bytesConsumed = 0;
    };

    bool decodeModRM(const u8* code, std::size_t avail, std::size_t& pos,
                     bool rexB, bool rexX, bool addr32, u8 segOverride,
                     ModRM& out, VAddr nextRipAfterModrmIfNoImm = 0, std::size_t immSize = 0) const;

    bool execAlu(u8 op, u64 dst, u64 src, int size, u64& out, bool& writeBack);
    StepOutcome execTwoByte(const u8* code, std::size_t avail, std::size_t& pos,
                            bool rex, bool rexR, bool rexX, bool rexB, bool rexW,
                            bool op66, bool repF3, bool repF2, bool addr32, u8 segOverride, VAddr ripStart);
    StepOutcome execX87(const u8* code, std::size_t avail, std::size_t& pos,
                        u8 escOpcode, bool rexB, bool rexX, bool addr32, u8 segOverride);

    void fault(const std::string& msg);
    void fault(const char* msg);

    enum class FastOp : u8 {
        None = 0,
        Nop,
        Ret,
        Leave,
        PushR64,
        PopR64,
        PushImm,
        MovRImm,
        MovRR,
        MovRMem,
        MovMemR,
        MovMemImm,
        LeaRMem,
        AluRR,
        AluRMem,
        AluMemR,
        AluRImm,
        AluMemImm,
        TestRR,
        TestRImm,
        ShiftRImm,
        JccRel,
        JmpRel,
        CallRel,
        MovzxRR,
        MovzxRMem,
        MovsxRR,
        MovsxRMem,
        MovsxdRR,
        MovsxdRMem,
        ImulRR,
        ImulRImm,
        IncDecR,
        SetccR,
        CmovccRR,
        CdqCqo,
        XchgRAx,
        XorpsPd,
        MovVecRR,
        MovVecRMem,
        MovVecMemR,
        Cvtsi2SsSd,
        CvttSsSd2Si,
        UcomiSsSd,
        MovssSdRR,
        MovssSdRMem,
        MovssSdMemR,
        ArithSsSdRR,
        ArithSsSdRMem,
        // Peephole-fused 2-instruction super-ops (ALU/TEST/INC/DEC + Jcc in ONE dispatch!)
        FusedAluRImmJcc,
        FusedAluRRJcc,
        FusedTestRRJcc,
        FusedIncDecRJcc,
    };

    static constexpr u8 kDF_HiByte   = 1 << 0;
    static constexpr u8 kDF_Addr32   = 1 << 1;
    static constexpr u8 kDF_Fs       = 1 << 2;
    static constexpr u8 kDF_Gs       = 1 << 3;
    static constexpr u8 kDF_IsDouble = 1 << 4;
    static constexpr u8 kDF_SimpleEa = 1 << 5; // ea = gpr[baseReg] + disp (no index/seg/addr32/ripRel)
    static constexpr u8 kDF_SrcIsReg = 1 << 6; // for ALU r/m, r vs r, r/m
    static constexpr u8 kDF_SseLoad  = 1 << 7;

    struct DecodedInst {
        u64 rip = ~0ULL;
        u64 codeGen = 0;
        u64 imm = 0;
        u64 branchTarget = 0; // Target RIP for fused super-ops
        i32 disp = 0;
        FastOp kind = FastOp::None;
        u8 len = 0;           // Total consumed bytes (for fused ops, covers both instructions)
        u8 opSize = 4;
        u8 subOp = 0;
        u8 cc = 0;            // Condition code for fused Jcc
        u8 rIdx = 0;
        u8 rmIdx = 0;
        u8 baseReg = 0xFF;
        u8 idxReg = 0xFF;
        u8 scale = 0;
        u8 flags = 0;
        u8 srcSize = 0;
        DecodedInst* nextHint = nullptr; // Chained direct-slot hint (zero hash on hot edges!)
    };

    static constexpr std::size_t kDecodeCacheSize = 8192;
    static constexpr std::size_t kDecodeCacheMask = kDecodeCacheSize - 1;
    static std::size_t cacheIndex(VAddr rip) {
        return static_cast<std::size_t>((rip ^ (rip >> 11)) & kDecodeCacheMask);
    }

    StepOutcome stepSlow(VAddr ripStart);
    bool tryPopulateCache(VAddr ripStart, u64 codeGen, u64 tlbGen, DecodedInst& out, bool allowFusion);
    u8 execDecoded(const DecodedInst& d, u64 tlbGen, u64& codeGen, StepOutcome& outOutcome);
    u64 calcDecodedEa(const DecodedInst& d) const;
    void ensureDecodeCache();
    void ensureJitInitialized();

    MemoryManager& mem_;
    CpuState state_{};
    CpuMixStats mix_{};
    HleDispatchFn hleDispatcher_;
    SyscallDispatchFn syscallDispatcher_;
    std::set<VAddr> breakpoints_;
    bool hasBreakpoints_ = false;
    bool decodeCacheEnabled_ = true;
    u64 lastCodePage_ = ~0ULL;
    u64 cacheHits_ = 0;
    u64 cacheMisses_ = 0;
    u64 fusedHits_ = 0;
    bool jitEnabled_ = true;
    std::atomic<u32> jitHotThreshold_{16};
    std::atomic<u32> jitBurstCap_{4};
    u64 jitBlockHits_ = 0;
    std::unique_ptr<jit::AArch64JitBackend> jitBackend_;
    std::unordered_map<VAddr, u32> blockHeat_;
    std::unique_ptr<std::array<DecodedInst, kDecodeCacheSize>> decodeCache_;
};

} // namespace gunther
