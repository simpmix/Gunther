#pragma once

#include "gunther/common/types.h"
#include "gunther/gpu/shader_recompiler/spirv_emitter.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace gunther::shader {

struct ShaderBindingInfo {
    u32 set = 0;
    u32 binding = 0;
    u8 kind = 0; // 0=UBO, 1=SSBO, 2=SampledImage2D, 3=StorageImage2D
    u32 sgprOffset = 0;
};

struct CompiledSpirvShader {
    u64 contentHash = 0;
    SpvStage stage = SpvStage::Fragment;
    std::vector<u32> spirv;
    std::vector<ShaderBindingInfo> bindings;
    u32 workgroupSizeX = 64;
    u32 workgroupSizeY = 1;
    u32 workgroupSizeZ = 1;
    u32 inputMask = 0;
    u32 outputMask = 0;
    u32 sourceInstructions = 0;
    bool valid = false;
    std::string error;
};

struct ShaderCompileOptions {
    bool foldConstants = true;     // Constant fold + algebraic simplification + bitcast CSE
    bool relaxedPrecision = false; // Emit RelaxedPrecision (FP16) on Fragment ALU for Adreno/Mali GPUs
};

struct StarterShaderDesc {
    const char* name = "";
    SpvStage stage = SpvStage::Fragment;
    bool preferRelaxed = false;
    const u32* words = nullptr;
    std::size_t wordCount = 0;
};

// Clean-room GCN 1.1 (GFX7 / Liverpool) -> Binary SPIR-V 1.3 Shader Recompiler + persistent disk cache.
CompiledSpirvShader compileGcnToSpirv(const u8* code, std::size_t sizeBytes, SpvStage stage,
                                      std::size_t maxInstructions = 512,
                                      const ShaderCompileOptions& opts = {});

// Representative GCN 1.1 starter shader bank used for proactive startup preloading.
const std::vector<StarterShaderDesc>& starterShaderBank();

// Compiles every shader in starterShaderBank() to SPIR-V 1.3 (enabling RelaxedPrecision on
// fragment variants when relaxedFrag is true or the descriptor explicitly requests FP16).
std::vector<CompiledSpirvShader> compileStarterShaderBank(bool relaxedFrag = false);

// Persistent per-title shader cache (.gshc) eliminating mobile shader-compile stutter across launches.
class PersistentShaderCache {
public:
    bool loadFromFile(const std::string& path);
    bool saveToFile(const std::string& path) const;
    bool saveIfDirty(const std::string& path) const;
    bool isDirty() const { return dirty_; }
    const CompiledSpirvShader* find(u64 contentHash, SpvStage stage) const;
    void insert(CompiledSpirvShader shader);
    std::size_t size() const { return entries_.size(); }
    void clear() { entries_.clear(); dirty_ = false; }

private:
    std::unordered_map<u64, CompiledSpirvShader> entries_;
    mutable bool dirty_ = false;
};

} // namespace gunther::shader
