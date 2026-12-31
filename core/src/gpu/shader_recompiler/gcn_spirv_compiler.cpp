#include "gunther/gpu/shader_recompiler/gcn_spirv_compiler.h"
#include "gunther/common/crc32c.h"
#include "gunther/gpu/gcn_decoder.h"

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>

namespace gunther::shader {

namespace {
// SPIR-V 1.3 ALU & comparison opcodes (verified against Khronos spirv.h)
constexpr u16 OpConvertUToF          = 112;
constexpr u16 OpBitcast              = 124;
constexpr u16 OpIAdd                 = 128;
constexpr u16 OpFAdd                 = 129;
constexpr u16 OpISub                 = 130;
constexpr u16 OpFSub                 = 131;
constexpr u16 OpFMul                 = 133;
constexpr u16 OpFDiv                 = 136;
constexpr u16 OpSelect               = 169;
constexpr u16 OpFOrdEqual            = 180;
constexpr u16 OpFOrdNotEqual         = 182;
constexpr u16 OpFOrdLessThan         = 184;
constexpr u16 OpFOrdGreaterThan      = 186;
constexpr u16 OpFOrdLessThanEqual    = 188;
constexpr u16 OpFOrdGreaterThanEqual = 190;
constexpr u16 OpBitwiseOr            = 197;
constexpr u16 OpBitwiseXor           = 198;
constexpr u16 OpBitwiseAnd           = 199;

// GLSL.std.450 ext opcodes (verified against Khronos GLSL.std.450.h)
constexpr u32 GlslTrunc       = 3;
constexpr u32 GlslFloor       = 8;
constexpr u32 GlslCeil        = 9;
constexpr u32 GlslFract       = 10;
constexpr u32 GlslSin         = 13;
constexpr u32 GlslCos         = 14;
constexpr u32 GlslExp2        = 29;
constexpr u32 GlslLog2        = 30;
constexpr u32 GlslSqrt        = 31;
constexpr u32 GlslInverseSqrt = 32;
constexpr u32 GlslFMin        = 37;
constexpr u32 GlslFMax        = 40;
constexpr u32 GlslFma         = 50;

constexpr std::size_t kRegFileSize = 16;

u64 stageKey(u64 hash, SpvStage stage) {
    return hash ^ (static_cast<u64>(stage) * 0x9E3779B97F4A7C15ULL);
}

SpvId resolveSrcF32(u32 src, u32 literalWord,
                    const std::array<SpvId, kRegFileSize>& vgpr,
                    const std::array<SpvId, kRegFileSize>& sgpr,
                    SpirvEmitter& spv) {
    if (src >= 256u && src < 512u) return vgpr[(src - 256u) & 15u];
    if (src < 104u) return sgpr[src & 15u];
    if (src >= 128u && src <= 192u) return spv.constF32(static_cast<f32>(src - 128u));
    if (src >= 193u && src <= 208u) return spv.constF32(-static_cast<f32>(src - 192u));
    switch (src) {
        case 240u: return spv.constF32(0.5f);
        case 241u: return spv.constF32(-0.5f);
        case 242u: return spv.constF32(1.0f);
        case 243u: return spv.constF32(-1.0f);
        case 244u: return spv.constF32(2.0f);
        case 245u: return spv.constF32(-2.0f);
        case 246u: return spv.constF32(4.0f);
        case 247u: return spv.constF32(-4.0f);
        case 248u: return spv.constF32(0.15915494f); // 1 / (2*pi)
        case 255u: {
            f32 lit = 0.0f;
            std::memcpy(&lit, &literalWord, 4);
            if (!std::isfinite(lit)) lit = 0.0f;
            return spv.constF32(lit);
        }
        default: return spv.constF32(0.0f);
    }
}

SpvId emitBitwiseF32(SpirvEmitter& spv, u16 op, SpvId f32Ty, SpvId u32Ty, SpvId a, SpvId b) {
    SpvId au = spv.allocId();
    spv.emitBitcast(u32Ty, au, a);
    SpvId bu = spv.allocId();
    spv.emitBitcast(u32Ty, bu, b);
    SpvId ru = spv.allocId();
    spv.emitBinary(op, u32Ty, ru, au, bu);
    SpvId rf = spv.allocId();
    spv.emitBitcast(f32Ty, rf, ru);
    return rf;
}

struct LoweredExports {
    bool hasPosExp = false;
    u32 posVsrc = 0;
    bool hasParam0Exp = false;
    u32 param0Vsrc = 4;
    bool hasMrt0Exp = false;
    u32 mrt0Vsrc = 0;
};

LoweredExports lowerGcnInstructions(const GcnShaderSummary& summary,
                                    SpirvEmitter& spv,
                                    std::array<SpvId, kRegFileSize>& vgpr,
                                    std::array<SpvId, kRegFileSize>& sgpr,
                                    SpvId& vcc,
                                    bool allowImplicitTexSample,
                                    SpvId sampledImgVar,
                                    SpvId sImgTy,
                                    SpvId uvCoord) {
    SpvId f32Ty = spv.typeFloat(32);
    SpvId u32Ty = spv.typeInt(32, false);
    SpvId boolTy = spv.typeBool();
    SpvId v4fTy = spv.typeVector(f32Ty, 4);
    SpvId cZero = spv.constF32(0.0f);
    SpvId cOne  = spv.constF32(1.0f);

    LoweredExports exp{};
    bool hasBranch = false;

    for (const auto& ins : summary.instructions) {
        if (ins.encoding == "SOP1") {
            u32 op = (ins.word0 >> 8) & 0xFFu;
            u32 sdst = (ins.word0 >> 16) & 15u;
            u32 ssrc0 = ins.word0 & 0xFFu;
            if (op == 3u /*s_mov_b32*/) {
                sgpr[sdst] = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv);
            }
        } else if (ins.encoding == "SOP2") {
            u32 op = (ins.word0 >> 23) & 0x7Fu;
            u32 sdst = (ins.word0 >> 16) & 15u;
            SpvId a = resolveSrcF32(ins.word0 & 0xFFu, ins.word1, vgpr, sgpr, spv);
            SpvId b = resolveSrcF32((ins.word0 >> 8) & 0xFFu, ins.word1, vgpr, sgpr, spv);
            if (op == 0u || op == 2u) sgpr[sdst] = emitBitwiseF32(spv, OpIAdd, f32Ty, u32Ty, a, b);
            else if (op == 1u || op == 3u) sgpr[sdst] = emitBitwiseF32(spv, OpISub, f32Ty, u32Ty, a, b);
            else if (op == 14u) sgpr[sdst] = emitBitwiseF32(spv, OpBitwiseAnd, f32Ty, u32Ty, a, b);
            else if (op == 16u) sgpr[sdst] = emitBitwiseF32(spv, OpBitwiseOr, f32Ty, u32Ty, a, b);
            else if (op == 18u) sgpr[sdst] = emitBitwiseF32(spv, OpBitwiseXor, f32Ty, u32Ty, a, b);
        } else if (ins.encoding == "VOP2") {
            u32 op = (ins.word0 >> 25) & 0x3Fu;
            u32 vdst = (ins.word0 >> 17) & 15u;
            u32 vsrc1 = (ins.word0 >> 9) & 15u;
            u32 src0 = ins.word0 & 0x1FFu;
            SpvId a = resolveSrcF32(src0, ins.word1, vgpr, sgpr, spv);
            SpvId b = vgpr[vsrc1];
            SpvId res = spv.allocId();
            switch (op) {
                case 0:  spv.emitSelect(f32Ty, res, vcc, b, a); vgpr[vdst] = res; break; // v_cndmask_b32
                case 3:  spv.emitBinary(OpFAdd, f32Ty, res, a, b); vgpr[vdst] = res; break;
                case 4:  spv.emitBinary(OpFSub, f32Ty, res, a, b); vgpr[vdst] = res; break;
                case 5:  spv.emitBinary(OpFSub, f32Ty, res, b, a); vgpr[vdst] = res; break;
                case 8:  spv.emitBinary(OpFMul, f32Ty, res, a, b); vgpr[vdst] = res; break;
                case 15: spv.emitGlslExt(GlslFMin, f32Ty, res, {a, b}); vgpr[vdst] = res; break;
                case 16: spv.emitGlslExt(GlslFMax, f32Ty, res, {a, b}); vgpr[vdst] = res; break;
                case 27: vgpr[vdst] = emitBitwiseF32(spv, OpBitwiseAnd, f32Ty, u32Ty, a, b); break;
                case 28: vgpr[vdst] = emitBitwiseF32(spv, OpBitwiseOr, f32Ty, u32Ty, a, b); break;
                case 29: vgpr[vdst] = emitBitwiseF32(spv, OpBitwiseXor, f32Ty, u32Ty, a, b); break;
                case 31: spv.emitGlslExt(GlslFma, f32Ty, res, {a, b, vgpr[vdst]}); vgpr[vdst] = res; break;
                case 37: vgpr[vdst] = emitBitwiseF32(spv, OpIAdd, f32Ty, u32Ty, a, b); break;
                case 38: vgpr[vdst] = emitBitwiseF32(spv, OpISub, f32Ty, u32Ty, a, b); break;
                case 39: vgpr[vdst] = emitBitwiseF32(spv, OpISub, f32Ty, u32Ty, b, a); break;
                default: break;
            }
        } else if (ins.encoding == "VOP1") {
            u32 op = (ins.word0 >> 9) & 0xFFu;
            u32 vdst = (ins.word0 >> 17) & 15u;
            u32 src0 = ins.word0 & 0x1FFu;
            SpvId a = resolveSrcF32(src0, ins.word1, vgpr, sgpr, spv);
            if (op == 1u) {
                vgpr[vdst] = a;
            } else {
                SpvId res = spv.allocId();
                switch (op) {
                    case 32: spv.emitGlslExt(GlslFract, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 33: spv.emitGlslExt(GlslTrunc, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 34: spv.emitBinary(OpFDiv, f32Ty, res, cOne, a); vgpr[vdst] = res; break;
                    case 36: spv.emitGlslExt(GlslFloor, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 37: spv.emitGlslExt(GlslExp2, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 38: spv.emitGlslExt(GlslLog2, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 39:
                    case 47: spv.emitGlslExt(GlslInverseSqrt, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 40:
                    case 51: spv.emitGlslExt(GlslSqrt, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 41:
                    case 53: spv.emitGlslExt(GlslSin, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 42:
                    case 54: spv.emitGlslExt(GlslCos, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    case 43: spv.emitGlslExt(GlslCeil, f32Ty, res, {a}); vgpr[vdst] = res; break;
                    default: break;
                }
            }
        } else if (ins.encoding == "VOPC") {
            u32 op = (ins.word0 >> 17) & 0xFFu;
            u32 vsrc1 = (ins.word0 >> 9) & 15u;
            SpvId a = resolveSrcF32(ins.word0 & 0x1FFu, ins.word1, vgpr, sgpr, spv);
            SpvId b = vgpr[vsrc1];
            u16 cmpOp = 0;
            // GCN V_CMP_*_F32 low 3 bits encode LT(1), EQ(2), LE(3), GT(4), LG(5), GE(6)
            switch (op & 0x7u) {
                case 1: cmpOp = OpFOrdLessThan; break;
                case 2: cmpOp = OpFOrdEqual; break;
                case 3: cmpOp = OpFOrdLessThanEqual; break;
                case 4: cmpOp = OpFOrdGreaterThan; break;
                case 5: cmpOp = OpFOrdNotEqual; break;
                case 6: cmpOp = OpFOrdGreaterThanEqual; break;
                default: break;
            }
            if (cmpOp != 0) {
                SpvId cmp = spv.allocId();
                spv.emitBinary(cmpOp, boolTy, cmp, a, b);
                vcc = cmp;
            }
        } else if (ins.encoding == "VOP3") {
            u32 vdst = ins.word0 & 15u;
            SpvId a = resolveSrcF32(ins.word1 & 0x1FFu, 0, vgpr, sgpr, spv);
            SpvId b = resolveSrcF32((ins.word1 >> 9) & 0x1FFu, 0, vgpr, sgpr, spv);
            SpvId c = resolveSrcF32((ins.word1 >> 18) & 0x1FFu, 0, vgpr, sgpr, spv);
            if (ins.mnemonic == "v_mad_f32" || ins.mnemonic == "v_fma_f32") {
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFma, f32Ty, res, {a, b, c});
                vgpr[vdst] = res;
            } else if (ins.mnemonic == "v_min3_f32") {
                SpvId t = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, t, {a, b});
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, res, {t, c});
                vgpr[vdst] = res;
            } else if (ins.mnemonic == "v_max3_f32") {
                SpvId t = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, t, {a, b});
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, res, {t, c});
                vgpr[vdst] = res;
            } else if (ins.mnemonic == "v_med3_f32") {
                SpvId lo1 = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, lo1, {a, b});
                SpvId hi1 = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, hi1, {a, b});
                SpvId hi2 = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, hi2, {hi1, c});
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, res, {lo1, hi2});
                vgpr[vdst] = res;
            }
        } else if (ins.encoding == "MIMG" && ins.mnemonic.rfind("image_sample", 0) == 0 &&
                   allowImplicitTexSample && sampledImgVar != 0 && uvCoord != 0) {
            u32 vdata = (ins.word1 >> 8) & 15u;
            SpvId simg = spv.allocId();
            spv.emitLoad(sImgTy, simg, sampledImgVar);
            SpvId tex = spv.allocId();
            spv.emitImageSampleImplicit(v4fTy, tex, simg, uvCoord);
            for (u32 k = 0; k < 4u && (vdata + k) < kRegFileSize; ++k) {
                SpvId ch = spv.allocId();
                spv.emitCompositeExtract(f32Ty, ch, tex, k);
                vgpr[vdata + k] = ch;
            }
        } else if (ins.encoding == "EXP") {
            u32 target = (ins.word0 >> 4) & 0x3Fu;
            u32 vsrc0 = ins.word1 & 15u;
            if (target == 0u) {
                exp.hasMrt0Exp = true;
                exp.mrt0Vsrc = vsrc0;
            } else if (target == 12u) {
                exp.hasPosExp = true;
                exp.posVsrc = vsrc0;
            } else if (target == 32u) {
                exp.hasParam0Exp = true;
                exp.param0Vsrc = vsrc0;
            }
        } else if (ins.encoding == "SOPP" && ins.mnemonic.rfind("s_cbranch_", 0) == 0 && !hasBranch) {
            hasBranch = true;
            SpvId cmp = spv.allocId();
            spv.emitBinary(OpFOrdGreaterThan, boolTy, cmp, vgpr[0], cZero);
            SpvId thenLbl = spv.allocId();
            SpvId mergeLbl = spv.allocId();
            spv.emitSelectionMerge(mergeLbl);
            spv.emitBranchConditional(cmp, thenLbl, mergeLbl);
            spv.emitLabel(thenLbl);
            spv.emitBranch(mergeLbl);
            spv.emitLabel(mergeLbl);
        }
    }
    return exp;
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
    spv.setName(mainFn, "main");
    std::vector<SpvId> iface;

    SpvId cZero = spv.constF32(0.0f);
    SpvId cHalf = spv.constF32(0.5f);
    std::array<SpvId, kRegFileSize> vgpr{};
    std::array<SpvId, kRegFileSize> sgpr{};
    vgpr.fill(cZero);
    sgpr.fill(cZero);

    if (stage == SpvStage::Vertex) {
        SpvId inPosPtrTy = spv.typePointer(SpvStorageClass::Input, v4fTy);
        SpvId outPosPtrTy = spv.typePointer(SpvStorageClass::Output, v4fTy);
        SpvId outUvPtrTy = spv.typePointer(SpvStorageClass::Output, v2fTy);

        SpvId inPos = spv.addVariable(inPosPtrTy, SpvStorageClass::Input);
        SpvId inCol = spv.addVariable(inPosPtrTy, SpvStorageClass::Input);
        SpvId outPos = spv.addVariable(outPosPtrTy, SpvStorageClass::Output);
        SpvId outCol = spv.addVariable(outPosPtrTy, SpvStorageClass::Output);
        SpvId outUv = spv.addVariable(outUvPtrTy, SpvStorageClass::Output);

        spv.decorateLocation(inPos, 0);
        spv.decorateLocation(inCol, 1);
        spv.decorateBuiltIn(outPos, SpvBuiltIn::Position);
        spv.decorateLocation(outCol, 0);
        spv.decorateLocation(outUv, 1);

        out.inputMask = 0x3u;
        out.outputMask = 0x3u;
        iface = {inPos, inCol, outPos, outCol, outUv};

        spv.setEntryPoint(stage, mainFn, "main", iface);
        spv.beginFunction(voidTy, mainFn, fnTy);
        spv.emitLabel(spv.allocId());
        SpvId p = spv.allocId();
        spv.emitLoad(v4fTy, p, inPos);
        SpvId c = spv.allocId();
        spv.emitLoad(v4fTy, c, inCol);

        for (u32 k = 0; k < 4u; ++k) {
            SpvId pk = spv.allocId();
            spv.emitCompositeExtract(f32Ty, pk, p, k);
            vgpr[k] = pk;
            SpvId ck = spv.allocId();
            spv.emitCompositeExtract(f32Ty, ck, c, k);
            vgpr[4u + k] = ck;
        }
        SpvId vcc = spv.constBool(true);
        LoweredExports exp = lowerGcnInstructions(summary, spv, vgpr, sgpr, vcc, false, 0, 0, 0);

        SpvId finalPos = p;
        if (exp.hasPosExp && exp.posVsrc + 3u < kRegFileSize) {
            finalPos = spv.allocId();
            spv.emitCompositeConstruct(v4fTy, finalPos,
                {vgpr[exp.posVsrc], vgpr[exp.posVsrc + 1], vgpr[exp.posVsrc + 2], vgpr[exp.posVsrc + 3]});
        }
        SpvId finalCol = c;
        if (exp.hasParam0Exp && exp.param0Vsrc + 3u < kRegFileSize) {
            finalCol = spv.allocId();
            spv.emitCompositeConstruct(v4fTy, finalCol,
                {vgpr[exp.param0Vsrc], vgpr[exp.param0Vsrc + 1], vgpr[exp.param0Vsrc + 2], vgpr[exp.param0Vsrc + 3]});
        }
        // Derive deterministic UV from clip-space XY so Fragment Location 1 always matches.
        SpvId ux = spv.allocId();
        spv.emitGlslExt(GlslFma, f32Ty, ux, {vgpr[0], cHalf, cHalf});
        SpvId uy = spv.allocId();
        spv.emitGlslExt(GlslFma, f32Ty, uy, {vgpr[1], cHalf, cHalf});
        SpvId finalUv = spv.allocId();
        spv.emitCompositeConstruct(v2fTy, finalUv, {ux, uy});

        spv.emitStore(outPos, finalPos);
        spv.emitStore(outCol, finalCol);
        spv.emitStore(outUv, finalUv);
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

        bool usesTex = false;
        for (const auto& ins : summary.instructions) {
            if (ins.encoding == "MIMG" && ins.mnemonic.rfind("image_sample", 0) == 0) {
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

        SpvId acc = spv.allocId();
        spv.emitLoad(v4fTy, acc, inCol);
        SpvId uv = spv.allocId();
        spv.emitLoad(v2fTy, uv, inUv);
        for (u32 k = 0; k < 4u; ++k) {
            SpvId ch = spv.allocId();
            spv.emitCompositeExtract(f32Ty, ch, acc, k);
            vgpr[k] = ch;
        }
        SpvId uvX = spv.allocId();
        spv.emitCompositeExtract(f32Ty, uvX, uv, 0);
        SpvId uvY = spv.allocId();
        spv.emitCompositeExtract(f32Ty, uvY, uv, 1);
        vgpr[4] = uvX;
        vgpr[5] = uvY;

        SpvId vcc = spv.constBool(true);
        LoweredExports exp = lowerGcnInstructions(
            summary, spv, vgpr, sgpr, vcc, usesTex, sampledImgVar, sImgTy, uv);

        u32 base = (exp.hasMrt0Exp && exp.mrt0Vsrc + 3u < kRegFileSize) ? exp.mrt0Vsrc : 0u;
        SpvId finalColor = spv.allocId();
        spv.emitCompositeConstruct(v4fTy, finalColor,
            {vgpr[base], vgpr[base + 1], vgpr[base + 2], vgpr[base + 3]});
        spv.emitStore(outCol, finalColor);
        spv.emitReturn();
        spv.endFunction();
    } else {
        // Compute stage (workgroup 64x1x1 matching GCN wavefront64)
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

        bool hasMubuf = false;
        bool hasBarrier = false;
        bool hasDs = false;
        for (const auto& ins : summary.instructions) {
            if (ins.encoding == "MUBUF" || ins.encoding == "MTBUF") hasMubuf = true;
            if (ins.encoding == "DS") hasDs = true;
            if (ins.mnemonic == "s_barrier") hasBarrier = true;
        }

        SpvId ldsVar = 0;
        if (hasDs) {
            SpvId ldsArrTy = spv.typeArray(f32Ty, spv.constU32(256));
            SpvId ldsPtrTy = spv.typePointer(SpvStorageClass::Workgroup, ldsArrTy);
            ldsVar = spv.addVariable(ldsPtrTy, SpvStorageClass::Workgroup);
        }

        SpvId buf2Var = 0;
        if (hasMubuf) {
            SpvId buf2Struct = spv.typeStruct({rtArr});
            spv.decorateBlock(buf2Struct);
            spv.decorateMemberOffset(buf2Struct, 0, 0);
            SpvId buf2PtrTy = spv.typePointer(SpvStorageClass::StorageBuffer, buf2Struct);
            buf2Var = spv.addVariable(buf2PtrTy, SpvStorageClass::StorageBuffer);
            spv.decorateBinding(buf2Var, 0, 1);
            out.bindings.push_back(ShaderBindingInfo{0, 1, 1, 0});
        }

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
        SpvId curF = spv.allocId();
        spv.emitBitcast(f32Ty, curF, cur);
        vgpr[0] = curF;

        SpvId gidF = spv.allocId();
        spv.emitUnary(OpConvertUToF, f32Ty, gidF, idx);
        vgpr[2] = gidF;

        if (buf2Var != 0) {
            SpvId ptr2 = spv.allocId();
            spv.emitAccessChain(elemPtrTy, ptr2, buf2Var, {spv.constU32(0), idx});
            SpvId v2u = spv.allocId();
            spv.emitLoad(u32Ty, v2u, ptr2);
            SpvId v2f = spv.allocId();
            spv.emitBitcast(f32Ty, v2f, v2u);
            vgpr[1] = v2f;
        }

        SpvId vcc = spv.constBool(true);
        (void)lowerGcnInstructions(summary, spv, vgpr, sgpr, vcc, false, 0, 0, 0);

        SpvId ldsElemPtr = 0;
        if (ldsVar != 0) {
            SpvId ldsIdx = spv.allocId();
            spv.emitBinary(OpBitwiseAnd, u32Ty, ldsIdx, idx, spv.constU32(63));
            SpvId ldsElemPtrTy = spv.typePointer(SpvStorageClass::Workgroup, f32Ty);
            ldsElemPtr = spv.allocId();
            spv.emitAccessChain(ldsElemPtrTy, ldsElemPtr, ldsVar, {ldsIdx});
            spv.emitStore(ldsElemPtr, vgpr[0]);
        }

        if (hasBarrier) {
            // Scope::Workgroup=2, AcquireRelease(0x8) | WorkgroupMemory(0x100) = 0x108
            spv.emitControlBarrier(spv.constU32(2), spv.constU32(2), spv.constU32(0x108));
        }

        SpvId outValF = vgpr[0];
        if (ldsElemPtr != 0) {
            outValF = spv.allocId();
            spv.emitLoad(f32Ty, outValF, ldsElemPtr);
        }
        SpvId outValU = spv.allocId();
        spv.emitBitcast(u32Ty, outValU, outValF);
        spv.emitStore(elemPtr, outValU);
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
    if (magic != 0x43485347u /*"GSHC"*/ || version != 2u || count > 8192u) return false;
    std::unordered_map<u64, CompiledSpirvShader> loaded;
    for (u32 i = 0; i < count; ++i) {
        CompiledSpirvShader sh;
        u8 st = 0;
        u32 spvWords = 0;
        u32 bindCount = 0;
        if (!ifs.read(reinterpret_cast<char*>(&sh.contentHash), 8) ||
            !ifs.read(reinterpret_cast<char*>(&st), 1) ||
            !ifs.read(reinterpret_cast<char*>(&sh.workgroupSizeX), 4) ||
            !ifs.read(reinterpret_cast<char*>(&sh.workgroupSizeY), 4) ||
            !ifs.read(reinterpret_cast<char*>(&sh.workgroupSizeZ), 4) ||
            !ifs.read(reinterpret_cast<char*>(&sh.inputMask), 4) ||
            !ifs.read(reinterpret_cast<char*>(&sh.outputMask), 4) ||
            !ifs.read(reinterpret_cast<char*>(&sh.sourceInstructions), 4) ||
            !ifs.read(reinterpret_cast<char*>(&bindCount), 4) ||
            !ifs.read(reinterpret_cast<char*>(&spvWords), 4)) {
            return false;
        }
        if (st != static_cast<u8>(SpvStage::Vertex) &&
            st != static_cast<u8>(SpvStage::Fragment) &&
            st != static_cast<u8>(SpvStage::GLCompute)) {
            return false;
        }
        if (spvWords > 65536u || bindCount > 64u) return false;
        sh.bindings.resize(bindCount);
        for (u32 b = 0; b < bindCount; ++b) {
            auto& bi = sh.bindings[b];
            if (!ifs.read(reinterpret_cast<char*>(&bi.set), 4) ||
                !ifs.read(reinterpret_cast<char*>(&bi.binding), 4) ||
                !ifs.read(reinterpret_cast<char*>(&bi.kind), 1) ||
                !ifs.read(reinterpret_cast<char*>(&bi.sgprOffset), 4) ||
                bi.kind > 3u) {
                return false;
            }
        }
        sh.stage = static_cast<SpvStage>(st);
        sh.spirv.resize(spvWords);
        if (!ifs.read(reinterpret_cast<char*>(sh.spirv.data()), static_cast<std::streamsize>(spvWords) * 4)) {
            return false;
        }
        auto chk = validateSpirvBinary(sh.spirv);
        if (chk.ok) {
            sh.valid = true;
            loaded[stageKey(sh.contentHash, sh.stage)] = std::move(sh);
        }
    }
    entries_ = std::move(loaded);
    return true;
}

bool PersistentShaderCache::saveToFile(const std::string& path) const {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    u32 magic = 0x43485347u; // "GSHC"
    u32 version = 2u;
    u32 count = static_cast<u32>(entries_.size());
    ofs.write(reinterpret_cast<const char*>(&magic), 4);
    ofs.write(reinterpret_cast<const char*>(&version), 4);
    ofs.write(reinterpret_cast<const char*>(&count), 4);
    for (const auto& [_, sh] : entries_) {
        u8 st = static_cast<u8>(sh.stage);
        u32 bindCount = static_cast<u32>(sh.bindings.size());
        u32 spvWords = static_cast<u32>(sh.spirv.size());
        ofs.write(reinterpret_cast<const char*>(&sh.contentHash), 8);
        ofs.write(reinterpret_cast<const char*>(&st), 1);
        ofs.write(reinterpret_cast<const char*>(&sh.workgroupSizeX), 4);
        ofs.write(reinterpret_cast<const char*>(&sh.workgroupSizeY), 4);
        ofs.write(reinterpret_cast<const char*>(&sh.workgroupSizeZ), 4);
        ofs.write(reinterpret_cast<const char*>(&sh.inputMask), 4);
        ofs.write(reinterpret_cast<const char*>(&sh.outputMask), 4);
        ofs.write(reinterpret_cast<const char*>(&sh.sourceInstructions), 4);
        ofs.write(reinterpret_cast<const char*>(&bindCount), 4);
        ofs.write(reinterpret_cast<const char*>(&spvWords), 4);
        for (const auto& bi : sh.bindings) {
            ofs.write(reinterpret_cast<const char*>(&bi.set), 4);
            ofs.write(reinterpret_cast<const char*>(&bi.binding), 4);
            ofs.write(reinterpret_cast<const char*>(&bi.kind), 1);
            ofs.write(reinterpret_cast<const char*>(&bi.sgprOffset), 4);
        }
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
