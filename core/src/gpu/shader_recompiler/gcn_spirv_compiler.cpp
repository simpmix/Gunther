#include "gunther/gpu/shader_recompiler/gcn_spirv_compiler.h"
#include "gunther/common/crc32c.h"
#include "gunther/gpu/gcn_decoder.h"

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace gunther::shader {

namespace {
// SPIR-V 1.3 ALU & comparison opcodes (verified against Khronos spirv.h)
constexpr u16 OpConvertFToU          = 109;
constexpr u16 OpConvertFToS          = 110;
constexpr u16 OpConvertSToF          = 111;
constexpr u16 OpConvertUToF          = 112;
constexpr u16 OpIAdd                 = 128;
constexpr u16 OpFAdd                 = 129;
constexpr u16 OpISub                 = 130;
constexpr u16 OpFSub                 = 131;
constexpr u16 OpIMul                 = 132;
constexpr u16 OpFMul                 = 133;
constexpr u16 OpFDiv                 = 136;
constexpr u16 OpUMulExtended         = 151;
constexpr u16 OpSMulExtended         = 152;
constexpr u16 OpOrdered              = 162;
constexpr u16 OpUnordered            = 163;
constexpr u16 OpIEqual               = 170;
constexpr u16 OpINotEqual            = 171;
constexpr u16 OpUGreaterThan         = 172;
constexpr u16 OpSGreaterThan         = 173;
constexpr u16 OpUGreaterThanEqual    = 174;
constexpr u16 OpSGreaterThanEqual    = 175;
constexpr u16 OpULessThan            = 176;
constexpr u16 OpSLessThan            = 177;
constexpr u16 OpULessThanEqual       = 178;
constexpr u16 OpSLessThanEqual       = 179;
constexpr u16 OpFOrdEqual            = 180;
constexpr u16 OpFUnordEqual          = 181;
constexpr u16 OpFOrdNotEqual         = 182;
constexpr u16 OpFUnordNotEqual       = 183;
constexpr u16 OpFOrdLessThan         = 184;
constexpr u16 OpFUnordLessThan       = 185;
constexpr u16 OpFOrdGreaterThan      = 186;
constexpr u16 OpFUnordGreaterThan    = 187;
constexpr u16 OpFOrdLessThanEqual    = 188;
constexpr u16 OpFUnordLessThanEqual  = 189;
constexpr u16 OpFOrdGreaterThanEqual = 190;
constexpr u16 OpFUnordGreaterThanEqual = 191;
constexpr u16 OpShiftRightLogical    = 194;
constexpr u16 OpShiftRightArithmetic = 195;
constexpr u16 OpShiftLeftLogical     = 196;
constexpr u16 OpBitwiseOr            = 197;
constexpr u16 OpBitwiseXor           = 198;
constexpr u16 OpBitwiseAnd           = 199;
constexpr u16 OpNot                  = 200;
constexpr u16 OpBitFieldSExtract     = 202;
constexpr u16 OpBitFieldUExtract     = 203;
constexpr u16 OpBitReverse           = 204;
constexpr u16 OpBitCount             = 205;

// GLSL.std.450 ext opcodes (verified against Khronos GLSL.std.450.h)
constexpr u32 GlslRoundEven   = 2;
constexpr u32 GlslTrunc       = 3;
constexpr u32 GlslFAbs        = 4;
constexpr u32 GlslSAbs        = 5;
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
constexpr u32 GlslUMin        = 38;
constexpr u32 GlslSMin        = 39;
constexpr u32 GlslFMax        = 40;
constexpr u32 GlslUMax        = 41;
constexpr u32 GlslSMax        = 42;
constexpr u32 GlslFClamp      = 43;
constexpr u32 GlslFma         = 50;
constexpr u32 GlslLdexp       = 53;
constexpr u32 GlslFindILsb    = 73;
constexpr u32 GlslFindUMsb    = 75;
constexpr u16 OpFNegate       = 127;

constexpr std::size_t kRegFileSize = 16;

u64 stageKey(u64 hash, SpvStage stage) {
    return hash ^ (static_cast<u64>(stage) * 0x9E3779B97F4A7C15ULL);
}

struct LoweredContext {
    std::unordered_map<SpvId, f32> constF32;
    std::unordered_map<SpvId, u32> constBits;
    std::unordered_map<SpvId, SpvId> bitcastToU32;
    std::unordered_map<SpvId, SpvId> bitcastToI32;
    std::unordered_map<SpvId, SpvId> bitcastToF32;
    bool fold = true;
    bool relaxed = false;

    SpvId makeConstF32(SpirvEmitter& spv, f32 v) {
        if (!std::isfinite(v)) v = 0.0f;
        SpvId id = spv.constF32(v);
        if (fold) {
            u32 bits = 0;
            std::memcpy(&bits, &v, 4);
            constF32[id] = v;
            constBits[id] = bits;
        }
        return id;
    }

    SpvId makeConstBitsF32(SpirvEmitter& spv, u32 bits) {
        f32 v = 0.0f;
        std::memcpy(&v, &bits, 4);
        SpvId id = spv.constF32(v);
        if (fold) {
            constBits[id] = bits;
            if (std::isfinite(v)) constF32[id] = v;
        }
        return id;
    }

    bool getConst(SpvId id, f32& out) const {
        if (!fold) return false;
        auto it = constF32.find(id);
        if (it == constF32.end()) return false;
        out = it->second;
        return true;
    }

    bool getConstBits(SpvId id, u32& out) const {
        if (!fold) return false;
        auto it = constBits.find(id);
        if (it == constBits.end()) return false;
        out = it->second;
        return true;
    }

    void markRelaxed(SpirvEmitter& spv, SpvId id) const {
        if (relaxed && id != 0) spv.decorateRelaxedPrecision(id);
    }

    void clearBitcastCse() {
        bitcastToU32.clear();
        bitcastToI32.clear();
        bitcastToF32.clear();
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

    SpvId bitcastF2I(SpirvEmitter& spv, SpvId i32Ty, SpvId f) {
        if (fold) {
            auto it = bitcastToI32.find(f);
            if (it != bitcastToI32.end()) return it->second;
        }
        SpvId iv = spv.allocId();
        spv.emitBitcast(i32Ty, iv, f);
        if (fold) bitcastToI32[f] = iv;
        return iv;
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
        u32 ua = 0, ub = 0;
        bool ca = lctx.getConstBits(a, ua), cb = lctx.getConstBits(b, ub);
        if (op == OpBitwiseAnd) {
            if ((ca && ua == 0u) || (cb && ub == 0u)) return lctx.makeConstBitsF32(spv, 0u);
            if (a == b) return a;
        } else if (op == OpBitwiseOr) {
            if (ca && ua == 0u) return b;
            if (cb && ub == 0u) return a;
            if (a == b) return a;
        } else if (op == OpBitwiseXor) {
            if (a == b) return lctx.makeConstBitsF32(spv, 0u);
            if (ca && ua == 0u) return b;
            if (cb && ub == 0u) return a;
        } else if (op == OpIAdd) {
            if (ca && ua == 0u) return b;
            if (cb && ub == 0u) return a;
        } else if (op == OpISub) {
            if (a == b) return lctx.makeConstBitsF32(spv, 0u);
            if (cb && ub == 0u) return a;
        } else if (op == OpIMul) {
            if ((ca && ua == 0u) || (cb && ub == 0u)) return lctx.makeConstBitsF32(spv, 0u);
            if (ca && ua == 1u) return b;
            if (cb && ub == 1u) return a;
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
                case OpIMul:       r = ua * ub; break;
                default: ok = false; break;
            }
            if (ok) return lctx.makeConstBitsF32(spv, r);
        }
    }
    SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
    SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
    SpvId ru = spv.allocId();
    spv.emitBinary(op, u32Ty, ru, au, bu);
    return lctx.bitcastU2F(spv, f32Ty, ru);
}

SpvId emitShiftF32(SpirvEmitter& spv, LoweredContext& lctx, u16 op,
                   SpvId f32Ty, SpvId u32Ty, SpvId i32Ty, SpvId val, SpvId amt) {
    if (lctx.fold) {
        u32 uv = 0, ua = 0;
        bool cv = lctx.getConstBits(val, uv), ca = lctx.getConstBits(amt, ua);
        if (ca && (ua & 31u) == 0u) return val;
        if (cv && uv == 0u) return lctx.makeConstBitsF32(spv, 0u);
        if (op == OpShiftRightArithmetic && cv && uv == 0xFFFFFFFFu) {
            return lctx.makeConstBitsF32(spv, 0xFFFFFFFFu);
        }
        if (cv && ca) {
            u32 sh = ua & 31u;
            u32 r = 0;
            if (op == OpShiftLeftLogical) r = uv << sh;
            else if (op == OpShiftRightLogical) r = uv >> sh;
            else r = static_cast<u32>(static_cast<i32>(uv) >> sh);
            return lctx.makeConstBitsF32(spv, r);
        }
    }
    SpvId amtU = lctx.bitcastF2U(spv, u32Ty, amt);
    SpvId sh = spv.allocId();
    spv.emitBinary(OpBitwiseAnd, u32Ty, sh, amtU, spv.constU32(31u));
    if (op == OpShiftRightArithmetic) {
        SpvId vi = lctx.bitcastF2I(spv, i32Ty, val);
        SpvId ri = spv.allocId();
        spv.emitBinary(op, i32Ty, ri, vi, sh);
        return lctx.bitcastU2F(spv, f32Ty, ri);
    }
    SpvId vu = lctx.bitcastF2U(spv, u32Ty, val);
    SpvId ru = spv.allocId();
    spv.emitBinary(op, u32Ty, ru, vu, sh);
    return lctx.bitcastU2F(spv, f32Ty, ru);
}

SpvId emitIntMinMaxF32(SpirvEmitter& spv, LoweredContext& lctx, u32 extOp,
                       SpvId f32Ty, SpvId u32Ty, SpvId i32Ty, bool isSigned, SpvId a, SpvId b) {
    if (lctx.fold && a == b) return a;
    if (isSigned) {
        SpvId ai = lctx.bitcastF2I(spv, i32Ty, a);
        SpvId bi = lctx.bitcastF2I(spv, i32Ty, b);
        SpvId ri = spv.allocId();
        spv.emitGlslExt(extOp, i32Ty, ri, {ai, bi});
        return lctx.bitcastU2F(spv, f32Ty, ri);
    }
    SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
    SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
    SpvId ru = spv.allocId();
    spv.emitGlslExt(extOp, u32Ty, ru, {au, bu});
    return lctx.bitcastU2F(spv, f32Ty, ru);
}

SpvId emitBfmF32(SpirvEmitter& spv, LoweredContext& lctx, SpvId f32Ty, SpvId u32Ty, SpvId width, SpvId offset) {
    SpvId wU = lctx.bitcastF2U(spv, u32Ty, width);
    SpvId oU = lctx.bitcastF2U(spv, u32Ty, offset);
    SpvId mask31 = spv.constU32(31u);
    SpvId wM = spv.allocId();
    spv.emitBinary(OpBitwiseAnd, u32Ty, wM, wU, mask31);
    SpvId oM = spv.allocId();
    spv.emitBinary(OpBitwiseAnd, u32Ty, oM, oU, mask31);
    SpvId oneSh = spv.allocId();
    spv.emitBinary(OpShiftLeftLogical, u32Ty, oneSh, spv.constU32(1u), wM);
    SpvId bits = spv.allocId();
    spv.emitBinary(OpISub, u32Ty, bits, oneSh, spv.constU32(1u));
    SpvId res = spv.allocId();
    spv.emitBinary(OpShiftLeftLogical, u32Ty, res, bits, oM);
    return lctx.bitcastU2F(spv, f32Ty, res);
}

SpvId emitClamp01(SpirvEmitter& spv, LoweredContext& lctx, SpvId f32Ty, SpvId val, SpvId cZero, SpvId cOne) {
    if (lctx.fold) {
        f32 fv = 0.0f;
        if (lctx.getConst(val, fv)) {
            return lctx.makeConstF32(spv, fv <= 0.0f ? 0.0f : (fv >= 1.0f ? 1.0f : fv));
        }
    }
    SpvId res = spv.allocId();
    spv.emitGlslExt(GlslFClamp, f32Ty, res, {val, cZero, cOne});
    lctx.markRelaxed(spv, res);
    return res;
}

SpvId emitFmaF32(SpirvEmitter& spv, LoweredContext& lctx, SpvId f32Ty, SpvId a, SpvId b, SpvId c, SpvId cZero) {
    f32 fa = 0.0f, fb = 0.0f, fc = 0.0f;
    bool ca = lctx.getConst(a, fa), cb = lctx.getConst(b, fb), cc = lctx.getConst(c, fc);
    if (lctx.fold && ((ca && fa == 0.0f) || (cb && fb == 0.0f))) return c;
    if (lctx.fold && ca && cb && cc && std::isfinite(fa * fb + fc)) return lctx.makeConstF32(spv, fa * fb + fc);
    if (lctx.fold && cc && fc == 0.0f) {
        if (ca && fa == 1.0f) return b;
        if (cb && fb == 1.0f) return a;
        if (lctx.fold && ca && cb && std::isfinite(fa * fb)) return lctx.makeConstF32(spv, fa * fb);
        SpvId res = spv.allocId();
        spv.emitBinary(OpFMul, f32Ty, res, a, b);
        lctx.markRelaxed(spv, res);
        return res;
    }
    (void)cZero;
    SpvId res = spv.allocId();
    spv.emitGlslExt(GlslFma, f32Ty, res, {a, b, c});
    lctx.markRelaxed(spv, res);
    return res;
}

SpvId emitMinMax3F32(SpirvEmitter& spv, LoweredContext& lctx, SpvId f32Ty,
                     bool isMax, SpvId a, SpvId b, SpvId c) {
    const u32 extOp = isMax ? GlslFMax : GlslFMin;
    auto fold2 = [&](f32 x, f32 y) -> f32 { return isMax ? std::fmax(x, y) : std::fmin(x, y); };
    if (lctx.fold) {
        f32 constVal = 0.0f;
        bool hasConst = false;
        std::array<SpvId, 3> dyn{};
        u32 dynCount = 0;
        for (SpvId x : {a, b, c}) {
            f32 fx = 0.0f;
            if (lctx.getConst(x, fx)) {
                constVal = hasConst ? fold2(constVal, fx) : fx;
                hasConst = true;
            } else {
                bool dup = false;
                for (u32 i = 0; i < dynCount; ++i) {
                    if (dyn[i] == x) { dup = true; break; }
                }
                if (!dup) dyn[dynCount++] = x;
            }
        }
        if (dynCount == 0u) return lctx.makeConstF32(spv, constVal);
        if (hasConst) dyn[dynCount++] = lctx.makeConstF32(spv, constVal);
        if (dynCount == 1u) return dyn[0];
        SpvId acc = spv.allocId();
        spv.emitGlslExt(extOp, f32Ty, acc, {dyn[0], dyn[1]});
        lctx.markRelaxed(spv, acc);
        if (dynCount == 3u) {
            SpvId res = spv.allocId();
            spv.emitGlslExt(extOp, f32Ty, res, {acc, dyn[2]});
            lctx.markRelaxed(spv, res);
            return res;
        }
        return acc;
    }
    SpvId t = spv.allocId();
    spv.emitGlslExt(extOp, f32Ty, t, {a, b});
    lctx.markRelaxed(spv, t);
    SpvId res = spv.allocId();
    spv.emitGlslExt(extOp, f32Ty, res, {t, c});
    lctx.markRelaxed(spv, res);
    return res;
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
    SpvId i32Ty = spv.typeInt(32, true);
    SpvId boolTy = spv.typeBool();
    SpvId v4fTy = spv.typeVector(f32Ty, 4);
    SpvId cZero = lctx.makeConstF32(spv, 0.0f);
    SpvId cOne  = lctx.makeConstF32(spv, 1.0f);
    SpvId scc   = spv.constBool(false);
    SpvId uMulPairTy = 0;
    SpvId iMulPairTy = 0;

    auto emitBitCountAdd = [&](SpvId a, SpvId b) -> SpvId {
        SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
        SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
        SpvId cnt = spv.allocId();
        spv.emitUnary(OpBitCount, u32Ty, cnt, au);
        SpvId sum = spv.allocId();
        spv.emitBinary(OpIAdd, u32Ty, sum, cnt, bu);
        return lctx.bitcastU2F(spv, f32Ty, sum);
    };

    auto emitLdexp = [&](SpvId x, SpvId expBits) -> SpvId {
        SpvId expI = lctx.bitcastF2I(spv, i32Ty, expBits);
        SpvId res = spv.allocId();
        spv.emitGlslExt(GlslLdexp, f32Ty, res, {x, expI});
        return res;
    };

    // Integer bit-scan & SAD helpers (strictly full 32-bit integer precision: never RelaxedPrecision)
    auto emitFfbhU32 = [&](SpvId a) -> SpvId {
        SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
        SpvId msb = spv.allocId();
        spv.emitGlslExt(GlslFindUMsb, u32Ty, msb, {au});
        SpvId clz = spv.allocId();
        spv.emitBinary(OpISub, u32Ty, clz, spv.constU32(31u), msb);
        SpvId isZero = spv.allocId();
        spv.emitBinary(OpIEqual, boolTy, isZero, au, spv.constU32(0u));
        SpvId res = spv.allocId();
        spv.emitSelect(u32Ty, res, isZero, spv.constU32(0xFFFFFFFFu), clz);
        return lctx.bitcastU2F(spv, f32Ty, res);
    };

    auto emitFfblB32 = [&](SpvId a) -> SpvId {
        SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
        SpvId lsb = spv.allocId();
        spv.emitGlslExt(GlslFindILsb, u32Ty, lsb, {au});
        return lctx.bitcastU2F(spv, f32Ty, lsb);
    };

    auto emitSadU32 = [&](SpvId a, SpvId b, SpvId c) -> SpvId {
        SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
        SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
        SpvId cu = lctx.bitcastF2U(spv, u32Ty, c);
        SpvId hi = spv.allocId();
        spv.emitGlslExt(GlslUMax, u32Ty, hi, {au, bu});
        SpvId lo = spv.allocId();
        spv.emitGlslExt(GlslUMin, u32Ty, lo, {au, bu});
        SpvId diff = spv.allocId();
        spv.emitBinary(OpISub, u32Ty, diff, hi, lo);
        SpvId sum = spv.allocId();
        spv.emitBinary(OpIAdd, u32Ty, sum, diff, cu);
        return lctx.bitcastU2F(spv, f32Ty, sum);
    };

    auto emitMulExtended = [&](bool isSigned, bool takeHigh, SpvId a, SpvId b) -> SpvId {
        if (isSigned) {
            if (iMulPairTy == 0) iMulPairTy = spv.typeStruct({i32Ty, i32Ty});
            SpvId ai = lctx.bitcastF2I(spv, i32Ty, a);
            SpvId bi = lctx.bitcastF2I(spv, i32Ty, b);
            SpvId prod = spv.allocId();
            spv.emitBinary(OpSMulExtended, iMulPairTy, prod, ai, bi);
            SpvId part = spv.allocId();
            spv.emitCompositeExtract(i32Ty, part, prod, takeHigh ? 1u : 0u);
            return lctx.bitcastU2F(spv, f32Ty, part);
        }
        if (uMulPairTy == 0) uMulPairTy = spv.typeStruct({u32Ty, u32Ty});
        SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
        SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
        SpvId prod = spv.allocId();
        spv.emitBinary(OpUMulExtended, uMulPairTy, prod, au, bu);
        SpvId part = spv.allocId();
        spv.emitCompositeExtract(u32Ty, part, prod, takeHigh ? 1u : 0u);
        return lctx.bitcastU2F(spv, f32Ty, part);
    };

    LoweredExports exp{};
    bool hasBranch = false;

    for (const auto& ins : summary.instructions) {
        if (ins.encoding == "SOP1") {
            u32 op = (ins.word0 >> 8) & 0xFFu;
            u32 sdst = (ins.word0 >> 16) & 15u;
            u32 ssrc0 = ins.word0 & 0xFFu;
            if (op == 3u /*s_mov_b32*/) {
                sgpr[sdst] = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv, lctx);
            } else if (op == 7u /*s_not_b32*/) {
                SpvId a = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv, lctx);
                SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                SpvId ru = spv.allocId();
                spv.emitUnary(OpNot, u32Ty, ru, au);
                SpvId nz = spv.allocId();
                spv.emitBinary(OpINotEqual, boolTy, nz, ru, spv.constU32(0u));
                scc = nz;
                sgpr[sdst] = lctx.bitcastU2F(spv, f32Ty, ru);
            } else if (op == 11u /*s_brev_b32*/) {
                SpvId a = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv, lctx);
                SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                SpvId ru = spv.allocId();
                spv.emitUnary(OpBitReverse, u32Ty, ru, au);
                sgpr[sdst] = lctx.bitcastU2F(spv, f32Ty, ru);
            } else if (op == 15u /*s_bcnt1_i32_b32*/) {
                SpvId a = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv, lctx);
                SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                SpvId cnt = spv.allocId();
                spv.emitUnary(OpBitCount, u32Ty, cnt, au);
                SpvId nz = spv.allocId();
                spv.emitBinary(OpINotEqual, boolTy, nz, cnt, spv.constU32(0u));
                scc = nz;
                sgpr[sdst] = lctx.bitcastU2F(spv, f32Ty, cnt);
            } else if (op == 19u /*s_ff1_i32_b32*/) {
                SpvId a = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv, lctx);
                sgpr[sdst] = emitFfblB32(a);
            } else if (op == 52u /*s_abs_i32*/) {
                SpvId a = resolveSrcF32(ssrc0, ins.word1, vgpr, sgpr, spv, lctx);
                SpvId ai = lctx.bitcastF2I(spv, i32Ty, a);
                SpvId ri = spv.allocId();
                spv.emitGlslExt(GlslSAbs, i32Ty, ri, {ai});
                SpvId nz = spv.allocId();
                spv.emitBinary(OpINotEqual, boolTy, nz, ri, spv.constI32(0));
                scc = nz;
                sgpr[sdst] = lctx.bitcastU2F(spv, f32Ty, ri);
            }
        } else if (ins.encoding == "SOPC") {
            u32 op = (ins.word0 >> 16) & 0x7Fu;
            SpvId a = resolveSrcF32(ins.word0 & 0xFFu, ins.word1, vgpr, sgpr, spv, lctx);
            SpvId b = resolveSrcF32((ins.word0 >> 8) & 0xFFu, ins.word1, vgpr, sgpr, spv, lctx);
            u16 cmpOp = 0;
            bool isSigned = true;
            switch (op) {
                case 0: cmpOp = OpIEqual; isSigned = true; break;
                case 1: cmpOp = OpINotEqual; isSigned = true; break;
                case 2: cmpOp = OpSGreaterThan; isSigned = true; break;
                case 3: cmpOp = OpSGreaterThanEqual; isSigned = true; break;
                case 4: cmpOp = OpSLessThan; isSigned = true; break;
                case 5: cmpOp = OpSLessThanEqual; isSigned = true; break;
                case 6: cmpOp = OpIEqual; isSigned = false; break;
                case 7: cmpOp = OpINotEqual; isSigned = false; break;
                case 8: cmpOp = OpUGreaterThan; isSigned = false; break;
                case 9: cmpOp = OpUGreaterThanEqual; isSigned = false; break;
                case 10: cmpOp = OpULessThan; isSigned = false; break;
                case 11: cmpOp = OpULessThanEqual; isSigned = false; break;
                default: break;
            }
            if (cmpOp != 0) {
                SpvId av = isSigned ? lctx.bitcastF2I(spv, i32Ty, a) : lctx.bitcastF2U(spv, u32Ty, a);
                SpvId bv = isSigned ? lctx.bitcastF2I(spv, i32Ty, b) : lctx.bitcastF2U(spv, u32Ty, b);
                SpvId cmp = spv.allocId();
                spv.emitBinary(cmpOp, boolTy, cmp, av, bv);
                scc = cmp;
            }
        } else if (ins.encoding == "SOP2") {
            u32 op = (ins.word0 >> 23) & 0x7Fu;
            u32 sdst = (ins.word0 >> 16) & 15u;
            SpvId a = resolveSrcF32(ins.word0 & 0xFFu, ins.word1, vgpr, sgpr, spv, lctx);
            SpvId b = resolveSrcF32((ins.word0 >> 8) & 0xFFu, ins.word1, vgpr, sgpr, spv, lctx);
            if (op == 0u || op == 2u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpIAdd, f32Ty, u32Ty, a, b);
            else if (op == 1u || op == 3u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, a, b);
            else if (op == 6u /*s_min_i32*/ || op == 8u /*s_max_i32*/) {
                const bool isMin = (op == 6u);
                sgpr[sdst] = emitIntMinMaxF32(spv, lctx, isMin ? GlslSMin : GlslSMax, f32Ty, u32Ty, i32Ty, true, a, b);
                if (lctx.fold && a == b) scc = spv.constBool(false);
                else {
                    SpvId ai = lctx.bitcastF2I(spv, i32Ty, a);
                    SpvId bi = lctx.bitcastF2I(spv, i32Ty, b);
                    SpvId cmp = spv.allocId();
                    spv.emitBinary(isMin ? OpSLessThan : OpSGreaterThan, boolTy, cmp, ai, bi);
                    scc = cmp;
                }
            } else if (op == 7u /*s_min_u32*/ || op == 9u /*s_max_u32*/) {
                const bool isMin = (op == 7u);
                sgpr[sdst] = emitIntMinMaxF32(spv, lctx, isMin ? GlslUMin : GlslUMax, f32Ty, u32Ty, i32Ty, false, a, b);
                if (lctx.fold && a == b) scc = spv.constBool(false);
                else {
                    SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                    SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
                    SpvId cmp = spv.allocId();
                    spv.emitBinary(isMin ? OpULessThan : OpUGreaterThan, boolTy, cmp, au, bu);
                    scc = cmp;
                }
            } else if (op == 10u /*s_cselect_b32*/) {
                if (scc == spv.constBool(true) || a == b) sgpr[sdst] = a;
                else if (scc == spv.constBool(false)) sgpr[sdst] = b;
                else {
                    SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                    SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
                    SpvId sel = spv.allocId();
                    spv.emitSelect(u32Ty, sel, scc, au, bu);
                    sgpr[sdst] = lctx.bitcastU2F(spv, f32Ty, sel);
                }
            } else if (op == 14u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpBitwiseAnd, f32Ty, u32Ty, a, b);
            else if (op == 16u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpBitwiseOr, f32Ty, u32Ty, a, b);
            else if (op == 18u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpBitwiseXor, f32Ty, u32Ty, a, b);
            else if (op == 30u) sgpr[sdst] = emitShiftF32(spv, lctx, OpShiftLeftLogical, f32Ty, u32Ty, i32Ty, a, b);
            else if (op == 32u) sgpr[sdst] = emitShiftF32(spv, lctx, OpShiftRightLogical, f32Ty, u32Ty, i32Ty, a, b);
            else if (op == 34u) sgpr[sdst] = emitShiftF32(spv, lctx, OpShiftRightArithmetic, f32Ty, u32Ty, i32Ty, a, b);
            else if (op == 38u) sgpr[sdst] = emitBitwiseF32(spv, lctx, OpIMul, f32Ty, u32Ty, a, b);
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
                case 6: // v_mac_legacy_f32
                    vgpr[vdst] = emitFmaF32(spv, lctx, f32Ty, a, b, vgpr[vdst], cZero);
                    break;
                case 7: // v_mul_legacy_f32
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
                case 9:  // v_mul_i32_i24
                case 11: // v_mul_u32_u24
                    vgpr[vdst] = emitBitwiseF32(spv, lctx, OpIMul, f32Ty, u32Ty, a, b);
                    break;
                case 13: // v_min_legacy_f32
                case 15: { // v_min_f32
                    if (lctx.fold && a == b) { vgpr[vdst] = a; break; }
                    if (lctx.fold && ca && cb) { vgpr[vdst] = lctx.makeConstF32(spv, std::fmin(fa, fb)); break; }
                    SpvId res = spv.allocId();
                    spv.emitGlslExt(GlslFMin, f32Ty, res, {a, b});
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 14: // v_max_legacy_f32
                case 16: { // v_max_f32
                    if (lctx.fold && a == b) { vgpr[vdst] = a; break; }
                    if (lctx.fold && ca && cb) { vgpr[vdst] = lctx.makeConstF32(spv, std::fmax(fa, fb)); break; }
                    SpvId res = spv.allocId();
                    spv.emitGlslExt(GlslFMax, f32Ty, res, {a, b});
                    lctx.markRelaxed(spv, res);
                    vgpr[vdst] = res;
                    break;
                }
                case 17: vgpr[vdst] = emitIntMinMaxF32(spv, lctx, GlslSMin, f32Ty, u32Ty, i32Ty, true, a, b); break;
                case 18: vgpr[vdst] = emitIntMinMaxF32(spv, lctx, GlslSMax, f32Ty, u32Ty, i32Ty, true, a, b); break;
                case 19: vgpr[vdst] = emitIntMinMaxF32(spv, lctx, GlslUMin, f32Ty, u32Ty, i32Ty, false, a, b); break;
                case 20: vgpr[vdst] = emitIntMinMaxF32(spv, lctx, GlslUMax, f32Ty, u32Ty, i32Ty, false, a, b); break;
                case 21: vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftRightLogical, f32Ty, u32Ty, i32Ty, a, b); break;
                case 22: vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftRightLogical, f32Ty, u32Ty, i32Ty, b, a); break;
                case 23: vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftRightArithmetic, f32Ty, u32Ty, i32Ty, a, b); break;
                case 24: vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftRightArithmetic, f32Ty, u32Ty, i32Ty, b, a); break;
                case 25: vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftLeftLogical, f32Ty, u32Ty, i32Ty, a, b); break;
                case 26: vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftLeftLogical, f32Ty, u32Ty, i32Ty, b, a); break;
                case 27: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpBitwiseAnd, f32Ty, u32Ty, a, b); break;
                case 28: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpBitwiseOr, f32Ty, u32Ty, a, b); break;
                case 29: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpBitwiseXor, f32Ty, u32Ty, a, b); break;
                case 30: vgpr[vdst] = emitBfmF32(spv, lctx, f32Ty, u32Ty, a, b); break;
                case 31: // v_mac_f32: dst = a * b + dst
                    vgpr[vdst] = emitFmaF32(spv, lctx, f32Ty, a, b, vgpr[vdst], cZero);
                    break;
                case 32: { // v_madmk_f32: dst = src0 * lit + src1
                    f32 lit = 0.0f;
                    std::memcpy(&lit, &ins.word1, 4);
                    vgpr[vdst] = emitFmaF32(spv, lctx, f32Ty, a, lctx.makeConstF32(spv, lit), b, cZero);
                    break;
                }
                case 33: { // v_madak_f32: dst = src0 * src1 + lit
                    f32 lit = 0.0f;
                    std::memcpy(&lit, &ins.word1, 4);
                    vgpr[vdst] = emitFmaF32(spv, lctx, f32Ty, a, b, lctx.makeConstF32(spv, lit), cZero);
                    break;
                }
                case 34: // v_bcnt_u32_b32: popcount(src0) + src1
                    vgpr[vdst] = emitBitCountAdd(a, b);
                    break;
                case 37: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpIAdd, f32Ty, u32Ty, a, b); break;
                case 38: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, a, b); break;
                case 39: vgpr[vdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, b, a); break;
                case 43: // v_ldexp_f32: src0 * 2^src1 (keep full FP32 precision)
                    vgpr[vdst] = emitLdexp(a, b);
                    break;
                default: break;
            }
        } else if (ins.encoding == "VOP1") {
            u32 op = (ins.word0 >> 9) & 0xFFu;
            u32 vdst = (ins.word0 >> 17) & 15u;
            u32 src0 = ins.word0 & 0x1FFu;
            SpvId a = resolveSrcF32(src0, ins.word1, vgpr, sgpr, spv, lctx);
            if (op == 1u) {
                vgpr[vdst] = a;
            } else if (op == 5u) { // v_cvt_f32_i32
                SpvId ai = lctx.bitcastF2I(spv, i32Ty, a);
                SpvId res = spv.allocId();
                spv.emitUnary(OpConvertSToF, f32Ty, res, ai);
                lctx.markRelaxed(spv, res);
                vgpr[vdst] = res;
            } else if (op == 6u) { // v_cvt_f32_u32
                SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                SpvId res = spv.allocId();
                spv.emitUnary(OpConvertUToF, f32Ty, res, au);
                lctx.markRelaxed(spv, res);
                vgpr[vdst] = res;
            } else if (op == 7u) { // v_cvt_u32_f32 (int result: NO RelaxedPrecision)
                SpvId ru = spv.allocId();
                spv.emitUnary(OpConvertFToU, u32Ty, ru, a);
                vgpr[vdst] = lctx.bitcastU2F(spv, f32Ty, ru);
            } else if (op == 8u) { // v_cvt_i32_f32 (int result: NO RelaxedPrecision)
                SpvId ri = spv.allocId();
                spv.emitUnary(OpConvertFToS, i32Ty, ri, a);
                vgpr[vdst] = lctx.bitcastU2F(spv, f32Ty, ri);
            } else if (op >= 17u && op <= 20u) { // v_cvt_f32_ubyte0..3
                u32 byteShift = (op - 17u) * 8u;
                SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                SpvId byteVal = spv.allocId();
                spv.emitTernary(OpBitFieldUExtract, u32Ty, byteVal, au, spv.constU32(byteShift), spv.constU32(8u));
                SpvId res = spv.allocId();
                spv.emitUnary(OpConvertUToF, f32Ty, res, byteVal);
                lctx.markRelaxed(spv, res);
                vgpr[vdst] = res;
            } else if (op == 45u || op == 55u) { // v_not_b32
                SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                SpvId ru = spv.allocId();
                spv.emitUnary(OpNot, u32Ty, ru, au);
                vgpr[vdst] = lctx.bitcastU2F(spv, f32Ty, ru);
            } else if (op == 46u || op == 56u) { // v_bfrev_b32
                SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                SpvId ru = spv.allocId();
                spv.emitUnary(OpBitReverse, u32Ty, ru, au);
                vgpr[vdst] = lctx.bitcastU2F(spv, f32Ty, ru);
            } else if (op == 57u) { // v_ffbh_u32 (int bit-scan: NO RelaxedPrecision)
                vgpr[vdst] = emitFfbhU32(a);
            } else if (op == 58u) { // v_ffbl_b32 (int bit-scan: NO RelaxedPrecision)
                vgpr[vdst] = emitFfblB32(a);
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
                        case 35: rv = std::nearbyint(fa); folded = std::isfinite(rv); break;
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
                        case 35: spv.emitGlslExt(GlslRoundEven, f32Ty, res, {a}); break;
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
            const u32 cond = op & 0x7u;
            if ((op >= 0x80u && op <= 0x8Fu) || (op >= 0xA0u && op <= 0xAFu)) {
                // Signed i32 compare (never RelaxedPrecision)
                if (cond == 0u) vcc = spv.constBool(false);
                else if (cond == 7u) vcc = spv.constBool(true);
                else {
                    u16 cmpOp = 0;
                    switch (cond) {
                        case 1: cmpOp = OpSLessThan; break;
                        case 2: cmpOp = OpIEqual; break;
                        case 3: cmpOp = OpSLessThanEqual; break;
                        case 4: cmpOp = OpSGreaterThan; break;
                        case 5: cmpOp = OpINotEqual; break;
                        case 6: cmpOp = OpSGreaterThanEqual; break;
                        default: break;
                    }
                    if (cmpOp != 0) {
                        SpvId ai = lctx.bitcastF2I(spv, i32Ty, a);
                        SpvId bi = lctx.bitcastF2I(spv, i32Ty, b);
                        SpvId cmp = spv.allocId();
                        spv.emitBinary(cmpOp, boolTy, cmp, ai, bi);
                        vcc = cmp;
                    }
                }
            } else if ((op >= 0xC0u && op <= 0xCFu) || (op >= 0xE0u && op <= 0xEFu)) {
                // Unsigned u32 compare (never RelaxedPrecision)
                if (cond == 0u) vcc = spv.constBool(false);
                else if (cond == 7u) vcc = spv.constBool(true);
                else {
                    u16 cmpOp = 0;
                    switch (cond) {
                        case 1: cmpOp = OpULessThan; break;
                        case 2: cmpOp = OpIEqual; break;
                        case 3: cmpOp = OpULessThanEqual; break;
                        case 4: cmpOp = OpUGreaterThan; break;
                        case 5: cmpOp = OpINotEqual; break;
                        case 6: cmpOp = OpUGreaterThanEqual; break;
                        default: break;
                    }
                    if (cmpOp != 0) {
                        SpvId au = lctx.bitcastF2U(spv, u32Ty, a);
                        SpvId bu = lctx.bitcastF2U(spv, u32Ty, b);
                        SpvId cmp = spv.allocId();
                        spv.emitBinary(cmpOp, boolTy, cmp, au, bu);
                        vcc = cmp;
                    }
                }
            } else {
                // GCN V_CMP_*_F32 low 4 bits:
                // 0=F, 1=LT, 2=EQ, 3=LE, 4=GT, 5=LG, 6=GE, 7=O,
                // 8=U, 9=NGE, 10=NLG, 11=NGT, 12=NLE, 13=NEQ, 14=NLT, 15=TRU
                const u32 cond4 = op & 0xFu;
                if (cond4 == 0u) {
                    vcc = spv.constBool(false);
                } else if (cond4 == 15u) {
                    vcc = spv.constBool(true);
                } else {
                    u16 cmpOp = 0;
                    switch (cond4) {
                        case 1:  cmpOp = OpFOrdLessThan; break;
                        case 2:  cmpOp = OpFOrdEqual; break;
                        case 3:  cmpOp = OpFOrdLessThanEqual; break;
                        case 4:  cmpOp = OpFOrdGreaterThan; break;
                        case 5:  cmpOp = OpFOrdNotEqual; break;
                        case 6:  cmpOp = OpFOrdGreaterThanEqual; break;
                        case 7:  cmpOp = OpOrdered; break;
                        case 8:  cmpOp = OpUnordered; break;
                        case 9:  cmpOp = OpFUnordLessThan; break;
                        case 10: cmpOp = OpFUnordEqual; break;
                        case 11: cmpOp = OpFUnordLessThanEqual; break;
                        case 12: cmpOp = OpFUnordGreaterThan; break;
                        case 13: cmpOp = OpFUnordNotEqual; break;
                        case 14: cmpOp = OpFUnordGreaterThanEqual; break;
                        default: break;
                    }
                    if (cmpOp != 0) {
                        SpvId cmp = spv.allocId();
                        spv.emitBinary(cmpOp, boolTy, cmp, a, b);
                        vcc = cmp;
                    }
                }
            }
        } else if (ins.encoding == "VOP3") {
            u32 vdst = ins.word0 & 15u;
            u32 vop3Op = (ins.word0 >> 17) & 0x1FFu;
            u32 absBits = (ins.word0 >> 8) & 0x7u;
            bool clampOut = (ins.word0 & (1u << 11)) != 0;
            u32 negBits = (ins.word1 >> 29) & 0x7u;
            auto applyMod = [&](SpvId x, u32 idx) -> SpvId {
                if (absBits & (1u << idx)) {
                    f32 fx = 0.0f;
                    if (lctx.fold && lctx.getConst(x, fx)) x = lctx.makeConstF32(spv, std::fabs(fx));
                    else {
                        SpvId t = spv.allocId();
                        spv.emitGlslExt(GlslFAbs, f32Ty, t, {x});
                        lctx.markRelaxed(spv, t);
                        x = t;
                    }
                }
                if (negBits & (1u << idx)) {
                    f32 fx = 0.0f;
                    if (lctx.fold && lctx.getConst(x, fx)) x = lctx.makeConstF32(spv, -fx);
                    else {
                        SpvId t = spv.allocId();
                        spv.emitUnary(OpFNegate, f32Ty, t, x);
                        lctx.markRelaxed(spv, t);
                        x = t;
                    }
                }
                return x;
            };
            SpvId rawA = resolveSrcF32(ins.word1 & 0x1FFu, 0, vgpr, sgpr, spv, lctx);
            SpvId rawB = resolveSrcF32((ins.word1 >> 9) & 0x1FFu, 0, vgpr, sgpr, spv, lctx);
            SpvId rawC = resolveSrcF32((ins.word1 >> 18) & 0x1FFu, 0, vgpr, sgpr, spv, lctx);
            SpvId a = rawA, b = rawB, c = rawC;
            const bool isFloatOp = (ins.mnemonic == "v_mad_f32" || ins.mnemonic == "v_fma_f32" ||
                                    ins.mnemonic == "v_mad_legacy_f32" || ins.mnemonic == "v_min3_f32" ||
                                    ins.mnemonic == "v_max3_f32" || ins.mnemonic == "v_med3_f32" ||
                                    vop3Op == 259u || vop3Op == 260u || vop3Op == 261u ||
                                    vop3Op == 263u || vop3Op == 264u || vop3Op == 271u || vop3Op == 272u);
            if (isFloatOp) {
                a = applyMod(rawA, 0);
                b = applyMod(rawB, 1);
                c = applyMod(rawC, 2);
            }
            f32 fa = 0.0f, fb = 0.0f;
            bool ca = lctx.getConst(a, fa), cb = lctx.getConst(b, fb);
            bool wroteFloat = false;
            SpvId floatRes = 0;
            if (ins.mnemonic == "v_mad_f32" || ins.mnemonic == "v_fma_f32" || ins.mnemonic == "v_mad_legacy_f32") {
                floatRes = emitFmaF32(spv, lctx, f32Ty, a, b, c, cZero);
                wroteFloat = true;
            } else if (ins.mnemonic == "v_mad_i32_i24" || ins.mnemonic == "v_mad_u32_u24") {
                SpvId prod = emitBitwiseF32(spv, lctx, OpIMul, f32Ty, u32Ty, rawA, rawB);
                vgpr[vdst] = emitBitwiseF32(spv, lctx, OpIAdd, f32Ty, u32Ty, prod, rawC);
            } else if (ins.mnemonic == "v_min3_f32") {
                floatRes = emitMinMax3F32(spv, lctx, f32Ty, false, a, b, c);
                wroteFloat = true;
            } else if (ins.mnemonic == "v_max3_f32") {
                floatRes = emitMinMax3F32(spv, lctx, f32Ty, true, a, b, c);
                wroteFloat = true;
            } else if (ins.mnemonic == "v_med3_f32") {
                SpvId lo1 = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, lo1, {a, b});
                SpvId hi1 = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, hi1, {a, b});
                SpvId hi2 = spv.allocId();
                spv.emitGlslExt(GlslFMin, f32Ty, hi2, {hi1, c});
                floatRes = spv.allocId();
                spv.emitGlslExt(GlslFMax, f32Ty, floatRes, {lo1, hi2});
                lctx.markRelaxed(spv, lo1);
                lctx.markRelaxed(spv, hi1);
                lctx.markRelaxed(spv, hi2);
                lctx.markRelaxed(spv, floatRes);
                wroteFloat = true;
            } else if (ins.mnemonic == "v_bfe_u32" || ins.mnemonic == "v_bfe_i32") {
                SpvId offU = lctx.bitcastF2U(spv, u32Ty, rawB);
                SpvId cntU = lctx.bitcastF2U(spv, u32Ty, rawC);
                SpvId mask31 = spv.constU32(31u);
                SpvId offM = spv.allocId();
                spv.emitBinary(OpBitwiseAnd, u32Ty, offM, offU, mask31);
                SpvId cntM = spv.allocId();
                spv.emitBinary(OpBitwiseAnd, u32Ty, cntM, cntU, mask31);
                SpvId maxCnt = spv.allocId();
                spv.emitBinary(OpISub, u32Ty, maxCnt, spv.constU32(32u), offM);
                SpvId safeCnt = spv.allocId();
                spv.emitGlslExt(GlslUMin, u32Ty, safeCnt, {cntM, maxCnt});
                if (ins.mnemonic == "v_bfe_u32") {
                    SpvId baseU = lctx.bitcastF2U(spv, u32Ty, rawA);
                    SpvId ru = spv.allocId();
                    spv.emitTernary(OpBitFieldUExtract, u32Ty, ru, baseU, offM, safeCnt);
                    vgpr[vdst] = lctx.bitcastU2F(spv, f32Ty, ru);
                } else {
                    SpvId baseI = lctx.bitcastF2I(spv, i32Ty, rawA);
                    SpvId ri = spv.allocId();
                    spv.emitTernary(OpBitFieldSExtract, i32Ty, ri, baseI, offM, safeCnt);
                    vgpr[vdst] = lctx.bitcastU2F(spv, f32Ty, ri);
                }
            } else if (vop3Op == 259u /*v_add_f32*/) {
                if (lctx.fold && ca && fa == 0.0f) floatRes = b;
                else if (lctx.fold && cb && fb == 0.0f) floatRes = a;
                else if (lctx.fold && ca && cb && std::isfinite(fa + fb)) floatRes = lctx.makeConstF32(spv, fa + fb);
                else {
                    floatRes = spv.allocId();
                    spv.emitBinary(OpFAdd, f32Ty, floatRes, a, b);
                    lctx.markRelaxed(spv, floatRes);
                }
                wroteFloat = true;
            } else if (vop3Op == 260u /*v_sub_f32*/) {
                if (lctx.fold && cb && fb == 0.0f) floatRes = a;
                else if (lctx.fold && a == b) floatRes = cZero;
                else if (lctx.fold && ca && cb && std::isfinite(fa - fb)) floatRes = lctx.makeConstF32(spv, fa - fb);
                else {
                    floatRes = spv.allocId();
                    spv.emitBinary(OpFSub, f32Ty, floatRes, a, b);
                    lctx.markRelaxed(spv, floatRes);
                }
                wroteFloat = true;
            } else if (vop3Op == 261u /*v_subrev_f32*/) {
                if (lctx.fold && ca && fa == 0.0f) floatRes = b;
                else if (lctx.fold && a == b) floatRes = cZero;
                else if (lctx.fold && ca && cb && std::isfinite(fb - fa)) floatRes = lctx.makeConstF32(spv, fb - fa);
                else {
                    floatRes = spv.allocId();
                    spv.emitBinary(OpFSub, f32Ty, floatRes, b, a);
                    lctx.markRelaxed(spv, floatRes);
                }
                wroteFloat = true;
            } else if (vop3Op == 263u /*v_mul_legacy_f32*/ || vop3Op == 264u /*v_mul_f32*/) {
                if (lctx.fold && ((ca && fa == 0.0f) || (cb && fb == 0.0f))) floatRes = cZero;
                else if (lctx.fold && ca && fa == 1.0f) floatRes = b;
                else if (lctx.fold && cb && fb == 1.0f) floatRes = a;
                else if (lctx.fold && ca && cb && std::isfinite(fa * fb)) floatRes = lctx.makeConstF32(spv, fa * fb);
                else {
                    floatRes = spv.allocId();
                    spv.emitBinary(OpFMul, f32Ty, floatRes, a, b);
                    lctx.markRelaxed(spv, floatRes);
                }
                wroteFloat = true;
            } else if (vop3Op == 271u /*v_min_f32*/) {
                if (lctx.fold && a == b) floatRes = a;
                else if (lctx.fold && ca && cb) floatRes = lctx.makeConstF32(spv, std::fmin(fa, fb));
                else {
                    floatRes = spv.allocId();
                    spv.emitGlslExt(GlslFMin, f32Ty, floatRes, {a, b});
                    lctx.markRelaxed(spv, floatRes);
                }
                wroteFloat = true;
            } else if (vop3Op == 272u /*v_max_f32*/) {
                if (lctx.fold && a == b) floatRes = a;
                else if (lctx.fold && ca && cb) floatRes = lctx.makeConstF32(spv, std::fmax(fa, fb));
                else {
                    floatRes = spv.allocId();
                    spv.emitGlslExt(GlslFMax, f32Ty, floatRes, {a, b});
                    lctx.markRelaxed(spv, floatRes);
                }
                wroteFloat = true;
            } else if (vop3Op == 286u /*v_bfm_b32*/) {
                vgpr[vdst] = emitBfmF32(spv, lctx, f32Ty, u32Ty, rawA, rawB);
            } else if (vop3Op == 278u /*v_lshrrev_b32*/) {
                vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftRightLogical, f32Ty, u32Ty, i32Ty, rawB, rawA);
            } else if (vop3Op == 280u /*v_ashrrev_i32*/) {
                vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftRightArithmetic, f32Ty, u32Ty, i32Ty, rawB, rawA);
            } else if (vop3Op == 282u /*v_lshlrev_b32*/) {
                vgpr[vdst] = emitShiftF32(spv, lctx, OpShiftLeftLogical, f32Ty, u32Ty, i32Ty, rawB, rawA);
            } else if (vop3Op == 290u /*v_bcnt_u32_b32 VOP2 promoted*/ || vop3Op == 360u /*v_bcnt_u32_b32*/) {
                vgpr[vdst] = emitBitCountAdd(rawA, rawB);
            } else if (vop3Op == 293u /*v_add_i32 VOP2 promoted*/) {
                vgpr[vdst] = emitBitwiseF32(spv, lctx, OpIAdd, f32Ty, u32Ty, rawA, rawB);
            } else if (vop3Op == 294u /*v_sub_i32 VOP2 promoted*/) {
                vgpr[vdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, rawA, rawB);
            } else if (vop3Op == 295u /*v_subrev_i32 VOP2 promoted*/) {
                vgpr[vdst] = emitBitwiseF32(spv, lctx, OpISub, f32Ty, u32Ty, rawB, rawA);
            } else if (vop3Op == 299u /*v_ldexp_f32 VOP2 promoted*/ || vop3Op == 367u /*v_ldexp_f32*/) {
                vgpr[vdst] = emitLdexp(rawA, rawB);
            } else if (vop3Op == 336u /*v_alignbit_b32*/) {
                SpvId s0u = lctx.bitcastF2U(spv, u32Ty, rawA);
                SpvId s1u = lctx.bitcastF2U(spv, u32Ty, rawB);
                SpvId shU = lctx.bitcastF2U(spv, u32Ty, rawC);
                SpvId mask31 = spv.constU32(31u);
                SpvId sh = spv.allocId();
                spv.emitBinary(OpBitwiseAnd, u32Ty, sh, shU, mask31);
                SpvId lo = spv.allocId();
                spv.emitBinary(OpShiftRightLogical, u32Ty, lo, s1u, sh);
                SpvId invRaw = spv.allocId();
                spv.emitBinary(OpISub, u32Ty, invRaw, spv.constU32(32u), sh);
                SpvId invSafe = spv.allocId();
                spv.emitBinary(OpBitwiseAnd, u32Ty, invSafe, invRaw, mask31);
                SpvId hiSh = spv.allocId();
                spv.emitBinary(OpShiftLeftLogical, u32Ty, hiSh, s0u, invSafe);
                SpvId isZero = spv.allocId();
                spv.emitBinary(OpIEqual, boolTy, isZero, sh, spv.constU32(0u));
                SpvId hi = spv.allocId();
                spv.emitSelect(u32Ty, hi, isZero, spv.constU32(0u), hiSh);
                SpvId res = spv.allocId();
                spv.emitBinary(OpBitwiseOr, u32Ty, res, lo, hi);
                vgpr[vdst] = lctx.bitcastU2F(spv, f32Ty, res);
            } else if (vop3Op == 349u /*v_sad_u32*/) {
                vgpr[vdst] = emitSadU32(rawA, rawB, rawC);
            } else if (vop3Op == 361u /*v_mul_lo_u32*/ || vop3Op == 363u /*v_mul_lo_i32*/) {
                vgpr[vdst] = emitBitwiseF32(spv, lctx, OpIMul, f32Ty, u32Ty, rawA, rawB);
            } else if (vop3Op == 362u /*v_mul_hi_u32*/) {
                vgpr[vdst] = emitMulExtended(false, true, rawA, rawB);
            } else if (vop3Op == 364u /*v_mul_hi_i32*/) {
                vgpr[vdst] = emitMulExtended(true, true, rawA, rawB);
            } else if (vop3Op == 441u /*v_ffbh_u32*/) {
                vgpr[vdst] = emitFfbhU32(rawA);
            } else if (vop3Op == 442u /*v_ffbl_b32*/) {
                vgpr[vdst] = emitFfblB32(rawA);
            }
            if (wroteFloat) {
                vgpr[vdst] = clampOut ? emitClamp01(spv, lctx, f32Ty, floatRes, cZero, cOne) : floatRes;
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
            lctx.clearBitcastCse();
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
    SpvId cNegHalf = lctx.makeConstF32(spv, -0.5f);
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
        // Derive deterministic UV from clip-space XY (flip V so row-0 top matches Vulkan negative-height viewport).
        SpvId ux = spv.allocId();
        spv.emitGlslExt(GlslFma, f32Ty, ux, {vgpr[0], cHalf, cHalf});
        SpvId uy = spv.allocId();
        spv.emitGlslExt(GlslFma, f32Ty, uy, {vgpr[1], cNegHalf, cHalf});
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

const std::vector<StarterShaderDesc>& starterShaderBank() {
    static constexpr u32 kVsPassthrough[] = {
        0xBF810000u, // s_endpgm
    };
    static constexpr u32 kVsMath[] = {
        0x06000301u, // v_add_f32 v0, v1, v1
        0x10020300u, // v_mul_f32 v1, v0, v1
        0xD0000000u | (320u << 17) | 2u, (256u << 18) | (257u << 9) | 256u, // v_mad_f32
        0xF80008CFu, 0x00000000u, // exp pos0 v0 done
        0xBF810000u,
    };
    static constexpr u32 kVsClipUv[] = {
        0x08000300u,              // v_sub_f32 v0, v0, v1
        0x1E020300u,              // v_min_f32 v1, v0, v1
        0x20040301u,              // v_max_f32 v2, v1, v1
        0x7C000000u | (0x0Eu << 17) | (1u << 9) | 256u, // v_cmp_nlt_f32 vcc, v0, v1
        0x00000500u,              // v_cndmask_b32 v0, v0, v2
        0xF80008CFu, 0x00000000u, // exp pos0 v0 done
        0xBF810000u,
    };
    static constexpr u32 kPsSolid[] = {
        0xF800080Fu, 0x00000000u, // exp mrt0 v0 done
        0xBF810000u,
    };
    static constexpr u32 kPsMathLit[] = {
        (3u << 25) | (2u << 17) | (1u << 9) | (256u + 0u), // v_add_f32 v2, v0, v1
        0x7E040200u | (40u << 9), // v_sqrt_f32 v2, s0
        0xBF840001u,              // s_cbranch_scc0 +1
        0xF800080Fu, 0x00000202u, // exp mrt0 v2 done
        0xBF810000u,
    };
    static constexpr u32 kPsTextured[] = {
        0xC8000000u,              // v_interp_p1_f32 v0, attr0.x
        0xF0800000u, 0x00000404u, // image_sample v4, v4, t#0
        0x06000301u,              // v_add_f32 v0, v1, v1
        0x7E044000u,              // v_fract_f32 v2, s0
        0xD0000000u | (340u << 17) | 1u, 0x00040200u, // v_med3_f32
        0xF800080Fu, 0x00000004u, // exp mrt0 v4 done
        0xBF810000u,
    };
    static constexpr u32 kPsTexturedFp16[] = {
        0xC8000000u,              // v_interp_p1_f32 v0, attr0.x
        0xF0800000u, 0x00000404u, // image_sample v4, v4, t#0
        (8u << 25) | (4u << 17) | (0u << 9) | 260u, // v_mul_f32 v4, v4, v0
        (31u << 25) | (5u << 17) | (1u << 9) | 261u,// v_mac_f32 v5, v5, v1
        0xF800080Fu, 0x00000004u, // exp mrt0 v4 done
        0xBF810000u,
    };
    static constexpr u32 kPsPostFp16[] = {
        0x7E000000u | (0u << 17) | (34u << 9) | 256u, // v_rcp_f32
        0x7E000000u | (1u << 17) | (37u << 9) | 257u, // v_exp_f32
        0x7E000000u | (2u << 17) | (38u << 9) | 258u, // v_log_f32
        0x7E000000u | (3u << 17) | (41u << 9) | 256u, // v_sin_f32
        0x7E000000u | (4u << 17) | (42u << 9) | 257u, // v_cos_f32
        0xF800080Fu, 0x00000000u, // exp mrt0 v0 done
        0xBF810000u,
    };
    static constexpr u32 kPsCullExtOps[] = {
        0xBE800000u | (4u << 16) | (52u << 8) | 0u, // s_abs_i32 s4, s0
        0x80000000u | (6u << 23) | (5u << 16) | (1u << 8) | 0u, // s_min_i32
        0x80000000u | (7u << 23) | (6u << 16) | (1u << 8) | 0u, // s_min_u32
        0x80000000u | (8u << 23) | (7u << 16) | (1u << 8) | 0u, // s_max_i32
        0x80000000u | (9u << 23) | (8u << 16) | (1u << 8) | 0u, // s_max_u32
        0x85020100u,              // s_cselect_b32 s2, s0, s1
        0x7E000000u | (2u << 17) | (57u << 9) | 256u, // v_ffbh_u32 v2, v0
        0x7E000000u | (3u << 17) | (58u << 9) | 256u, // v_ffbl_b32 v3, v0
        0xD0000000u | (349u << 17) | 4u, (258u << 18) | (257u << 9) | 256u, // v_sad_u32
        0x7C000000u | (0x0Eu << 17) | (1u << 9) | 256u, // v_cmp_nlt_f32
        0x7C000000u | (0x09u << 17) | (1u << 9) | 256u, // v_cmp_nge_f32
        0x7C000000u | (0x0Cu << 17) | (1u << 9) | 256u, // v_cmp_nle_f32
        0x7C000000u | (0x0Bu << 17) | (1u << 9) | 256u, // v_cmp_ngt_f32
        0xF800080Fu, 0x00000004u, // exp mrt0 v4 done
        0xBF810000u,
    };
    static constexpr u32 kCsBarrier[] = {
        0xBF8A0000u, // s_barrier
        0xBF810000u, // s_endpgm
    };
    static constexpr u32 kCsLdsMubuf[] = {
        0xD8000000u, 0x00000000u, // DS
        0xE0000000u, 0x00000100u, // MUBUF
        0xBF8A0000u,              // s_barrier
        0xBF810000u,              // s_endpgm
    };
    static constexpr u32 kCsCullBits[] = {
        0xE0000000u, 0x00000100u, // MUBUF
        0x7E000000u | (2u << 17) | (57u << 9) | 256u, // v_ffbh_u32
        0x7E000000u | (3u << 17) | (58u << 9) | 256u, // v_ffbl_b32
        0xD0000000u | (349u << 17) | 4u, (258u << 18) | (257u << 9) | 256u, // v_sad_u32
        0x80000000u | (7u << 23) | (5u << 16) | (1u << 8) | 0u, // s_min_u32
        0x80000000u | (9u << 23) | (6u << 16) | (1u << 8) | 0u, // s_max_u32
        0xBF8A0000u,              // s_barrier
        0xBF810000u,              // s_endpgm
    };
    // --- Expanded loading-screen, UI, sprite, lighting, post-FX & compute bank (16 additional shaders -> 28 total) ---
    static constexpr u32 kVsFullscreenQuad[] = {
        (8u << 25) | (0u << 17) | (0u << 9) | 244u,  // v_mul_f32 v0, 2.0, v0
        (4u << 25) | (0u << 17) | (0u << 9) | 242u,  // v_sub_f32 v0, 1.0, v0
        0xF80008CFu, 0x00000000u,                    // exp pos0 v0 done
        0xBF810000u,
    };
    static constexpr u32 kVsUiSprite[] = {
        (3u << 25) | (0u << 17) | (0u << 9) | 257u,  // v_add_f32 v0, v1, v0
        (3u << 25) | (1u << 17) | (1u << 9) | 258u,  // v_add_f32 v1, v2, v1
        0xF80008CFu, 0x00000000u,
        0xBF810000u,
    };
    static constexpr u32 kVsShadowDepth[] = {
        (8u << 25) | (2u << 17) | (2u << 9) | 240u,  // v_mul_f32 v2, 0.5, v2
        0xF80008CFu, 0x00000000u,
        0xBF810000u,
    };
    static constexpr u32 kVsGouraud[] = {
        (8u << 25) | (4u << 17) | (0u << 9) | 260u,  // v_mul_f32 v4, v4, v0
        (8u << 25) | (5u << 17) | (1u << 9) | 261u,
        (8u << 25) | (6u << 17) | (2u << 9) | 262u,
        0xF80008CFu, 0x00000000u,
        0xF8000A0Fu, 0x00000004u,                    // exp param0 v4
        0xBF810000u,
    };
    static constexpr u32 kPsUiAlphaTint[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,                    // image_sample v4
        (8u << 25) | (4u << 17) | (0u << 9) | 260u,
        (8u << 25) | (5u << 17) | (1u << 9) | 261u,
        (8u << 25) | (6u << 17) | (2u << 9) | 262u,
        (8u << 25) | (7u << 17) | (3u << 9) | 263u,
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    static constexpr u32 kPsUiSolidFade[] = {
        (8u << 25) | (3u << 17) | (3u << 9) | 240u,  // alpha * 0.5
        0xF800080Fu, 0x00000000u,
        0xBF810000u,
    };
    static constexpr u32 kPsSplashVignette[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        (8u << 25) | (0u << 17) | (4u << 9) | 260u,
        (8u << 25) | (1u << 17) | (5u << 9) | 261u,
        (3u << 25) | (0u << 17) | (0u << 9) | 257u,
        0x7E000000u | (0u << 17) | (40u << 9) | 256u, // v_sqrt_f32
        (5u << 25) | (0u << 17) | (0u << 9) | 242u,   // 1.0 - r
        0xF800080Fu, 0x00000000u,
        0xBF810000u,
    };
    static constexpr u32 kPsAdditiveGlow[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        (3u << 25) | (4u << 17) | (0u << 9) | 260u,
        (3u << 25) | (5u << 17) | (1u << 9) | 261u,
        (3u << 25) | (6u << 17) | (2u << 9) | 262u,
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    static constexpr u32 kPsGammaRamp[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        0x7E000000u | (4u << 17) | (40u << 9) | 260u, // sqrt(r)
        0x7E000000u | (5u << 17) | (40u << 9) | 261u, // sqrt(g)
        0x7E000000u | (6u << 17) | (40u << 9) | 262u, // sqrt(b)
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    static constexpr u32 kPsAlphaCutout[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        0x7C000000u | (0x04u << 17) | (7u << 9) | 240u, // v_cmp_gt_f32 vcc, 0.5, alpha
        0x00000E04u,                                     // v_cndmask_b32
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    static constexpr u32 kPsLambertDiffuse[] = {
        (8u << 25) | (0u << 17) | (0u << 9) | 256u,
        (16u << 25) | (0u << 17) | (0u << 9) | 128u, // v_max_f32(..., 0)
        (31u << 25) | (1u << 17) | (0u << 9) | 257u,
        (31u << 25) | (2u << 17) | (0u << 9) | 258u,
        0xF800080Fu, 0x00000000u,
        0xBF810000u,
    };
    static constexpr u32 kPsBlinnPhong[] = {
        (3u << 25) | (0u << 17) | (0u << 9) | 257u,
        0x7E000000u | (0u << 17) | (39u << 9) | 256u, // v_rsq_f32
        (8u << 25) | (1u << 17) | (0u << 9) | 257u,
        (8u << 25) | (1u << 17) | (1u << 9) | 257u,
        (8u << 25) | (1u << 17) | (1u << 9) | 257u,
        (3u << 25) | (2u << 17) | (1u << 9) | 258u,
        0xF800080Fu, 0x00000000u,
        0xBF810000u,
    };
    static constexpr u32 kPsFogBlend[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        (15u << 25) | (0u << 17) | (0u << 9) | 242u, // v_min_f32
        (16u << 25) | (0u << 17) | (0u << 9) | 128u, // v_max_f32
        (31u << 25) | (4u << 17) | (0u << 9) | 240u,
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    static constexpr u32 kPsToneMap[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        (3u << 25) | (0u << 17) | (4u << 9) | 242u,   // r + 1.0
        0x7E000000u | (0u << 17) | (34u << 9) | 256u, // 1 / (r + 1)
        (8u << 25) | (4u << 17) | (0u << 9) | 260u,   // r / (r + 1) Reinhard
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    static constexpr u32 kPsNormalUnpack[] = {
        0xC8000000u,
        0xF0800000u, 0x00000404u,
        (8u << 25) | (4u << 17) | (4u << 9) | 244u,   // * 2.0
        (4u << 25) | (4u << 17) | (4u << 9) | 242u,   // - 1.0
        (8u << 25) | (5u << 17) | (5u << 9) | 244u,
        (4u << 25) | (5u << 17) | (5u << 9) | 242u,
        0xF800080Fu, 0x00000004u,
        0xBF810000u,
    };
    static constexpr u32 kCsBlurDownsample[] = {
        0xE0000000u, 0x00000100u,
        (3u << 25) | (0u << 17) | (0u << 9) | 257u,
        (8u << 25) | (0u << 17) | (0u << 9) | 240u,
        0xBF810000u,
    };

    static const std::vector<StarterShaderDesc> kBank = {
        {"vs_passthrough",     SpvStage::Vertex,    false, kVsPassthrough,     sizeof(kVsPassthrough) / 4},
        {"vs_math_xform",      SpvStage::Vertex,    false, kVsMath,            sizeof(kVsMath) / 4},
        {"vs_clip_uv",         SpvStage::Vertex,    false, kVsClipUv,          sizeof(kVsClipUv) / 4},
        {"vs_fullscreen_quad", SpvStage::Vertex,    false, kVsFullscreenQuad,  sizeof(kVsFullscreenQuad) / 4},
        {"vs_ui_sprite",       SpvStage::Vertex,    false, kVsUiSprite,        sizeof(kVsUiSprite) / 4},
        {"vs_shadow_depth",    SpvStage::Vertex,    false, kVsShadowDepth,     sizeof(kVsShadowDepth) / 4},
        {"vs_gouraud",         SpvStage::Vertex,    false, kVsGouraud,         sizeof(kVsGouraud) / 4},
        {"ps_solid",           SpvStage::Fragment,  false, kPsSolid,           sizeof(kPsSolid) / 4},
        {"ps_math_lit",        SpvStage::Fragment,  false, kPsMathLit,         sizeof(kPsMathLit) / 4},
        {"ps_textured",        SpvStage::Fragment,  false, kPsTextured,        sizeof(kPsTextured) / 4},
        {"ps_textured_fp16",   SpvStage::Fragment,  true,  kPsTexturedFp16,    sizeof(kPsTexturedFp16) / 4},
        {"ps_post_fp16",       SpvStage::Fragment,  true,  kPsPostFp16,        sizeof(kPsPostFp16) / 4},
        {"ps_cull_extops",     SpvStage::Fragment,  false, kPsCullExtOps,      sizeof(kPsCullExtOps) / 4},
        {"ps_ui_alpha_tint",   SpvStage::Fragment,  true,  kPsUiAlphaTint,     sizeof(kPsUiAlphaTint) / 4},
        {"ps_ui_solid_fade",   SpvStage::Fragment,  true,  kPsUiSolidFade,     sizeof(kPsUiSolidFade) / 4},
        {"ps_splash_vignette", SpvStage::Fragment,  true,  kPsSplashVignette,  sizeof(kPsSplashVignette) / 4},
        {"ps_additive_glow",   SpvStage::Fragment,  true,  kPsAdditiveGlow,    sizeof(kPsAdditiveGlow) / 4},
        {"ps_gamma_ramp",      SpvStage::Fragment,  true,  kPsGammaRamp,       sizeof(kPsGammaRamp) / 4},
        {"ps_alpha_cutout",    SpvStage::Fragment,  true,  kPsAlphaCutout,     sizeof(kPsAlphaCutout) / 4},
        {"ps_lambert_diffuse", SpvStage::Fragment,  true,  kPsLambertDiffuse,  sizeof(kPsLambertDiffuse) / 4},
        {"ps_blinn_phong",     SpvStage::Fragment,  true,  kPsBlinnPhong,      sizeof(kPsBlinnPhong) / 4},
        {"ps_fog_blend",       SpvStage::Fragment,  true,  kPsFogBlend,        sizeof(kPsFogBlend) / 4},
        {"ps_tone_map",        SpvStage::Fragment,  true,  kPsToneMap,         sizeof(kPsToneMap) / 4},
        {"ps_normal_unpack",   SpvStage::Fragment,  false, kPsNormalUnpack,    sizeof(kPsNormalUnpack) / 4},
        {"cs_barrier",         SpvStage::GLCompute, false, kCsBarrier,         sizeof(kCsBarrier) / 4},
        {"cs_lds_mubuf",       SpvStage::GLCompute, false, kCsLdsMubuf,        sizeof(kCsLdsMubuf) / 4},
        {"cs_cull_bits",       SpvStage::GLCompute, false, kCsCullBits,        sizeof(kCsCullBits) / 4},
        {"cs_blur_downsample", SpvStage::GLCompute, false, kCsBlurDownsample,  sizeof(kCsBlurDownsample) / 4},
    };
    return kBank;
}

std::vector<CompiledSpirvShader> compileStarterShaderBank(bool relaxedFrag) {
    const auto& bank = starterShaderBank();
    std::vector<CompiledSpirvShader> out;
    out.reserve(bank.size());
    for (const auto& desc : bank) {
        ShaderCompileOptions opts;
        opts.foldConstants = true;
        opts.relaxedPrecision = (desc.stage == SpvStage::Fragment) && (relaxedFrag && desc.preferRelaxed);
        out.push_back(compileGcnToSpirv(
            reinterpret_cast<const u8*>(desc.words),
            desc.wordCount * sizeof(u32),
            desc.stage,
            512,
            opts));
    }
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
    dirty_ = false;
    return true;
}

bool PersistentShaderCache::saveToFile(const std::string& path) const {
    if (path.empty()) return false;
    const std::string tmpPath = path + ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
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
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::error_code rmEc;
            std::filesystem::remove(tmpPath, rmEc);
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        return false;
    }
    dirty_ = false;
    return true;
}

bool PersistentShaderCache::saveIfDirty(const std::string& path) const {
    if (!dirty_ || entries_.empty()) return true;
    return saveToFile(path);
}

const CompiledSpirvShader* PersistentShaderCache::find(u64 contentHash, SpvStage stage) const {
    auto it = entries_.find(stageKey(contentHash, stage));
    return it == entries_.end() ? nullptr : &it->second;
}

void PersistentShaderCache::insert(CompiledSpirvShader shader) {
    if (!shader.valid) return;
    entries_[stageKey(shader.contentHash, shader.stage)] = std::move(shader);
    dirty_ = true;
}

} // namespace gunther::shader
