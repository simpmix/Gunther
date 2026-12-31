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
constexpr u16 OpIAdd                 = 128;
constexpr u16 OpFAdd                 = 129;
constexpr u16 OpISub                 = 130;
constexpr u16 OpFSub                 = 131;
constexpr u16 OpFMul                 = 133;
constexpr u16 OpFDiv                 = 136;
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

struct LoweredContext {
    std::unordered_map<SpvId, f32> constF32;
    std::unordered_map<SpvId, SpvId> bitcastToU32;
    std::unordered_map<SpvId, SpvId> bitcastToF32;
    bool fold = true;
    bool relaxed = false;

    SpvId makeConstF32(SpirvEmitter& spv, f32 v) {
        if (!std::isfinite(v)) v = 0.0f;
        SpvId id = spv.constF32(v);
        if (fold) constF32[id] = v;
        return id;
    }

    bool getConst(SpvId id, f32& out) const {
        if (!fold) return false;
        auto it = constF32.find(id);
        if (it == constF32.end()) return false;
        out = it->second;
        return true;
    }

    void markRelaxed(SpirvEmitter& spv, SpvId id) const {
        if (relaxed && id != 0) spv.decorateRelaxedPrecision(id);
    }

    SpvId bitcastF2U(SpirvEmitter& spv, SpvId u32Ty, SpvId f) {
        if (fold) {
            auto it = bitcastToU32.find(f);
            if (it != bitcastToU32.end()) return it->second;
        }
        SpvId u = spv.allocId();
        spv.emitBitcast(u32Ty, u, f);
        if (fold) bitcastToU32[f] = u;
        return u;
    }

    SpvId bitcastU2F(SpirvEmitter& spv, SpvId f32Ty, SpvId u) {
        if (fold) {
            auto it = bitcastToF32.find(u);
            if (it != bitcastToF32.end()) return it->second;
        }
        SpvId f = spv.allocId();
        spv.emitBitcast(f32Ty, f, u);
        if (fold) bitcastToF32[u] = f;
        return f;
    }
};

SpvId resolveSrcF32(u32 src, u32 literalWord,
                    const std::array<SpvId, kRegFileSize>& vgpr,
                    const std::array<SpvId, kRegFileSize>& sgpr,
                    SpirvEmitter& spv,
                    LoweredContext& lctx) {
    if (src >= 256u && src < 512u) return vgpr[(src - 256u) & 15u];
    if (src < 104u) return sgpr[src & 15u];
    if (src >= 128u && src <= 192u) return lctx.makeConstF32(spv, static_cast<f32>(src - 128u));
    if (src >= 193u && src <= 208u) return lctx.makeConstF32(spv, -static_cast<f32>(src - 192u));
    switch (src) {
        case 240u: return lctx.makeConstF32(spv, 0.5f);
        case 241u: return lctx.makeConstF32(spv, -0.5f);
        case 242u: return lctx.makeConstF32(spv, 1.0f);
        case 243u: return lctx.makeConstF32(spv, -1.0f);
        case 244u: return lctx.makeConstF32(spv, 2.0f);
        case 245u: return lctx.makeConstF32(spv, -2.0f);
        case 246u: return lctx.makeConstF32(spv, 4.0f);
        case 247u: return lctx.makeConstF32(spv, -4.0f);
        case 248u: return lctx.makeConstF32(spv, 0.15915494f); // 1 / (2*pi)
        case 255u: {
            f32 lit = 0.0f;
            std::memcpy(&lit, &literalWord, 4);
            return lctx.makeConstF32(spv, lit);
        }
        default: return lctx.makeConstF32(spv, 0.0f);
    }
}

SpvId emitBitwiseF32(SpirvEmitter& spv, LoweredContext& lctx, u16 op, SpvId f32Ty, SpvId u32Ty, SpvId a, SpvId b) {
    if (lctx.fold) {
        f32 fa = 0.0f, fb = 0.0f;
        bool ca = lctx.getConst(a, fa), cb = lctx.getConst(b, fb);
        u32 ua = 0, ub = 0;
        std::memcpy(&ua, &fa, 4);
        std::memcpy(&ub, &fb, 4);
        if (op == OpBitwiseAnd) {
            if ((ca && ua == 0u) || (cb && ub == 0u)) return lctx.makeConstF32(spv, 0.0f);
            if (a == b) return a;
        } else if (op == OpBitwiseOr) {
            if (ca && ua == 0u) return b;
            if (cb && ub == 0u) return a;
            if (a == b) return a;
        } else if (op == OpBitwiseXor) {
            if (a == b) return lctx.makeConstF32(spv, 0.0f);
            if (ca && ua == 0u) return b;
            if (cb && ub == 0u) return a;
        } else if (op == OpIAdd) {
            if (ca && ua == 0u) return b;
            if (cb && ub == 0u) return a;
        } else if (op == OpISub) {
            if (a == b) return lctx.makeConstF32(spv, 0.0f);
            if (cb && ub == 0u) return a;
        }
        if (ca && cb) {
            u32 r = 0;
            bool ok = true;
            switch (op) {
                case OpBitwiseAnd: r = ua & ub; break;
                case OpBitwiseOr:  r = ua | ub; break;
                case OpBitwiseXor: r = ua ^ ub; break;
                case OpIAdd:       r = ua + ub; break;
                case OpISub:       r = ua - ub; break;
                default: ok = false; break;
            }
            if (ok) {
                f32 rf = 0.0f;
                std::memcpy(&rf, &r, 4);
                return lctx.makeConstF32(spv, rf);
            }
        }
    }
    SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
    SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
    SpvId ru = spv.allocId();
    spv.emitBinary(op, u32Ty, ru, au, bu);
    return lctx.bitcastU2F(spv, f32Ty, ru);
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
                                    LoweredContext& lctx,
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
    SpvId cZero = lctx.makeConstF32(spv, 0.0f);
    SpvId cOne  = lctx.makeConstF32(spv, 1.0f);

    LoweredExports exp{};
    bool hasBranch = false;

    for (const auto& ins : summary.instructions) {
        if (ins.encoding == "SOP1") {
            u32 op = (ins.word0 >> 8) & 0xFFu;
            u32 sdst = (ins.word0 >> 16) & 15u;
            u32 ssrc0 = ins.word0 & 0xFFu;
            if (op == 3u /*s_mov_b32*/) {
                sgpr[sdst] = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv, lctx);
            }
        } else if (ins.encoding == "SOP2") {
            u32 op = (ins.word0 >> 23) & 0x7Fu;
            u32 sdst = (ins.word0 >> 16) & 15u;
            SpvId a = resolveSrcF32(ins.word0 & 0xFFu, ins.word1, vgpr, sgpr, spv, lctx);
            SpvId b = resolveSrcF32((ins.word0 >> 8) & 0xFFu, ins.word1, vgpr, sgpr, spv, lctx);
            if (op == 0u || op == 2u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpIAdd, f32Ty, u32Ty, a, b);
            else if (op == 1u || op == 3u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, a, b);
            else if (op == 14u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpBitwiseAnd, f32Ty, u32Ty, a, b);
            else if (op == 16u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpBitwiseOr, f32Ty, u32Ty, a, b);
            else if (op == 18u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpBitwiseXor, f32Ty, u32Ty, a, b);
        } else if (ins.encoding == "VOP2") {
            u32 op = (ins.word0 >> 25) & 0x3Fu;
            u32 vdst = (ins.word0 >> 17) & 15u;
            u32 vsrc1 = (ins.word0 >> 9) & 15u;
            u32 src0 = ins.word0 & 0x1FFu;
            SpvId a = resolveSrcF32(src0, ins.word1, vgpr, sgpr, spv, lctx);
            SpvId b = vgpr[vsrc1];
            f32 fa = 0.0f, fb = 0.0f;
            bool ca = lctx.getConst(a, fa), cb = lctx.getConst(b, fb);
            switch (op) {
                case 0: {
                    if (vcc == spv.constBool(true)) { vgpr[vdst] = b; break; }
                    if (vcc == spv.constBool(false) || a == b) { vgpr[vdst] = a; break; }
                    SpvId res = spv.allocId();
                    spv.emitSelect(f32Ty, res, vcc, b, a);
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 3: { // v_add_f32
                    if (lctx.fold && ca && fa == 0.0f) { vgpr[vdst] = b; break; }
                    if (lctx.fold && cb && fb == 0.0f) { vgpr[vdst] = a; break; }
                    if (lctx.fold && ca && cb && std::isfinite(fa + fb)) { vgpr[vdst] = lctx.makeConstF32(spv, fa + fb); break; }
                    SpvId res = spv.allocId();
                    spv.emitBinary(OpFAdd, f32Ty, res, a, b);
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 4: { // v_sub_f32
                    if (lctx.fold && cb && fb == 0.0f) { vgpr[vdst] = a; break; }
                    if (lctx.fold && a == b) { vgpr[vdst] = cZero; break; }
                    if (lctx.fold && ca && cb && std::isfinite(fa - fb)) { vgpr[vdst] = lctx.makeConstF32(spv, fa - fb); break; }
                    SpvId res = spv.allocId();
                    spv.emitBinary(OpFSub, f32Ty, res, a, b);
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 5: { // v_subrev_f32
                    if (lctx.fold && ca && fa == 0.0f) { vgpr[vdst] = b; break; }
                    if (lctx.fold && a == b) { vgpr[vdst] = cZero; break; }
                    if (lctx.fold && ca && cb && std::isfinite(fb - fa)) { vgpr[vdst] = lctx.makeConstF32(spv, fb - fa); break; }
                    SpvId res = spv.allocId();
                    spv.emitBinary(OpFSub, f32Ty, res, b, a);
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 8: { // v_mul_f32
                    if (lctx.fold && ((ca && fa == 0.0f) || (cb && fb == 0.0f))) { vgpr[vdst] = cZero; break; }
                    if (lctx.fold && ca && fa == 1.0f) { vgpr[vdst] = b; break; }
                    if (lctx.fold && cb && fb == 1.0f) { vgpr[vdst] = a; break; }
                    if (lctx.fold && ca && cb && std::isfinite(fa * fb)) { vgpr[vdst] = lctx.makeConstF32(spv, fa * fb); break; }
                    SpvId res = spv.allocId();
                    spv.emitBinary(OpFMul, f32Ty, res, a, b);
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 15: {
                    if (lctx.fold && a == b) { vgpr[vdst] = a; break; }
                    if (lctx.fold && ca && cb) { vgpr[vdst] = lctx.makeConstF32(spv, std::fmin(fa, fb)); break; }
                    SpvId res = spv.allocId();
                    spv.emitGlslExt(GlslFMin, f32Ty, res, {a, b});
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 16: {
                    if (lctx.fold && a == b) { vgpr[vdst] = a; break; }
                    if (lctx.fold && ca && cb) { vgpr[vdst] = lctx.makeConstF32(spv, std::fmax(fa, fb)); break; }
                    SpvId res = spv.allocId();
                    spv.emitGlslExt(GlslFMax, f32Ty, res, {a, b});
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 27: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpBitwiseAnd, f32Ty, u32Ty, a, b); break;
                case 28: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpBitwiseOr, f32Ty, u32Ty, a, b); break;
                case 29: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpBitwiseXor, f32Ty, u32Ty, a, b); break;
                case 31: { // v_mac_f32: dst = a * b + dst
                    SpvId c = vgpr[vdst];
                    f32 fc = 0.0f;
                    bool cc = lctx.getConst(c, fc);
                    if (lctx.fold && ((ca && fa == 0.0f) || (cb && fb == 0.0f))) { vgpr[vdst] = c; break; }
                    if (lctx.fold && ca && cb && cc && std::isfinite(fa * fb + fc)) { vgpr[vdst] = lctx.makeConstF32(spv, fa * fb + fc); break; }
                    if (lctx.fold && cc && fc == 0.0f) {
                        if (ca && fa == 1.0f) { vgpr[vdst] = b; break; }
                        if (cb && fb == 1.0f) { vgpr[vdst] = a; break; }
                        SpvId res = spv.allocId();
                        spv.emitBinary(OpFMul, f32Ty, res, a, b);
                        lctx.markRelaxed(spv, res);
                        vgpr[vdst] = res;
                        break;
                    }
                    SpvId res = spv.allocId();
                    spv.emitGlslExt(GlslFma, f32Ty, res, {a, b, c});
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 37: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpIAdd, f32Ty, u32Ty, a, b); break;
                case 38: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, a, b); break;
                case 39: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, b, a); break;
                default: break;
            }
        } else if (ins.encoding == "VOP1") {
            u32 op = (ins.word0 >> 9) & 0xFFu;
            u32 vdst = (ins.word0 >> 17) & 15u;
            u32 src0 = ins.word0 & 0x1FFu;
            SpvId a = resolveSrcF32(src0, ins.word1, vgpr, sgpr, spv, lctx);
            if (op == 1u) {
                vgpr[vdst] = a;
            } else {
                f32 fa = 0.0f;
                bool ca = lctx.getConst(a, fa);
                bool folded = false;
                if (lctx.fold && ca) {
                    f32 rv = 0.0f;
                    switch (op) {
                        case 32: rv = fa - std::floor(fa); folded = std::isfinite(rv); break;
                        case 33: rv = std::trunc(fa); folded = std::isfinite(rv); break;
                        case 34: if (fa != 0.0f) { rv = 1.0f / fa; folded = std::isfinite(rv); } break;
                        case 36: rv = std::floor(fa); folded = std::isfinite(rv); break;
                        case 37: rv = std::exp2(fa); folded = std::isfinite(rv); break;
                        case 38: if (fa > 0.0f) { rv = std::log2(fa); folded = std::isfinite(rv); } break;
                        case 39:
                        case 47: if (fa > 0.0f) { rv = 1.0f / std::sqrt(fa); folded = std::isfinite(rv); } break;
                        case 40:
                        case 51: if (fa >= 0.0f) { rv = std::sqrt(fa); folded = std::isfinite(rv); } break;
                        case 41:
                        case 53: rv = std::sin(fa); folded = std::isfinite(rv); break;
                        case 42:
                        case 54: rv = std::cos(fa); folded = std::isfinite(rv); break;
                        case 43: rv = std::ceil(fa); folded = std::isfinite(rv); break;
                        default: break;
                    }
                    if (folded) {
                        vgpr[vdst] = lctx.makeConstF32(spv, rv);
                    }
                }
                if (!folded) {
                    SpvId res = spv.allocId();
                    bool emitted = true;
                    switch (op) {
                        case 32: spv.emitGlslExt(GlslFract, f32Ty, res, {a}); break;
                        case 33: spv.emitGlslExt(GlslTrunc, f32Ty, res, {a}); break;
                        case 34: spv.emitBinary(OpFDiv, f32Ty, res, cOne, a); break;
                        case 36: spv.emitGlslExt(GlslFloor, f32Ty, res, {a}); break;
                        case 37: spv.emitGlslExt(GlslExp2, f32Ty, res, {a}); break;
                        case 38: spv.emitGlslExt(GlslLog2, f32Ty, res, {a}); break;
                        case 39:
                        case 47: spv.emitGlslExt(GlslInverseSqrt, f32Ty, res, {a}); break;
                        case 40:
                        case 51: spv.emitGlslExt(GlslSqrt, f32Ty, res, {a}); break;
                        case 41:
                        case 53: spv.emitGlslExt(GlslSin, f32Ty, res, {a}); break;
                        case 42:
                        case 54: spv.emitGlslExt(GlslCos, f32Ty, res, {a}); break;
                        case 43: spv.emitGlslExt(GlslCeil, f32Ty, res, {a}); break;
                        default: emitted = false; break;
                    }
                    if (emitted) {
                        lctx.markRelaxed(spv, res);
                        vgpr[vdst] = res;
                    }
                }
            }
        } else if (ins.encoding == "VOPC") {
            u32 op = (ins.word0 >> 17) & 0xFFu;
            u32 vsrc1 = (ins.word0 >> 9) & 15u;
            SpvId a = resolveSrcF32(ins.word0 & 0x1FFu, ins.word1, vgpr, sgpr, spv, lctx);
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
            SpvId a = resolveSrcF32(ins.word1 & 0x1FFu, 0, vgpr, sgpr, spv, lctx);
            SpvId b = resolveSrcF32((ins.word1 >> 9) & 0x1FFu, 0, vgpr, sgpr, spv, lctx);
            SpvId c = resolveSrcF32((ins.word1 >> 18) & 0x1FFu, 0, vgpr, sgpr, spv, lctx);
            f32 fa = 0.0f, fb = 0.0f, fc = 0.0f;
            bool ca = lctx.getConst(a, fa), cb = lctx.getConst(b, fb), cc = lctx.getConst(c, fc);
            if (ins.mnemonic == "v_mad_f32" || ins.mnemonic == "v_fma_f32") {
                if (lctx.fold && ((ca && fa == 0.0f) || (cb && fb == 0.0f))) { vgpr[vdst] = c; continue; }
                if (lctx.fold && ca && cb && cc && std::isfinite(fa * fb + fc)) { vgpr[vdst] = lctx.makeConstF32(spv, fa * fb + fc); continue; }
                if (lctx.fold && cc && fc == 0.0f) {
                    if (ca && fa == 1.0f) { vgpr[vdst] = b; continue; }
                    if (cb && fb == 1.0f) { vgpr[vdst] = a; continue; }
                    SpvId res = spv.allocId();
                    spv.emitBinary(OpFMul, f32Ty, res, a, b);
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    continue;
                }
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFma, f32Ty, res, {a, b, c});
                lctx.markRelaxed(spv, res);
                vgpr[vdst] = res;
            } else if (ins.mnemonic == "v_min3_f32") {
                if (lctx.fold && ca && cb && cc) { vgpr[vdst] = lctx.makeConstF32(spv, std::fmin(std::fmin(fa, fb), fc)); continue; }
                SpvId t = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, t, {a, b});
                lctx.markRelaxed(spv, t);
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, res, {t, c});
                lctx.markRelaxed(spv, res);
                vgpr[vdst] = res;
            } else if (ins.mnemonic == "v_max3_f32") {
                if (lctx.fold && ca && cb && cc) { vgpr[vdst] = lctx.makeConstF32(spv, std::fmax(std::fmax(fa, fb), fc)); continue; }
                SpvId t = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, t, {a, b});
                lctx.markRelaxed(spv, t);
                SpvId res = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, res, {t, c});
                lctx.markRelaxed(spv, res);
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
                lctx.markRelaxed(spv, lo1);
                lctx.markRelaxed(spv, hi1);
                lctx.markRelaxed(spv, hi2);
                lctx.markRelaxed(spv, res);
                vgpr[vdst] = res;
            }
        } else if (ins.encoding == "MIMG" && ins.mnemonic.rfind("image_sample", 0) == 0 &&
                   allowImplicitTexSample && sampledImgVar != 0 && uvCoord != 0) {
            u32 vdata = (ins.word1 >> 8) & 15u;
            SpvId simg = spv.allocId();
            spv.emitLoad(sImgTy, simg, sampledImgVar);
            SpvId tex = spv.allocId();
            spv.emitImageSampleImplicit(v4fTy, tex, simg, uvCoord);
            lctx.markRelaxed(spv, tex);
            for (u32 k = 0; k < 4u && (vdata + k) < kRegFileSize; ++k) {
                SpvId ch = spv.allocId();
                spv.emitCompositeExtract(f32Ty, ch, tex, k);
                lctx.markRelaxed(spv, ch);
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
            lctx.bitcastToU32.clear();
            lctx.bitcastToF32.clear();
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
                                      std::size_t maxInstructions,
                                      const ShaderCompileOptions& opts) {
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
    LoweredContext lctx;
    lctx.fold = opts.foldConstants;
    lctx.relaxed = opts.relaxedPrecision && (stage == SpvStage::Fragment);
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

    SpvId cZero = lctx.makeConstF32(spv, 0.0f);
    SpvId cHalf = lctx.makeConstF32(spv, 0.5f);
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
        LoweredExports exp = lowerGcnInstructions(summary, spv, lctx, vgpr, sgpr, vcc, false, 0, 0, 0);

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
            summary, spv, lctx, vgpr, sgpr, vcc, usesTex, sampledImgVar, sImgTy, uv);

        u32 base = (exp.hasMrt0Exp && exp.mrt0Vsrc + 3u < kRegFileSize) ? exp.mrt0Vsrc : 0u;
        SpvId finalColor = spv.allocId();
        spv.emitCompositeConstruct(v4fTy, finalColor,
            {vgpr[base], vgpr[base + 1], vgpr[base + 2], vgpr[base + 3]});
        lctx.markRelaxed(spv, finalColor);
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
            // Reuse identical bufStruct/bufPtrTy type instead of emitting a duplicate OpTypeStruct.
            buf2Var = spv.addVariable(bufPtrTy, SpvStorageClass::StorageBuffer);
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
        (void)lowerGcnInstructions(summary, spv, lctx, vgpr, sgpr, vcc, false, 0, 0, 0);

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
