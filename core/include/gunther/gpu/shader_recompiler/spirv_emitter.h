#pragma once

#include "gunther/common/types.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther::shader {

using SpvId = u32;

enum class SpvStage : u8 {
    Vertex = 0,
    Fragment = 4,
    GLCompute = 5,
};

enum class SpvStorageClass : u32 {
    UniformConstant = 0,
    Input = 1,
    Uniform = 2,
    Output = 3,
    Workgroup = 4,
    Private = 6,
    Function = 7,
    PushConstant = 9,
    StorageBuffer = 12,
};

enum class SpvBuiltIn : u32 {
    Position = 0,
    FragCoord = 15,
    WorkgroupId = 26,
    LocalInvocationId = 27,
    GlobalInvocationId = 28,
    VertexIndex = 42,
    InstanceIndex = 43,
};

// Clean-room zero-dependency SPIR-V 1.3 binary emitter following SPIR-V §2.4 Logical Layout.
// Generates compact, valid Vulkan shader modules directly in memory in sub-millisecond time
// (eliminates 12+ MiB glslang/shaderc bloat inside the Android APK).
class SpirvEmitter {
public:
    static constexpr u32 kMagic = 0x07230203u;
    static constexpr u32 kVersion13 = 0x00010300u;
    static constexpr u32 kGeneratorId = 0x47554E54u; // "GUNT"

    SpirvEmitter();

    SpvId allocId() { return nextId_++; }
    SpvId glslExtInst() const { return glslExtId_; }

    void setEntryPoint(SpvStage stage, SpvId fnId, const std::string& name,
                       const std::vector<SpvId>& interfaceIds);
    void setLocalSize(SpvId fnId, u32 x, u32 y, u32 z);
    void setOriginUpperLeft(SpvId fnId);
    void setName(SpvId id, const std::string& name);

    // Decorations
    void decorateLocation(SpvId id, u32 location);
    void decorateBinding(SpvId id, u32 set, u32 binding);
    void decorateBuiltIn(SpvId id, SpvBuiltIn builtIn);
    void decorateRelaxedPrecision(SpvId id);
    void decorateBlock(SpvId structTypeId);
    void decorateArrayStride(SpvId arrayTypeId, u32 stride);
    void decorateMemberOffset(SpvId structTypeId, u32 member, u32 byteOffset);
    void decorateMatrixStride(SpvId structTypeId, u32 member, u32 stride, bool colMajor = true);

    // Types & constants (deduplicated where appropriate)
    SpvId typeVoid();
    SpvId typeBool();
    SpvId typeFloat(u32 bits = 32);
    SpvId typeInt(u32 bits = 32, bool isSigned = false);
    SpvId typeVector(SpvId elemType, u32 count);
    SpvId typeMatrix(SpvId colVecType, u32 cols);
    SpvId typePointer(SpvStorageClass sc, SpvId pointeeType);
    SpvId typeFunction(SpvId retType, const std::vector<SpvId>& params = {});
    SpvId typeImage2D(SpvId sampledType, bool storage = false);
    SpvId typeSampledImage(SpvId imageType);
    SpvId typeStruct(const std::vector<SpvId>& members);
    SpvId typeArray(SpvId elemType, SpvId lengthConstId);
    SpvId typeRuntimeArray(SpvId elemType);

    SpvId constBool(bool val);
    SpvId constU32(u32 val);
    SpvId constI32(i32 val);
    SpvId constF32(f32 val);
    SpvId constComposite(SpvId compositeType, const std::vector<SpvId>& constituents);
    SpvId addVariable(SpvId ptrType, SpvStorageClass sc);

    // Function & instruction emission
    void beginFunction(SpvId retType, SpvId fnId, SpvId fnType);
    void emitLabel(SpvId labelId);
    void endFunction();

    void emitLoad(SpvId resType, SpvId resId, SpvId ptrId);
    void emitStore(SpvId ptrId, SpvId objId);
    void emitAccessChain(SpvId resType, SpvId resId, SpvId basePtr, const std::vector<SpvId>& indices);
    void emitCompositeConstruct(SpvId resType, SpvId resId, const std::vector<SpvId>& parts);
    void emitCompositeExtract(SpvId resType, SpvId resId, SpvId composite, u32 index);
    void emitVectorShuffle(SpvId resType, SpvId resId, SpvId vec1, SpvId vec2, const std::vector<u32>& comps);
    void emitBitcast(SpvId resType, SpvId resId, SpvId operand);
    void emitSelect(SpvId resType, SpvId resId, SpvId cond, SpvId objTrue, SpvId objFalse);
    void emitBinary(u16 opcode, SpvId resType, SpvId resId, SpvId a, SpvId b);
    void emitTernary(u16 opcode, SpvId resType, SpvId resId, SpvId a, SpvId b, SpvId c);
    void emitUnary(u16 opcode, SpvId resType, SpvId resId, SpvId a);
    void emitGlslExt(u32 extOpcode, SpvId resType, SpvId resId, const std::vector<SpvId>& args);
    void emitImageSampleImplicit(SpvId resType, SpvId resId, SpvId sampledImage, SpvId uv);
    void emitImageSampleExplicitLod(SpvId resType, SpvId resId, SpvId sampledImage, SpvId uv, SpvId lod);
    void emitControlBarrier(SpvId execScope, SpvId memScope, SpvId semantics);
    void emitReturn();
    void emitBranch(SpvId targetLabel);
    void emitBranchConditional(SpvId cond, SpvId trueLabel, SpvId falseLabel);
    void emitSelectionMerge(SpvId mergeLabel, u32 control = 0);
    void emitLoopMerge(SpvId mergeLabel, SpvId continueLabel, u32 control = 0);

    std::vector<u32> finalize() const;

private:
    static void pushOp(std::vector<u32>& sec, u16 opcode, const std::vector<u32>& operands);
    static std::vector<u32> encodeString(const std::string& s);

    SpvId nextId_ = 1;
    SpvId glslExtId_ = 0;

    std::vector<u32> secEntry_;
    std::vector<u32> secExecMode_;
    std::vector<u32> secNames_;
    std::vector<u32> secDecorations_;
    std::vector<u32> secTypesConsts_;
    std::vector<u32> secGlobals_;
    std::vector<u32> secFunctions_;

    SpvId voidTy_ = 0;
    SpvId boolTy_ = 0;
    SpvId f32Ty_ = 0;
    SpvId u32Ty_ = 0;
    SpvId i32Ty_ = 0;
    SpvId trueId_ = 0;
    SpvId falseId_ = 0;
    std::unordered_map<u64, SpvId> vecTypeCache_;
    std::unordered_map<u64, SpvId> ptrTypeCache_;
    std::unordered_map<u64, SpvId> imgTypeCache_;
    std::unordered_map<SpvId, SpvId> sampledImgTypeCache_;
    std::unordered_map<SpvId, SpvId> rtArrayTypeCache_;
    std::unordered_map<u64, SpvId> arrayTypeCache_;
    std::unordered_map<std::string, SpvId> fnTypeCache_;
    std::unordered_map<u32, SpvId> u32ConstCache_;
    std::unordered_map<u32, SpvId> i32ConstCache_;
    std::unordered_map<u32, SpvId> f32ConstCache_;
    std::unordered_map<u64, SpvId> relaxedSet_;
};

struct SpirvCheckResult {
    bool ok = false;
    u32 instructionCount = 0;
    std::string error;
};

// Lightweight built-in validator asserting SPIR-V magic, version, bound, word lengths & termination.
SpirvCheckResult validateSpirvBinary(const std::vector<u32>& words);

} // namespace gunther::shader
