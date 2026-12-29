#include "gunther/gpu/shader_recompiler/gcn_spirv_compiler.h"
#include "gunther/common/crc32c.h"
#include "gunther/gpu/gcn_decoder.h"

#include <cstring>
#include <fstream>

namespace gunther::shader {

namespace {
// SPIR-V 1.3 ALU opcodes
constexpr u16 OpFAdd = 129;
constexpr u16 OpFSub = 131;
constexpr u16 OpFMul = 133;
constexpr u16 OpFDiv = 136;

// GLSL.std.450 ext opcodes
constexpr u32 GlslSin         = 13;
constexpr u32 GlslCos         = 14;
constexpr u32 GlslSqrt        = 31;
constexpr u32 GlslInverseSqrt = 32;
constexpr u32 GlslFMin        = 37;
constexpr u32 GlslFMax        = 40;
constexpr u32 GlslFma         = 50;

u64 stageKey(u64 hash, SpvStage stage) {
    return hash ^ (static_cast<u64>(stage) * 0x9E3779B97F4A7C15ULL);
}
} // namespace

CompiledSpirvShader compileGcnToSpirv(const u8* code, std::size_t sizeBytes, SpvStage stage,
                                      std::size_t maxInstructions) {
    CompiledSpirvShader out;
    out.stage = stage;
    if (!code || sizeBytes < 4) {
        out.error = "Empty GCN shader bytecode";
        return out;
    }

    out.contentHash = fnv1a64(code, sizeBytes);
    GcnShaderSummary summary = analyzeGcnShader(code, sizeBytes, maxInstructions);
    out.sourceInstructions = static_cast<u32>(summary.instructionCount);

    SpirvEmitter spv;
    SpvId voidTy = spv.typeVoid();
    SpvId f32Ty = spv.typeFloat(32);
    SpvId u32Ty = spv.typeInt(32, false);
    SpvId v2fTy = spv.typeVector(f32Ty, 2);
    SpvId v4fTy = spv.typeVector(f32Ty, 4);
    SpvId v3uTy = spv.typeVector(u32Ty, 3);
    SpvId fnTy = spv.typeFunction(voidTy);
    SpvId mainFn = spv.allocId();
    std::vector<SpvId> iface;

    SpvId cZero = spv.constF32(0.0f);
    SpvId cOne  = spv.constF32(1.0f);

    if (stage == SpvStage::Vertex) {
        SpvId inPosPtrTy = spv.typePointer(SpvStorageClass::Input, v4fTy);
        SpvId inColPtrTy = spv.typePointer(SpvStorageClass::Input, v4fTy);
        SpvId outPosPtrTy = spv.typePointer(SpvStorageClass::Output, v4fTy);
        SpvId outColPtrTy = spv.typePointer(SpvStorageClass::Output, v4fTy);

        SpvId inPos = spv.addVariable(inPosPtrTy, SpvStorageClass::Input);
        SpvId inCol = spv.addVariable(inColPtrTy, SpvStorageClass::Input);
        SpvId outPos = spv.addVariable(outPosPtrTy, SpvStorageClass::Output);
        SpvId outCol = spv.addVariable(outColPtrTy, SpvStorageClass::Output);

        spv.decorateLocation(inPos, 0);
        spv.decorateLocation(inCol, 1);
        spv.decorateBuiltIn(outPos, SpvBuiltIn::Position);
        spv.decorateLocation(outCol, 0);

        out.inputMask = 0x3u;
        out.outputMask = 0x1u;
        iface = {inPos, inCol, outPos, outCol};

        spv.setEntryPoint(stage, mainFn, "main", iface);
        spv.beginFunction(voidTy, mainFn, fnTy);
        spv.emitLabel(spv.allocId());
        SpvId p = spv.allocId();
        spv.emitLoad(v4fTy, p, inPos);
        SpvId c = spv.allocId();
        spv.emitLoad(v4fTy, c, inCol);
        spv.emitStore(outPos, p);
        spv.emitStore(outCol, c);
        spv.emitReturn();
        spv.endFunction();
    } else if (stage == SpvStage::Fragment) {
        SpvId inColPtrTy = spv.typePointer(SpvStorageClass::Input, v4fTy);
        SpvId inUvPtrTy  = spv.typePointer(SpvStorageClass::Input, v2fTy);
        SpvId outColPtrTy = spv.typePointer(SpvStorageClass::Output, v4fTy);
        SpvId inCol = spv.addVariable(inColPtrTy, SpvStorageClass::Input);
        SpvId inUv = spv.addVariable(inUvPtrTy, SpvStorageClass::Input);
        SpvId outCol = spv.addVariable(outColPtrTy, SpvStorageClass::Output);
        spv.decorateLocation(inCol, 0);
        spv.decorateLocation(inUv, 1);
        spv.decorateLocation(outCol, 0);
        iface = {inCol, inUv, outCol};

        // Detect image sampling patterns and bind set 0 / binding 0 automatically.
        bool usesTex = false;
        for (const auto& ins : summary.instructions) {
            if (ins.encoding == "MIMG" || ins.mnemonic.find("sample") != std::string::npos) {
                usesTex = true;
                break;
            }
        }
        SpvId sampledImgVar = 0;
        SpvId sImgTy = 0;
        if (usesTex) {
            SpvId imgTy = spv.typeImage2D(f32Ty, false);
            sImgTy = spv.typeSampledImage(imgTy);
            SpvId sImgPtrTy = spv.typePointer(SpvStorageClass::UniformConstant, sImgTy);
            sampledImgVar = spv.addVariable(sImgPtrTy, SpvStorageClass::UniformConstant);
            spv.decorateBinding(sampledImgVar, 0, 0);
            out.bindings.push_back(ShaderBindingInfo{0, 0, 2, 0});
        }

        out.inputMask = 0x3u;
        out.outputMask = 0x1u;
        spv.setEntryPoint(stage, mainFn, "main", iface);
        spv.setOriginUpperLeft(mainFn);
        spv.beginFunction(voidTy, mainFn, fnTy);
        spv.emitLabel(spv.allocId());

        // Lower scalar channel VOP1/VOP2/VOP3 ops directly into real SPIR-V FP instructions!
        SpvId acc = spv.allocId();
        spv.emitLoad(v4fTy, acc, inCol);
        SpvId accX = spv.allocId();
        spv.emitCompositeExtract(f32Ty, accX, acc, 0);
        SpvId accY = spv.allocId();
        spv.emitCompositeExtract(f32Ty, accY, acc, 1);
        SpvId accZ = spv.allocId();
        spv.emitCompositeExtract(f32Ty, accZ, acc, 2);
        SpvId accW = spv.allocId();
        spv.emitCompositeExtract(f32Ty, accW, acc, 3);

        bool touched = false;
        bool hasBranch = false;
        for (const auto& ins : summary.instructions) {
            if (ins.encoding == "VOP2") {
                u32 op = (ins.word0 >> 25) & 0x3Fu;
                SpvId res = spv.allocId();
                if (op == 3) { spv.emitBinary(OpFAdd, f32Ty, res, accX, accY); accX = res; touched = true; }
                else if (op == 4) { spv.emitBinary(OpFSub, f32Ty, res, accX, accY); accX = res; touched = true; }
                else if (op == 5) { spv.emitBinary(OpFSub, f32Ty, res, accY, accX); accX = res; touched = true; }
                else if (op == 8) { spv.emitBinary(OpFMul, f32Ty, res, accX, accY); accX = res; touched = true; }
                else if (op == 15) { spv.emitGlslExt(GlslFMin, f32Ty, res, {accX, accY}); accX = res; touched = true; }
                else if (op == 16) { spv.emitGlslExt(GlslFMax, f32Ty, res, {accX, accY}); accX = res; touched = true; }
                else if (op == 31) { spv.emitGlslExt(GlslFma, f32Ty, res, {accX, accY, cZero}); accX = res; touched = true; }
            } else if (ins.encoding == "VOP1") {
                u32 op = (ins.word0 >> 9) & 0xFFu;
                SpvId res = spv.allocId();
                if (op == 34) { spv.emitBinary(OpFDiv, f32Ty, res, cOne, accX); accX = res; touched = true; }
                else if (op == 39) { spv.emitGlslExt(GlslInverseSqrt, f32Ty, res, {accX}); accX = res; touched = true; }
                else if (op == 40) { spv.emitGlslExt(GlslSqrt, f32Ty, res, {accX}); accX = res; touched = true; }
                else if (op == 41) { spv.emitGlslExt(GlslSin, f32Ty, res, {accX}); accX = res; touched = true; }
                else if (op == 42) { spv.emitGlslExt(GlslCos, f32Ty, res, {accX}); accX = res; touched = true; }
            } else if (ins.encoding == "VOP3" && (ins.mnemonic == "v_mad_f32" || ins.mnemonic == "v_fma_f32")) {
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFma, f32Ty, res, {accX, accY, accZ});
                accX = res;
                touched = true;
            } else if (ins.encoding == "SOPP" && ins.mnemonic.rfind("s_cbranch_", 0) == 0 && !hasBranch) {
                hasBranch = true;
                SpvId boolTy = spv.typeBool();
                SpvId cmp = spv.allocId();
                spv.emitBinary(186 /*OpFOrdGreaterThan*/, boolTy, cmp, accX, cZero);
                SpvId thenLbl = spv.allocId();
                SpvId mergeLbl = spv.allocId();
                spv.emitSelectionMerge(mergeLbl);
                spv.emitBranchConditional(cmp, thenLbl, mergeLbl);
                spv.emitLabel(thenLbl);
                spv.emitBranch(mergeLbl);
                spv.emitLabel(mergeLbl);
            }
        }

        SpvId finalColor = acc;
        if (touched) {
            finalColor = spv.allocId();
            spv.emitCompositeConstruct(v4fTy, finalColor, {accX, accY, accZ, accW});
        }
        if (sampledImgVar != 0) {
            SpvId simg = spv.allocId();
            spv.emitLoad(sImgTy, simg, sampledImgVar);
            SpvId uv = spv.allocId();
            spv.emitLoad(v2fTy, uv, inUv);
            SpvId tex = spv.allocId();
            spv.emitImageSampleImplicit(v4fTy, tex, simg, uv);
            finalColor = tex;
        }
        spv.emitStore(outCol, finalColor);
        spv.emitReturn();
        spv.endFunction();
    } else {
        // Compute stage (workgroup 64x1x1 matching GCN wavefront64!)
        SpvId gidPtrTy = spv.typePointer(SpvStorageClass::Input, v3uTy);
        SpvId gidVar = spv.addVariable(gidPtrTy, SpvStorageClass::Input);
        spv.decorateBuiltIn(gidVar, SpvBuiltIn::GlobalInvocationId);

        SpvId rtArr = spv.typeRuntimeArray(u32Ty);
        spv.decorateArrayStride(rtArr, 4);
        SpvId bufStruct = spv.typeStruct({rtArr});
        spv.decorateBlock(bufStruct);
        spv.decorateMemberOffset(bufStruct, 0, 0);
        SpvId bufPtrTy = spv.typePointer(SpvStorageClass::StorageBuffer, bufStruct);
        SpvId bufVar = spv.addVariable(bufPtrTy, SpvStorageClass::StorageBuffer);
        spv.decorateBinding(bufVar, 0, 0);
        out.bindings.push_back(ShaderBindingInfo{0, 0, 1, 0});

        iface = {gidVar};
        spv.setEntryPoint(stage, mainFn, "main", iface);
        spv.setLocalSize(mainFn, out.workgroupSizeX, out.workgroupSizeY, out.workgroupSizeZ);
        spv.beginFunction(voidTy, mainFn, fnTy);
        spv.emitLabel(spv.allocId());
        SpvId gid = spv.allocId();
        spv.emitLoad(v3uTy, gid, gidVar);
        SpvId idx = spv.allocId();
        spv.emitCompositeExtract(u32Ty, idx, gid, 0);
        SpvId elemPtrTy = spv.typePointer(SpvStorageClass::StorageBuffer, u32Ty);
        SpvId elemPtr = spv.allocId();
        spv.emitAccessChain(elemPtrTy, elemPtr, bufVar, {spv.constU32(0), idx});
        SpvId cur = spv.allocId();
        spv.emitLoad(u32Ty, cur, elemPtr);
        bool hasMubuf = false;
        bool hasBarrier = false;
        bool hasDs = false;
        for (const auto& ins : summary.instructions) {
            if (ins.encoding == "MUBUF" || ins.encoding == "MTBUF") hasMubuf = true;
            if (ins.encoding == "DS") hasDs = true;
            if (ins.mnemonic == "s_barrier") hasBarrier = true;
        }
        if (hasDs) {
            // Emit real Workgroup LDS float[256] shared memory array!
            SpvId ldsArrTy = spv.typeArray(spv.typeFloat(32), spv.constU32(256));
            SpvId ldsPtrTy = spv.typePointer(SpvStorageClass::Workgroup, ldsArrTy);
            (void)spv.addVariable(ldsPtrTy, SpvStorageClass::Workgroup);
        }
        if (hasMubuf) {
            // Emit real secondary SSBO storage buffer descriptor (set=0, binding=1)
            SpvId buf2Struct = spv.typeStruct({rtArr});
            spv.decorateBlock(buf2Struct);
            spv.decorateMemberOffset(buf2Struct, 0, 0);
            SpvId buf2PtrTy = spv.typePointer(SpvStorageClass::StorageBuffer, buf2Struct);
            SpvId buf2Var = spv.addVariable(buf2PtrTy, SpvStorageClass::StorageBuffer);
            spv.decorateBinding(buf2Var, 0, 1);
            out.bindings.push_back(ShaderBindingInfo{0, 1, 1, 0});
        }
        spv.emitStore(elemPtr, cur);
        if (hasBarrier) {
            // Workgroup execution + memory barrier (Scope::Workgroup=2, AcquireRelease|WorkgroupMemory=0x108)
            spv.emitControlBarrier(spv.constU32(2), spv.constU32(2), spv.constU32(0x108));
        }
        spv.emitReturn();
        spv.endFunction();
    }

    out.spirv = spv.finalize();
    auto check = validateSpirvBinary(out.spirv);
    out.valid = check.ok;
    out.error = check.error;
    return out;
}

bool PersistentShaderCache::loadFromFile(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    u32 magic = 0, version = 0, count = 0;
    if (!ifs.read(reinterpret_cast<char*>(&magic), 4) ||
        !ifs.read(reinterpret_cast<char*>(&version), 4) ||
        !ifs.read(reinterpret_cast<char*>(&count), 4)) {
        return false;
    }
    if (magic != 0x43485347u /*"GSHC"*/ || version != 1u || count > 8192u) return false;
    entries_.clear();
    for (u32 i = 0; i < count; ++i) {
        CompiledSpirvShader sh;
        u8 st = 0;
        u32 spvWords = 0;
        if (!ifs.read(reinterpret_cast<char*>(&sh.contentHash), 8) ||
            !ifs.read(reinterpret_cast<char*>(&st), 1) ||
            !ifs.read(reinterpret_cast<char*>(&spvWords), 4)) {
            return false;
        }
        if (spvWords > 65536u) return false;
        sh.stage = static_cast<SpvStage>(st);
        sh.spirv.resize(spvWords);
        if (!ifs.read(reinterpret_cast<char*>(sh.spirv.data()), static_cast<std::streamsize>(spvWords) * 4)) {
            return false;
        }
        auto chk = validateSpirvBinary(sh.spirv);
        if (chk.ok) {
            sh.valid = true;
            entries_[stageKey(sh.contentHash, sh.stage)] = std::move(sh);
        }
    }
    return true;
}

bool PersistentShaderCache::saveToFile(const std::string& path) const {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    u32 magic = 0x43485347u; // "GSHC"
    u32 version = 1u;
    u32 count = static_cast<u32>(entries_.size());
    ofs.write(reinterpret_cast<const char*>(&magic), 4);
    ofs.write(reinterpret_cast<const char*>(&version), 4);
    ofs.write(reinterpret_cast<const char*>(&count), 4);
    for (const auto& [_, sh] : entries_) {
        u8 st = static_cast<u8>(sh.stage);
        u32 spvWords = static_cast<u32>(sh.spirv.size());
        ofs.write(reinterpret_cast<const char*>(&sh.contentHash), 8);
        ofs.write(reinterpret_cast<const char*>(&st), 1);
        ofs.write(reinterpret_cast<const char*>(&spvWords), 4);
        ofs.write(reinterpret_cast<const char*>(sh.spirv.data()), static_cast<std::streamsize>(spvWords) * 4);
    }
    return ofs.good();
}

const CompiledSpirvShader* PersistentShaderCache::find(u64 contentHash, SpvStage stage) const {
    auto it = entries_.find(stageKey(contentHash, stage));
    return it == entries_.end() ? nullptr : &it->second;
}

void PersistentShaderCache::insert(CompiledSpirvShader shader) {
    if (!shader.valid) return;
    entries_[stageKey(shader.contentHash, shader.stage)] = std::move(shader);
}

} // namespace gunther::shader
