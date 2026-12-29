#pragma once

#include "gunther/common/types.h"
#include "gunther/cpu/jit/ir.h"

namespace gunther {
class MemoryManager;
}

namespace gunther::jit {

// Lifts a contiguous guest x86-64 basic block directly from MemoryManager into typed Gunther-DynIR.
// Covers GPR ALU, MOV, shifts, CMP/TEST, NOP, RET, JMP/Jcc, and SSE packed FP (ADD/SUB/MUL/DIV/MIN/MAX/XOR/AND/OR).
// Stops cleanly at block terminators or unsupported instructions (setting endsWithFallback=true).
IrBlock liftX86BlockToIr(const MemoryManager& mem, VAddr startRip, u32 maxGuestInsts = 64);

} // namespace gunther::jit
