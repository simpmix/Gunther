#pragma once

#include "gunther/common/types.h"

#include <string>
#include <vector>

namespace gunther {

struct GcnInstructionInfo {
    u32 offsetBytes = 0;
    u32 word0 = 0;
    u32 word1 = 0;
    u8 sizeBytes = 4;
    std::string encoding; // SOP2, SOP1, SOPK, SOPC, SOPP, VOP2, VOP1, VOPC, VOP3, SMRD, EXP, DS, MUBUF
    std::string mnemonic;
    std::string disassembly;
};

struct GcnShaderSummary {
    std::size_t totalBytes = 0;
    std::size_t instructionCount = 0;
    u32 maxSgpr = 0;
    u32 maxVgpr = 0;
    u32 exportCount = 0;
    u32 aluOps = 0;
    u32 memOps = 0;
    u32 branches = 0;
    bool hasEndPgm = false;
    std::vector<GcnInstructionInfo> instructions;
};

// Clean-room AMD GCN 1.1 (Sea Islands / Liverpool) shader disassembler & static analyzer.
GcnShaderSummary analyzeGcnShader(const u8* code, std::size_t sizeBytes, std::size_t maxInstructions = 256);

// Clean-room GCN 1.1 -> GLSL 450 IR lifter (produces readable SPIR-V-ready GLSL source
// for SOP/VOP/EXP fragment shader patterns).
std::string translateGcnToGlsl(const u8* code, std::size_t sizeBytes, std::size_t maxInstructions = 256);

} // namespace gunther
