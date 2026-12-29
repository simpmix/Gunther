#pragma once

#include "gunther/common/types.h"
#include "gunther/cpu/jit/ir.h"
#include "gunther/cpu/x86_64_state.h"

namespace gunther {
class MemoryManager;
}

namespace gunther::jit {

struct IrExecResult {
    bool ok = false;
    bool hitFallback = false;
    bool halted = false;
    u32 instsExecuted = 0;
    VAddr nextRip = 0;
};

// Reference differential-oracle interpreter for Gunther-DynIR blocks.
// Executes optimized IrBlock directly against CpuState + MemoryManager so tests prove
// bit-exact equivalence between X86_64Cpu and lifted IR before AArch64 hardware execution.
IrExecResult executeIrBlock(const IrBlock& block, CpuState& state, MemoryManager& mem);

} // namespace gunther::jit
