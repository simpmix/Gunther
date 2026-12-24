#pragma once

#include "gunther/common/types.h"

#include <array>
#include <string>
#include <vector>

namespace gunther {

struct CpuMixStats {
    u64 aluOps = 0;
    u64 simdOps = 0;
    u64 branchOps = 0;
    u64 memOps = 0;
    u64 stringOps = 0;
    u64 hleCalls = 0;
    u64 syscalls = 0;
    u64 guardedFaults = 0;
    u64 watchdogTriggers = 0;
};

struct StubCallSummary {
    std::string moduleName;
    std::string symbolName;
    std::string nid;
    u64 hits = 0;
};

struct Pm4OpStat {
    u32 opcode = 0;
    std::string name;
    u64 count = 0;
};

struct FrameProfilerSnapshot {
    static constexpr std::size_t kHistorySize = 60;
    std::array<f32, kHistorySize> frameMsHistory{};
    std::array<f32, kHistorySize> mipsHistory{};
    std::size_t sampleCount = 0;
    f32 avgFrameMs = 0.0f;
    f32 p95FrameMs = 0.0f;
    f32 maxFrameMs = 0.0f;
    f32 jitterMs = 0.0f;
    u32 stabilityScore = 100; // 0..100 composite stability rating
};

struct DiagnosticsReport {
    std::string appName;
    std::string titleId;
    std::string runState;
    std::string grade; // "A+", "A", "B", "C", "F"
    u32 stabilityScore = 100;
    u64 totalInstructions = 0;
    u64 totalFrames = 0;
    u64 totalHleCalls = 0;
    u64 totalPm4Packets = 0;
    u64 audioUnderruns = 0;
    u64 memoryBytes = 0;
    std::size_t rewindSnapshots = 0;
    u64 rewindBytes = 0;
    f32 avgFrameMs = 0.0f;
    f32 p95FrameMs = 0.0f;
    f32 jitterMs = 0.0f;
    CpuMixStats cpuMix{};
    std::vector<Pm4OpStat> topPm4Ops;
    std::vector<StubCallSummary> unresolvedStubs;
    std::vector<std::string> warnings;
    std::string faultReason;

    std::string toText() const;
};

} // namespace gunther
