#include "gunther/gpu/shader_recompiler/spirv_emitter.h"

#include <cstring>

namespace gunther::shader {

namespace {
// SPIR-V 1.3 Opcodes
constexpr u16 OpName                    = 5;
constexpr u16 OpCapability              = 17;
constexpr u16 OpExtInstImport           = 11;
constexpr u16 OpExtInst                 = 12;
constexpr u16 OpMemoryModel             = 14;
constexpr u16 OpEntryPoint              = 15;
constexpr u16 OpExecutionMode           = 16;
constexpr u16 OpTypeVoid                = 19;
constexpr u16 OpTypeBool                = 20;
constexpr u16 OpTypeInt                 = 21;
constexpr u16 OpTypeFloat               = 22;
constexpr u16 OpTypeVector              = 23;
constexpr u16 OpTypeMatrix              = 24;
constexpr u16 OpTypeImage               = 25;
constexpr u16 OpTypeSampledImage        = 27;
constexpr u16 OpTypeArray               = 28;
constexpr u16 OpTypeRuntimeArray        = 29;
constexpr u16 OpTypeStruct              = 30;
constexpr u16 OpTypePointer             = 32;
constexpr u16 OpTypeFunction            = 33;
constexpr u16 OpConstantTrue            = 41;
constexpr u16 OpConstantFalse           = 42;
constexpr u16 OpConstant                = 43;
constexpr u16 OpConstantComposite       = 44;
constexpr u16 OpFunction                = 54;
constexpr u16 OpFunctionEnd             = 56;
constexpr u16 OpVariable                = 59;
constexpr u16 OpLoad                    = 61;
constexpr u16 OpStore                   = 62;
constexpr u16 OpAccessChain             = 65;
constexpr u16 OpDecorate                = 71;
constexpr u16 OpMemberDecorate          = 72;
constexpr u16 OpVectorShuffle           = 79;
constexpr u16 OpCompositeConstruct      = 80;
constexpr u16 OpCompositeExtract        = 81;
constexpr u16 OpImageSampleImplicitLod  = 87;
constexpr u16 OpImageSampleExplicitLod  = 88;
constexpr u16 OpBitcast                 = 124;
constexpr u16 OpSelect                  = 169;
constexpr u16 OpControlBarrier          = 224;
constexpr u16 OpLoopMerge               = 246;
constexpr u16 OpSelectionMerge          = 247;
constexpr u16 OpLabel                   = 248;
constexpr u16 OpBranch                  = 249;
constexpr u16 OpBranchConditional       = 250;
constexpr u16 OpReturn                  = 253;
} // namespace

SpirvEmitter::SpirvEmitter() {
    glslExtId_ = allocId();
}

void SpirvEmitter::pushOp(std::vector<u32>& sec, u16 opcode, const std::vector<u32>& operands) {
    u32 wordCount = static_cast<u32>(operands.size() + 1u);
    sec.push_back((wordCount << 16) | static_cast<u32>(opcode));
    sec.insert(sec.end(), operands.begin(), operands.end());
}

std::vector<u32> SpirvEmitter::encodeString(const std::string& s) {
    std::size_t bytes = s.size() + 1;
    std::size_t words = (bytes + 3) / 4;
    std::vector<u32> out(words, 0);
    std::memcpy(out.data(), s.c_str(), s.size());
    return out;
}

void SpirvEmitter::setEntryPoint(SpvStage stage, SpvId fnId, const std::string& name,
                                 const std::vector<SpvId>& interfaceIds) {
    std::vector<u32> ops;
    ops.push_back(static_cast<u32>(stage));
    ops.push_back(fnId);
    auto nameWords = encodeString(name);
    ops.insert(ops.end(), nameWords.begin(), nameWords.end());
    ops.insert(ops.end(), interfaceIds.begin(), interfaceIds.end());
    pushOp(secEntry_, OpEntryPoint, ops);
}

void SpirvEmitter::setLocalSize(SpvId fnId, u32 x, u32 y, u32 z) {
    pushOp(secExecMode_, OpExecutionMode, {fnId, 17u /*LocalSize*/, x, y, z});
}

void SpirvEmitter::setOriginUpperLeft(SpvId fnId) {
    pushOp(secExecMode_, OpExecutionMode, {fnId, 7u /*OriginUpperLeft*/});
}

void SpirvEmitter::setName(SpvId id, const std::string& name) {
    if (name.empty()) return;
    std::vector<u32> ops = {id};
    auto nw = encodeString(name);
    ops.insert(ops.end(), nw.begin(), nw.end());
    pushOp(secNames_, OpName, ops);
}

void SpirvEmitter::decorateLocation(SpvId id, u32 location) {
    pushOp(secDecorations_, OpDecorate, {id, 30u /*Location*/, location});
}

void SpirvEmitter::decorateBinding(SpvId id, u32 set, u32 binding) {
    pushOp(secDecorations_, OpDecorate, {id, 34u /*DescriptorSet*/, set});
    pushOp(secDecorations_, OpDecorate, {id, 33u /*Binding*/, binding});
}

void SpirvEmitter::decorateBuiltIn(SpvId id, SpvBuiltIn builtIn) {
    pushOp(secDecorations_, OpDecorate, {id, 11u /*BuiltIn*/, static_cast<u32>(builtIn)});
}

void SpirvEmitter::decorateRelaxedPrecision(SpvId id) {
    if (id == 0 || !relaxedSet_.emplace(id, id).second) return;
    pushOp(secDecorations_, OpDecorate, {id, 0u /*RelaxedPrecision*/});
}

void SpirvEmitter::decorateBlock(SpvId structTypeId) {
    pushOp(secDecorations_, OpDecorate, {structTypeId, 2u /*Block*/});
}

void SpirvEmitter::decorateArrayStride(SpvId arrayTypeId, u32 stride) {
    pushOp(secDecorations_, OpDecorate, {arrayTypeId, 6u /*ArrayStride*/, stride});
}

void SpirvEmitter::decorateMemberOffset(SpvId structTypeId, u32 member, u32 byteOffset) {
    pushOp(secDecorations_, OpMemberDecorate, {structTypeId, member, 35u /*Offset*/, byteOffset});
}

void SpirvEmitter::decorateMatrixStride(SpvId structTypeId, u32 member, u32 stride, bool colMajor) {
    pushOp(secDecorations_, OpMemberDecorate, {structTypeId, member, colMajor ? 5u /*ColMajor*/ : 4u /*RowMajor*/});
    pushOp(secDecorations_, OpMemberDecorate, {structTypeId, member, 7u /*MatrixStride*/, stride});
}

SpvId SpirvEmitter::typeVoid() {
    if (!voidTy_) {
        voidTy_ = allocId();
        pushOp(secTypesConsts_, OpTypeVoid, {voidTy_});
    }
    return voidTy_;
}

SpvId SpirvEmitter::typeBool() {
    if (!boolTy_) {
        boolTy_ = allocId();
        pushOp(secTypesConsts_, OpTypeBool, {boolTy_});
    }
    return boolTy_;
}

SpvId SpirvEmitter::typeFloat(u32 bits) {
    if (bits == 32 && f32Ty_) return f32Ty_;
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypeFloat, {id, bits});
    if (bits == 32) f32Ty_ = id;
    return id;
}

SpvId SpirvEmitter::typeInt(u32 bits, bool isSigned) {
    if (bits == 32 && !isSigned && u32Ty_) return u32Ty_;
    if (bits == 32 && isSigned && i32Ty_) return i32Ty_;
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypeInt, {id, bits, isSigned ? 1u : 0u});
    if (bits == 32 && !isSigned) u32Ty_ = id;
    if (bits == 32 && isSigned) i32Ty_ = id;
    return id;
}

SpvId SpirvEmitter::typeVector(SpvId elemType, u32 count) {
    u64 key = (static_cast<u64>(elemType) << 32) | count;
    auto it = vecTypeCache_.find(key);
    if (it != vecTypeCache_.end()) return it->second;
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypeVector, {id, elemType, count});
    vecTypeCache_[key] = id;
    return id;
}

SpvId SpirvEmitter::typeMatrix(SpvId colVecType, u32 cols) {
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypeMatrix, {id, colVecType, cols});
    return id;
}

SpvId SpirvEmitter::typePointer(SpvStorageClass sc, SpvId pointeeType) {
    u64 key = (static_cast<u64>(sc) << 32) | pointeeType;
    auto it = ptrTypeCache_.find(key);
    if (it != ptrTypeCache_.end()) return it->second;
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypePointer, {id, static_cast<u32>(sc), pointeeType});
    ptrTypeCache_[key] = id;
    return id;
}

SpvId SpirvEmitter::typeFunction(SpvId retType, const std::vector<SpvId>& params) {
    std::string key;
    key.resize(4 + params.size() * 4);
    std::memcpy(key.data(), &retType, 4);
    if (!params.empty()) std::memcpy(key.data() + 4, params.data(), params.size() * 4);
    auto it = fnTypeCache_.find(key);
    if (it != fnTypeCache_.end()) return it->second;
    SpvId id = allocId();
    std::vector<u32> ops = {id, retType};
    ops.insert(ops.end(), params.begin(), params.end());
    pushOp(secTypesConsts_, OpTypeFunction, ops);
    fnTypeCache_[std::move(key)] = id;
    return id;
}

SpvId SpirvEmitter::typeImage2D(SpvId sampledType, bool storage) {
    u64 key = (static_cast<u64>(sampledType) << 1) | (storage ? 1ULL : 0ULL);
    auto it = imgTypeCache_.find(key);
    if (it != imgTypeCache_.end()) return it->second;
    SpvId id = allocId();
    // Dim=2D(1), Depth=0, Arrayed=0, MS=0, Sampled=(2=storage, 1=sampled), Format=Unknown(0)
    pushOp(secTypesConsts_, OpTypeImage, {id, sampledType, 1u, 0u, 0u, 0u, storage ? 2u : 1u, 0u});
    imgTypeCache_[key] = id;
    return id;
}

SpvId SpirvEmitter::typeSampledImage(SpvId imageType) {
    auto it = sampledImgTypeCache_.find(imageType);
    if (it != sampledImgTypeCache_.end()) return it->second;
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypeSampledImage, {id, imageType});
    sampledImgTypeCache_[imageType] = id;
    return id;
}

SpvId SpirvEmitter::typeStruct(const std::vector<SpvId>& members) {
    // Only deduplicate empty/un-decorated or single-member runtime structs by caller convention;
    // cache caller-identical structs here only if explicitly reused via key (caller handles block offsets).
    SpvId id = allocId();
    std::vector<u32> ops = {id};
    ops.insert(ops.end(), members.begin(), members.end());
    pushOp(secTypesConsts_, OpTypeStruct, ops);
    return id;
}

SpvId SpirvEmitter::typeArray(SpvId elemType, SpvId lengthConstId) {
    u64 key = (static_cast<u64>(elemType) << 32) | lengthConstId;
    auto it = arrayTypeCache_.find(key);
    if (it != arrayTypeCache_.end()) return it->second;
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypeArray, {id, elemType, lengthConstId});
    arrayTypeCache_[key] = id;
    return id;
}

SpvId SpirvEmitter::typeRuntimeArray(SpvId elemType) {
    auto it = rtArrayTypeCache_.find(elemType);
    if (it != rtArrayTypeCache_.end()) return it->second;
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpTypeRuntimeArray, {id, elemType});
    rtArrayTypeCache_[elemType] = id;
    return id;
}

SpvId SpirvEmitter::constBool(bool val) {
    SpvId t = typeBool();
    if (val) {
        if (!trueId_) {
            trueId_ = allocId();
            pushOp(secTypesConsts_, OpConstantTrue, {t, trueId_});
        }
        return trueId_;
    }
    if (!falseId_) {
        falseId_ = allocId();
        pushOp(secTypesConsts_, OpConstantFalse, {t, falseId_});
    }
    return falseId_;
}

SpvId SpirvEmitter::constU32(u32 val) {
    auto it = u32ConstCache_.find(val);
    if (it != u32ConstCache_.end()) return it->second;
    SpvId t = typeInt(32, false);
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpConstant, {t, id, val});
    u32ConstCache_[val] = id;
    return id;
}

SpvId SpirvEmitter::constI32(i32 val) {
    u32 bits = static_cast<u32>(val);
    auto it = i32ConstCache_.find(bits);
    if (it != i32ConstCache_.end()) return it->second;
    SpvId t = typeInt(32, true);
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpConstant, {t, id, bits});
    i32ConstCache_[bits] = id;
    return id;
}

SpvId SpirvEmitter::constF32(f32 val) {
    u32 bits = 0;
    std::memcpy(&bits, &val, 4);
    auto it = f32ConstCache_.find(bits);
    if (it != f32ConstCache_.end()) return it->second;
    SpvId t = typeFloat(32);
    SpvId id = allocId();
    pushOp(secTypesConsts_, OpConstant, {t, id, bits});
    f32ConstCache_[bits] = id;
    return id;
}

SpvId SpirvEmitter::constComposite(SpvId compositeType, const std::vector<SpvId>& constituents) {
    SpvId id = allocId();
    std::vector<u32> ops = {compositeType, id};
    ops.insert(ops.end(), constituents.begin(), constituents.end());
    pushOp(secTypesConsts_, OpConstantComposite, ops);
    return id;
}

SpvId SpirvEmitter::addVariable(SpvId ptrType, SpvStorageClass sc) {
    SpvId id = allocId();
    pushOp(secGlobals_, OpVariable, {ptrType, id, static_cast<u32>(sc)});
    return id;
}

void SpirvEmitter::beginFunction(SpvId retType, SpvId fnId, SpvId fnType) {
    pushOp(secFunctions_, OpFunction, {retType, fnId, 0u /*None*/, fnType});
}

void SpirvEmitter::emitLabel(SpvId labelId) {
    pushOp(secFunctions_, OpLabel, {labelId});
}

void SpirvEmitter::endFunction() {
    pushOp(secFunctions_, OpFunctionEnd, {});
}

void SpirvEmitter::emitLoad(SpvId resType, SpvId resId, SpvId ptrId) {
    pushOp(secFunctions_, OpLoad, {resType, resId, ptrId});
}

void SpirvEmitter::emitStore(SpvId ptrId, SpvId objId) {
    pushOp(secFunctions_, OpStore, {ptrId, objId});
}

void SpirvEmitter::emitAccessChain(SpvId resType, SpvId resId, SpvId basePtr, const std::vector<SpvId>& indices) {
    std::vector<u32> ops = {resType, resId, basePtr};
    ops.insert(ops.end(), indices.begin(), indices.end());
    pushOp(secFunctions_, OpAccessChain, ops);
}

void SpirvEmitter::emitCompositeConstruct(SpvId resType, SpvId resId, const std::vector<SpvId>& parts) {
    std::vector<u32> ops = {resType, resId};
    ops.insert(ops.end(), parts.begin(), parts.end());
    pushOp(secFunctions_, OpCompositeConstruct, ops);
}

void SpirvEmitter::emitCompositeExtract(SpvId resType, SpvId resId, SpvId composite, u32 index) {
    pushOp(secFunctions_, OpCompositeExtract, {resType, resId, composite, index});
}

void SpirvEmitter::emitVectorShuffle(SpvId resType, SpvId resId, SpvId vec1, SpvId vec2, const std::vector<u32>& comps) {
    std::vector<u32> ops = {resType, resId, vec1, vec2};
    ops.insert(ops.end(), comps.begin(), comps.end());
    pushOp(secFunctions_, OpVectorShuffle, ops);
}

void SpirvEmitter::emitBitcast(SpvId resType, SpvId resId, SpvId operand) {
    pushOp(secFunctions_, OpBitcast, {resType, resId, operand});
}

void SpirvEmitter::emitSelect(SpvId resType, SpvId resId, SpvId cond, SpvId objTrue, SpvId objFalse) {
    pushOp(secFunctions_, OpSelect, {resType, resId, cond, objTrue, objFalse});
}

void SpirvEmitter::emitBinary(u16 opcode, SpvId resType, SpvId resId, SpvId a, SpvId b) {
    pushOp(secFunctions_, opcode, {resType, resId, a, b});
}

void SpirvEmitter::emitTernary(u16 opcode, SpvId resType, SpvId resId, SpvId a, SpvId b, SpvId c) {
    pushOp(secFunctions_, opcode, {resType, resId, a, b, c});
}

void SpirvEmitter::emitUnary(u16 opcode, SpvId resType, SpvId resId, SpvId a) {
    pushOp(secFunctions_, opcode, {resType, resId, a});
}

void SpirvEmitter::emitGlslExt(u32 extOpcode, SpvId resType, SpvId resId, const std::vector<SpvId>& args) {
    std::vector<u32> ops = {resType, resId, glslExtId_, extOpcode};
    ops.insert(ops.end(), args.begin(), args.end());
    pushOp(secFunctions_, OpExtInst, ops);
}

void SpirvEmitter::emitImageSampleImplicit(SpvId resType, SpvId resId, SpvId sampledImage, SpvId uv) {
    pushOp(secFunctions_, OpImageSampleImplicitLod, {resType, resId, sampledImage, uv});
}

void SpirvEmitter::emitImageSampleExplicitLod(SpvId resType, SpvId resId, SpvId sampledImage, SpvId uv, SpvId lod) {
    pushOp(secFunctions_, OpImageSampleExplicitLod, {resType, resId, sampledImage, uv, 2u /*Lod*/, lod});
}

void SpirvEmitter::emitControlBarrier(SpvId execScope, SpvId memScope, SpvId semantics) {
    pushOp(secFunctions_, OpControlBarrier, {execScope, memScope, semantics});
}

void SpirvEmitter::emitReturn() {
    pushOp(secFunctions_, OpReturn, {});
}

void SpirvEmitter::emitBranch(SpvId targetLabel) {
    pushOp(secFunctions_, OpBranch, {targetLabel});
}

void SpirvEmitter::emitBranchConditional(SpvId cond, SpvId trueLabel, SpvId falseLabel) {
    pushOp(secFunctions_, OpBranchConditional, {cond, trueLabel, falseLabel});
}

void SpirvEmitter::emitSelectionMerge(SpvId mergeLabel, u32 control) {
    pushOp(secFunctions_, OpSelectionMerge, {mergeLabel, control});
}

void SpirvEmitter::emitLoopMerge(SpvId mergeLabel, SpvId continueLabel, u32 control) {
    pushOp(secFunctions_, OpLoopMerge, {mergeLabel, continueLabel, control});
}

std::vector<u32> SpirvEmitter::finalize() const {
    std::vector<u32> out;
    out.reserve(5 + secEntry_.size() + secExecMode_.size() + secNames_.size() + secDecorations_.size() +
                secTypesConsts_.size() + secGlobals_.size() + secFunctions_.size() + 16);

    // 5-word SPIR-V header
    out.push_back(kMagic);
    out.push_back(kVersion13);
    out.push_back(kGeneratorId);
    out.push_back(nextId_);
    out.push_back(0u);

    // Capabilities
    pushOp(out, OpCapability, {1u /*Shader*/});

    // ExtInstImport "GLSL.std.450"
    std::vector<u32> extOps = {glslExtId_};
    auto extName = encodeString("GLSL.std.450");
    extOps.insert(extOps.end(), extName.begin(), extName.end());
    pushOp(out, OpExtInstImport, extOps);

    // MemoryModel Logical GLSL450
    pushOp(out, OpMemoryModel, {0u /*Logical*/, 1u /*GLSL450*/});

    out.insert(out.end(), secEntry_.begin(), secEntry_.end());
    out.insert(out.end(), secExecMode_.begin(), secExecMode_.end());
    out.insert(out.end(), secNames_.begin(), secNames_.end());
    out.insert(out.end(), secDecorations_.begin(), secDecorations_.end());
    out.insert(out.end(), secTypesConsts_.begin(), secTypesConsts_.end());
    out.insert(out.end(), secGlobals_.begin(), secGlobals_.end());
    out.insert(out.end(), secFunctions_.begin(), secFunctions_.end());
    return out;
}

SpirvCheckResult validateSpirvBinary(const std::vector<u32>& words) {
    if (words.size() < 5) return {false, 0, "SPIR-V binary shorter than 5-word header"};
    if (words[0] != SpirvEmitter::kMagic) return {false, 0, "Invalid SPIR-V magic"};
    if (words[1] < 0x00010000u || words[1] > 0x00010600u) return {false, 0, "Unsupported SPIR-V version"};
    u32 bound = words[3];
    if (bound == 0) return {false, 0, "SPIR-V ID bound is zero"};
    std::size_t pos = 5;
    u32 count = 0;
    u32 entryPoints = 0;
    bool inFunction = false;
    bool inBlock = false;
    u32 labelsInFunc = 0;
    while (pos < words.size()) {
        u32 wordCount = words[pos] >> 16;
        u16 opcode = static_cast<u16>(words[pos] & 0xFFFFu);
        if (wordCount == 0 || pos + wordCount > words.size()) {
            return {false, count, "Truncated or zero-length SPIR-V instruction"};
        }
        if (opcode == OpEntryPoint) entryPoints++;
        else if (opcode == OpFunction) {
            if (inFunction) return {false, count, "Nested OpFunction"};
            if (wordCount < 5 || words[pos + 1] == 0 || words[pos + 1] >= bound ||
                words[pos + 2] == 0 || words[pos + 2] >= bound ||
                words[pos + 4] == 0 || words[pos + 4] >= bound) {
                return {false, count, "Invalid OpFunction ID"};
            }
            inFunction = true;
            inBlock = false;
            labelsInFunc = 0;
        } else if (opcode == OpLabel) {
            if (!inFunction) return {false, count, "OpLabel outside function"};
            if (inBlock) return {false, count, "Unterminated basic block before OpLabel"};
            if (wordCount < 2 || words[pos + 1] == 0 || words[pos + 1] >= bound) {
                return {false, count, "Invalid OpLabel ID"};
            }
            inBlock = true;
            labelsInFunc++;
        } else if (opcode == OpReturn || opcode == OpBranch || opcode == OpBranchConditional) {
            if (!inBlock) return {false, count, "Terminator outside basic block"};
            inBlock = false;
        } else if (opcode == OpFunctionEnd) {
            if (!inFunction) return {false, count, "Unmatched OpFunctionEnd"};
            if (inBlock) return {false, count, "Unterminated basic block at OpFunctionEnd"};
            if (labelsInFunc == 0) return {false, count, "OpFunction missing entry OpLabel"};
            inFunction = false;
        } else if (opcode == OpTypeVoid || opcode == OpTypeBool || opcode == OpTypeInt ||
                   opcode == OpTypeFloat || opcode == OpTypeVector || opcode == OpTypeMatrix ||
                   opcode == OpTypeImage || opcode == OpTypeSampledImage || opcode == OpTypeArray ||
                   opcode == OpTypeRuntimeArray || opcode == OpTypeStruct || opcode == OpTypePointer ||
                   opcode == OpTypeFunction) {
            if (wordCount < 2 || words[pos + 1] == 0 || words[pos + 1] >= bound) {
                return {false, count, "Invalid OpType result ID"};
            }
        }
        pos += wordCount;
        count++;
    }
    if (inFunction) return {false, count, "Unclosed OpFunction"};
    if (entryPoints == 0) return {false, count, "Missing OpEntryPoint"};
    return {true, count, {}};
}

} // namespace gunther::shader
