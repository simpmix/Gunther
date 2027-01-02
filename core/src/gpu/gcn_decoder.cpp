#include "gunther/gpu/gcn_decoder.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/endian.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace gunther {

namespace {

const char* sop2Name(u32 op) {
    switch (op) {
        case 0: return "s_add_u32";
        case 1: return "s_sub_u32";
        case 2: return "s_add_i32";
        case 3: return "s_sub_i32";
        case 6: return "s_min_i32";
        case 7: return "s_min_u32";
        case 8: return "s_max_i32";
        case 9: return "s_max_u32";
        case 10: return "s_cselect_b32";
        case 14: return "s_and_b32";
        case 15: return "s_and_b64";
        case 16: return "s_or_b32";
        case 17: return "s_or_b64";
        case 18: return "s_xor_b32";
        case 30: return "s_lshl_b32";
        case 32: return "s_lshr_b32";
        case 34: return "s_ashr_i32";
        case 38: return "s_mul_i32";
        default: return "s_sop2_op";
    }
}

const char* sop1Name(u32 op) {
    switch (op) {
        case 3: return "s_mov_b32";
        case 4: return "s_mov_b64";
        case 7: return "s_not_b32";
        case 11: return "s_brev_b32";
        case 15: return "s_bcnt1_i32_b32";
        case 19: return "s_ff1_i32_b32";
        case 28: return "s_wqm_b64";
        case 32: return "s_swappc_b64";
        case 33: return "s_setpc_b64";
        case 36: return "s_and_saveexec_b64";
        case 52: return "s_abs_i32";
        default: return "s_sop1_op";
    }
}

const char* soppName(u32 op) {
    switch (op) {
        case 0: return "s_nop";
        case 1: return "s_endpgm";
        case 2: return "s_branch";
        case 4: return "s_cbranch_scc0";
        case 5: return "s_cbranch_scc1";
        case 6: return "s_cbranch_vccz";
        case 7: return "s_cbranch_vccnz";
        case 8: return "s_cbranch_execz";
        case 9: return "s_cbranch_execnz";
        case 10: return "s_barrier";
        case 12: return "s_waitcnt";
        default: return "s_sopp_op";
    }
}

const char* vop2Name(u32 op) {
    switch (op) {
        case 0: return "v_cndmask_b32";
        case 3: return "v_add_f32";
        case 4: return "v_sub_f32";
        case 5: return "v_subrev_f32";
        case 6: return "v_mac_legacy_f32";
        case 7: return "v_mul_legacy_f32";
        case 8: return "v_mul_f32";
        case 9: return "v_mul_i32_i24";
        case 11: return "v_mul_u32_u24";
        case 13: return "v_min_legacy_f32";
        case 14: return "v_max_legacy_f32";
        case 15: return "v_min_f32";
        case 16: return "v_max_f32";
        case 17: return "v_min_i32";
        case 18: return "v_max_i32";
        case 19: return "v_min_u32";
        case 20: return "v_max_u32";
        case 21: return "v_lshr_b32";
        case 22: return "v_lshrrev_b32";
        case 23: return "v_ashr_i32";
        case 24: return "v_ashrrev_i32";
        case 25: return "v_lshl_b32";
        case 26: return "v_lshlrev_b32";
        case 27: return "v_and_b32";
        case 28: return "v_or_b32";
        case 29: return "v_xor_b32";
        case 30: return "v_bfm_b32";
        case 31: return "v_mac_f32";
        case 32: return "v_madmk_f32";
        case 33: return "v_madak_f32";
        case 34: return "v_bcnt_u32_b32";
        case 37: return "v_add_i32";
        case 38: return "v_sub_i32";
        case 39: return "v_subrev_i32";
        case 43: return "v_ldexp_f32";
        default: return "v_vop2_op";
    }
}

const char* vop1Name(u32 op) {
    switch (op) {
        case 0: return "v_nop";
        case 1: return "v_mov_b32";
        case 5: return "v_cvt_f32_i32";
        case 6: return "v_cvt_f32_u32";
        case 7: return "v_cvt_u32_f32";
        case 8: return "v_cvt_i32_f32";
        case 17: return "v_cvt_f32_ubyte0";
        case 18: return "v_cvt_f32_ubyte1";
        case 19: return "v_cvt_f32_ubyte2";
        case 20: return "v_cvt_f32_ubyte3";
        case 32: return "v_fract_f32";
        case 33: return "v_trunc_f32";
        case 34: return "v_rcp_f32";
        case 35: return "v_rndne_f32";
        case 36: return "v_floor_f32";
        case 37: return "v_exp_f32";
        case 38: return "v_log_f32";
        case 39: return "v_rsq_f32";
        case 40: return "v_sqrt_f32";
        case 41: return "v_sin_f32";
        case 42: return "v_cos_f32";
        case 43: return "v_ceil_f32";
        case 45: return "v_not_b32";
        case 46: return "v_bfrev_b32";
        case 47: return "v_rsq_f32";
        case 51: return "v_sqrt_f32";
        case 53: return "v_sin_f32";
        case 54: return "v_cos_f32";
        case 55: return "v_not_b32";
        case 56: return "v_bfrev_b32";
        case 57: return "v_ffbh_u32";
        case 58: return "v_ffbl_b32";
        default: return "v_vop1_op";
    }
}

const char* vopcName(u32 op) {
    static constexpr const char* kF32Names[16] = {
        "v_cmp_f_f32",   "v_cmp_lt_f32",  "v_cmp_eq_f32",  "v_cmp_le_f32",
        "v_cmp_gt_f32",  "v_cmp_lg_f32",  "v_cmp_ge_f32",  "v_cmp_o_f32",
        "v_cmp_u_f32",   "v_cmp_nge_f32", "v_cmp_nlg_f32", "v_cmp_ngt_f32",
        "v_cmp_nle_f32", "v_cmp_neq_f32", "v_cmp_nlt_f32", "v_cmp_tru_f32",
    };
    static constexpr const char* kI32Names[8] = {
        "v_cmp_f_i32",  "v_cmp_lt_i32", "v_cmp_eq_i32", "v_cmp_le_i32",
        "v_cmp_gt_i32", "v_cmp_lg_i32", "v_cmp_ge_i32", "v_cmp_t_i32",
    };
    static constexpr const char* kU32Names[8] = {
        "v_cmp_f_u32",  "v_cmp_lt_u32", "v_cmp_eq_u32", "v_cmp_le_u32",
        "v_cmp_gt_u32", "v_cmp_lg_u32", "v_cmp_ge_u32", "v_cmp_t_u32",
    };
    if ((op >= 0x80u && op <= 0x8Fu) || (op >= 0xA0u && op <= 0xAFu)) return kI32Names[op & 7u];
    if ((op >= 0xC0u && op <= 0xCFu) || (op >= 0xE0u && op <= 0xEFu)) return kU32Names[op & 7u];
    if (op <= 0x3Fu) return kF32Names[op & 0xFu];
    return "v_cmp_op";
}

const char* mimgName(u32 op) {
    switch (op) {
        case 0: return "image_load";
        case 8: return "image_store";
        case 32: return "image_sample";
        case 33: return "image_sample_cl";
        case 35: return "image_sample_l";
        case 36: return "image_sample_b";
        case 37: return "image_sample_lz";
        case 40: return "image_sample_c";
        default: return "image_sample_op";
    }
}

const char* vintrpName(u32 op) {
    switch (op) {
        case 0: return "v_interp_p1_f32";
        case 1: return "v_interp_p2_f32";
        case 2: return "v_interp_mov_f32";
        default: return "v_interp_op";
    }
}

bool srcUsesLiteral(u32 src) {
    return src == 255u;
}

const char* sopcName(u32 op) {
    switch (op) {
        case 0: return "s_cmp_eq_i32";
        case 1: return "s_cmp_lg_i32";
        case 2: return "s_cmp_gt_i32";
        case 3: return "s_cmp_ge_i32";
        case 4: return "s_cmp_lt_i32";
        case 5: return "s_cmp_le_i32";
        case 6: return "s_cmp_eq_u32";
        case 7: return "s_cmp_lg_u32";
        case 8: return "s_cmp_gt_u32";
        case 9: return "s_cmp_ge_u32";
        case 10: return "s_cmp_lt_u32";
        case 11: return "s_cmp_le_u32";
        default: return "s_sopc_op";
    }
}

const char* vop3Name(u32 op) {
    if (op >= 256u && op < 320u) return vop2Name(op - 256u);
    switch (op) {
        case 320: return "v_mad_f32";
        case 321: return "v_mad_i32_i24";
        case 322: return "v_mad_u32_u24";
        case 324: return "v_fma_f32";
        case 325: return "v_fma_f64";
        case 330: return "v_min3_f32";
        case 331: return "v_max3_f32";
        case 334: return "v_bfe_u32";
        case 335: return "v_bfe_i32";
        case 336: return "v_alignbit_b32";
        case 340: return "v_med3_f32";
        case 342: return "v_mad_legacy_f32";
        case 349: return "v_sad_u32";
        case 360: return "v_bcnt_u32_b32";
        case 361: return "v_mul_lo_u32";
        case 362: return "v_mul_hi_u32";
        case 363: return "v_mul_lo_i32";
        case 364: return "v_mul_hi_i32";
        case 367: return "v_ldexp_f32";
        case 441: return "v_ffbh_u32";
        case 442: return "v_ffbl_b32";
        default: return "v_vop3_op";
    }
}

struct ShaderCacheEntry {
    std::vector<u8> code;
    std::size_t maxInstructions = 0;
    GcnShaderSummary summary;
    std::string glsl;
};
std::mutex g_shaderCacheMutex;
std::unordered_map<u64, ShaderCacheEntry> g_shaderCache;

bool cacheEntryMatches(const ShaderCacheEntry& e, const u8* code, std::size_t sizeBytes, std::size_t maxInstructions) {
    return e.maxInstructions == maxInstructions &&
           e.code.size() == sizeBytes &&
           std::memcmp(e.code.data(), code, sizeBytes) == 0;
}

} // namespace

GcnShaderSummary analyzeGcnShader(const u8* code, std::size_t sizeBytes, std::size_t maxInstructions) {
    if (!code || sizeBytes < 4) {
        GcnShaderSummary empty;
        empty.totalBytes = sizeBytes;
        return empty;
    }
    const u64 cacheKey = fnv1a64(code, sizeBytes) ^ (static_cast<u64>(maxInstructions) << 32) ^ static_cast<u64>(sizeBytes);
    {
        std::lock_guard<std::mutex> lock(g_shaderCacheMutex);
        auto it = g_shaderCache.find(cacheKey);
        if (it != g_shaderCache.end() && cacheEntryMatches(it->second, code, sizeBytes, maxInstructions)) {
            return it->second.summary;
        }
    }

    GcnShaderSummary summary;
    summary.totalBytes = sizeBytes;

    std::size_t pos = 0;
    char buf[128];

    while (pos + 4 <= sizeBytes && summary.instructionCount < maxInstructions) {
        u32 w0 = readLE32(code + pos);
        GcnInstructionInfo info;
        info.offsetBytes = static_cast<u32>(pos);
        info.word0 = w0;
        info.sizeBytes = 4;

        if ((w0 & 0xFF800000u) == 0xBF800000u) {
            // SOPP: [22:16] op, [15:0] simm16
            u32 op = (w0 >> 16) & 0x7Fu;
            i16 simm = static_cast<i16>(w0 & 0xFFFFu);
            info.encoding = "SOPP";
            info.mnemonic = soppName(op);
            std::snprintf(buf, sizeof(buf), "%s %d", info.mnemonic.c_str(), simm);
            info.disassembly = buf;
            if (op == 1) summary.hasEndPgm = true;
            if (op >= 2 && op <= 9) summary.branches++;
        } else if ((w0 & 0xFF800000u) == 0xBF000000u) {
            // SOPC: [22:16] op, [15:8] ssrc1, [7:0] ssrc0
            u32 op = (w0 >> 16) & 0x7Fu;
            u32 ssrc1 = (w0 >> 8) & 0xFFu;
            u32 ssrc0 = w0 & 0xFFu;
            if ((srcUsesLiteral(ssrc0) || srcUsesLiteral(ssrc1)) && pos + 8 <= sizeBytes) {
                info.word1 = readLE32(code + pos + 4);
                info.sizeBytes = 8;
            }
            info.encoding = "SOPC";
            info.mnemonic = sopcName(op);
            std::snprintf(buf, sizeof(buf), "%s src(%u), src(%u)", info.mnemonic.c_str(), ssrc0, ssrc1);
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xFF800000u) == 0xBE800000u) {
            // SOP1: [22:16] sdst, [15:8] op, [7:0] ssrc0
            u32 sdst = (w0 >> 16) & 0x7Fu;
            u32 op = (w0 >> 8) & 0xFFu;
            u32 ssrc0 = w0 & 0xFFu;
            if (srcUsesLiteral(ssrc0) && pos + 8 <= sizeBytes) {
                info.word1 = readLE32(code + pos + 4);
                info.sizeBytes = 8;
            }
            info.encoding = "SOP1";
            info.mnemonic = sop1Name(op);
            if (sdst < 104) summary.maxSgpr = std::max(summary.maxSgpr, sdst);
            if (info.sizeBytes == 8) {
                std::snprintf(buf, sizeof(buf), "%s s%u, 0x%08x", info.mnemonic.c_str(), sdst, info.word1);
            } else {
                std::snprintf(buf, sizeof(buf), "%s s%u, src(%u)", info.mnemonic.c_str(), sdst, ssrc0);
            }
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xF0000000u) == 0xB0000000u) {
            // SOPK
            u32 op = (w0 >> 23) & 0x1Fu;
            u32 sdst = (w0 >> 16) & 0x7Fu;
            i16 simm = static_cast<i16>(w0 & 0xFFFFu);
            if (op == 21u && pos + 8 <= sizeBytes) {
                info.word1 = readLE32(code + pos + 4);
                info.sizeBytes = 8;
            }
            info.encoding = "SOPK";
            info.mnemonic = (op == 0) ? "s_movk_i32" : (op == 21u) ? "s_setreg_imm32_b32" : "s_sopk_op";
            if (sdst < 104) summary.maxSgpr = std::max(summary.maxSgpr, sdst);
            std::snprintf(buf, sizeof(buf), "%s s%u, %d", info.mnemonic.c_str(), sdst, simm);
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xF8000000u) == 0xC0000000u) {
            // SMRD (scalar memory read)
            u32 op = (w0 >> 22) & 0x1Fu;
            u32 sdst = (w0 >> 15) & 0x7Fu;
            u32 sbase = (w0 >> 9) & 0x3Fu;
            u32 off = w0 & 0xFFu;
            info.encoding = "SMRD";
            info.mnemonic = (op == 8) ? "s_buffer_load_dword" : (op == 9) ? "s_buffer_load_dwordx2" : "s_load_dword";
            if (sdst < 104) summary.maxSgpr = std::max(summary.maxSgpr, sdst);
            std::snprintf(buf, sizeof(buf), "%s s%u, s[%u:%u], 0x%x", info.mnemonic.c_str(), sdst, sbase * 2, sbase * 2 + 1, off);
            info.disassembly = buf;
            summary.memOps++;
        } else if ((w0 & 0xE0000000u) == 0x80000000u || (w0 & 0xF0000000u) == 0xA0000000u) {
            // Full SOP2 range: 0x80..0xAF
            u32 op = (w0 >> 23) & 0x7Fu;
            u32 sdst = (w0 >> 16) & 0x7Fu;
            u32 ssrc1 = (w0 >> 8) & 0xFFu;
            u32 ssrc0 = w0 & 0xFFu;
            if ((srcUsesLiteral(ssrc0) || srcUsesLiteral(ssrc1)) && pos + 8 <= sizeBytes) {
                info.word1 = readLE32(code + pos + 4);
                info.sizeBytes = 8;
            }
            info.encoding = "SOP2";
            info.mnemonic = sop2Name(op);
            if (sdst < 104) summary.maxSgpr = std::max(summary.maxSgpr, sdst);
            std::snprintf(buf, sizeof(buf), "%s s%u, src(%u), src(%u)", info.mnemonic.c_str(), sdst, ssrc0, ssrc1);
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xFE000000u) == 0x7E000000u) {
            // VOP1
            u32 vdst = (w0 >> 17) & 0xFFu;
            u32 op = (w0 >> 9) & 0xFFu;
            u32 src0 = w0 & 0x1FFu;
            if ((srcUsesLiteral(src0) || op == 32u || op == 33u) && pos + 8 <= sizeBytes) {
                info.word1 = readLE32(code + pos + 4);
                info.sizeBytes = 8;
            }
            info.encoding = "VOP1";
            info.mnemonic = vop1Name(op);
            summary.maxVgpr = std::max(summary.maxVgpr, vdst);
            std::snprintf(buf, sizeof(buf), "%s v%u, src(%u)", info.mnemonic.c_str(), vdst, src0);
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xFE000000u) == 0x7C000000u) {
            // VOPC
            u32 op = (w0 >> 17) & 0xFFu;
            u32 vsrc1 = (w0 >> 9) & 0xFFu;
            u32 src0 = w0 & 0x1FFu;
            if ((srcUsesLiteral(src0) || op == 32u || op == 33u) && pos + 8 <= sizeBytes) {
                info.word1 = readLE32(code + pos + 4);
                info.sizeBytes = 8;
            }
            info.encoding = "VOPC";
            info.mnemonic = vopcName(op);
            summary.maxVgpr = std::max(summary.maxVgpr, vsrc1);
            std::snprintf(buf, sizeof(buf), "%s vcc, src(%u), v%u", info.mnemonic.c_str(), src0, vsrc1);
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xFC000000u) == 0xF8000000u && pos + 8 <= sizeBytes) {
            // EXP (export to render target / position / param)
            info.word1 = readLE32(code + pos + 4);
            info.sizeBytes = 8;
            u32 target = (w0 >> 4) & 0x3Fu;
            u32 en = w0 & 0xFu;
            u32 vsrc0 = info.word1 & 0xFFu;
            u32 done = (w0 >> 11) & 1u;
            info.encoding = "EXP";
            info.mnemonic = "exp";
            summary.maxVgpr = std::max(summary.maxVgpr, vsrc0);
            std::snprintf(buf, sizeof(buf), "exp tgt=%u en=0x%x v%u%s", target, en, vsrc0, done ? " done" : "");
            info.disassembly = buf;
            summary.exportCount++;
        } else if ((w0 & 0xFC000000u) == 0xD0000000u && pos + 8 <= sizeBytes) {
            // VOP3 (64-bit)
            info.word1 = readLE32(code + pos + 4);
            info.sizeBytes = 8;
            u32 vdst = w0 & 0xFFu;
            u32 op = (w0 >> 17) & 0x1FFu;
            info.encoding = "VOP3";
            info.mnemonic = vop3Name(op);
            summary.maxVgpr = std::max(summary.maxVgpr, vdst);
            u32 s0 = info.word1 & 0x1FFu;
            u32 s1 = (info.word1 >> 9) & 0x1FFu;
            u32 s2 = (info.word1 >> 18) & 0x1FFu;
            std::snprintf(buf, sizeof(buf), "%s v%u, src(%u), src(%u), src(%u)",
                          info.mnemonic.c_str(), vdst, s0, s1, s2);
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xFC000000u) == 0xF0000000u && pos + 8 <= sizeBytes) {
            // MIMG (image load/store/sample, 64-bit)
            info.word1 = readLE32(code + pos + 4);
            info.sizeBytes = 8;
            u32 op = (w0 >> 18) & 0x7Fu;
            u32 vdata = (info.word1 >> 8) & 0xFFu;
            u32 vaddr = info.word1 & 0xFFu;
            u32 srsrc = (info.word1 >> 16) & 0x1Fu;
            info.encoding = "MIMG";
            info.mnemonic = mimgName(op);
            summary.maxVgpr = std::max({summary.maxVgpr, vdata, vaddr});
            summary.maxSgpr = std::max(summary.maxSgpr, srsrc * 4u);
            std::snprintf(buf, sizeof(buf), "%s v%u, v%u, t#%u", info.mnemonic.c_str(), vdata, vaddr, srsrc);
            info.disassembly = buf;
            summary.memOps++;
        } else if ((w0 & 0xFC000000u) == 0xE8000000u && pos + 8 <= sizeBytes) {
            // MTBUF (typed buffer load/store, 64-bit)
            info.word1 = readLE32(code + pos + 4);
            info.sizeBytes = 8;
            u32 op = (w0 >> 16) & 0x7u;
            u32 vdata = (info.word1 >> 8) & 0xFFu;
            info.encoding = "MTBUF";
            info.mnemonic = (op < 4u) ? "tbuffer_load_format" : "tbuffer_store_format";
            summary.maxVgpr = std::max(summary.maxVgpr, vdata);
            std::snprintf(buf, sizeof(buf), "%s v%u", info.mnemonic.c_str(), vdata);
            info.disassembly = buf;
            summary.memOps++;
        } else if ((w0 & 0xFC000000u) == 0xDC000000u && pos + 8 <= sizeBytes) {
            // FLAT (unified address-space load/store, 64-bit)
            info.word1 = readLE32(code + pos + 4);
            info.sizeBytes = 8;
            u32 op = (w0 >> 18) & 0x7Fu;
            u32 vdst = (info.word1 >> 24) & 0xFFu;
            info.encoding = "FLAT";
            info.mnemonic = (op < 24u) ? "flat_load_op" : "flat_store_op";
            summary.maxVgpr = std::max(summary.maxVgpr, vdst);
            std::snprintf(buf, sizeof(buf), "%s_%u v%u", info.mnemonic.c_str(), op, vdst);
            info.disassembly = buf;
            summary.memOps++;
        } else if ((w0 & 0xFC000000u) == 0xC8000000u) {
            // VINTRP (pixel shader attribute interpolation, 32-bit)
            u32 op = (w0 >> 16) & 0x3u;
            u32 vdst = (w0 >> 18) & 0xFFu;
            u32 attr = (w0 >> 10) & 0x3Fu;
            u32 chan = (w0 >> 8) & 0x3u;
            info.encoding = "VINTRP";
            info.mnemonic = vintrpName(op);
            summary.maxVgpr = std::max(summary.maxVgpr, vdst);
            std::snprintf(buf, sizeof(buf), "%s v%u, attr%u.%c", info.mnemonic.c_str(), vdst, attr, "xyzw"[chan]);
            info.disassembly = buf;
            summary.aluOps++;
        } else if ((w0 & 0xFC000000u) == 0xE0000000u && pos + 8 <= sizeBytes) {
            // MUBUF
            info.word1 = readLE32(code + pos + 4);
            info.sizeBytes = 8;
            u32 op = (w0 >> 18) & 0x7Fu;
            u32 vdata = (info.word1 >> 8) & 0xFFu;
            info.encoding = "MUBUF";
            info.mnemonic = "buffer_op";
            summary.maxVgpr = std::max(summary.maxVgpr, vdata);
            std::snprintf(buf, sizeof(buf), "mubuf_op_%u v%u", op, vdata);
            info.disassembly = buf;
            summary.memOps++;
        } else if ((w0 & 0xFC000000u) == 0xD8000000u && pos + 8 <= sizeBytes) {
            // DS
            info.word1 = readLE32(code + pos + 4);
            info.sizeBytes = 8;
            u32 op = (w0 >> 18) & 0xFFu;
            info.encoding = "DS";
            info.mnemonic = "ds_op";
            std::snprintf(buf, sizeof(buf), "ds_op_%u", op);
            info.disassembly = buf;
            summary.memOps++;
        } else if ((w0 & 0x80000000u) == 0) {
            // VOP2 (top bit 0)
            u32 op = (w0 >> 25) & 0x3Fu;
            u32 vdst = (w0 >> 17) & 0xFFu;
            u32 vsrc1 = (w0 >> 9) & 0xFFu;
            u32 src0 = w0 & 0x1FFu;
            if ((srcUsesLiteral(src0) || op == 32u || op == 33u) && pos + 8 <= sizeBytes) {
                info.word1 = readLE32(code + pos + 4);
                info.sizeBytes = 8;
            }
            info.encoding = "VOP2";
            info.mnemonic = vop2Name(op);
            summary.maxVgpr = std::max({summary.maxVgpr, vdst, vsrc1});
            std::snprintf(buf, sizeof(buf), "%s v%u, src(%u), v%u", info.mnemonic.c_str(), vdst, src0, vsrc1);
            info.disassembly = buf;
            summary.aluOps++;
        } else {
            info.encoding = "RAW";
            info.mnemonic = "dw";
            std::snprintf(buf, sizeof(buf), "0x%08x", w0);
            info.disassembly = buf;
        }

        pos += info.sizeBytes;
        summary.instructionCount++;
        summary.instructions.push_back(std::move(info));
        if (summary.hasEndPgm) break;
    }

    {
        std::lock_guard<std::mutex> lock(g_shaderCacheMutex);
        if (g_shaderCache.size() >= 64) g_shaderCache.clear();
        g_shaderCache[cacheKey] = ShaderCacheEntry{std::vector<u8>(code, code + sizeBytes), maxInstructions, summary, {}};
    }
    return summary;
}

std::string translateGcnToGlsl(const u8* code, std::size_t sizeBytes, std::size_t maxInstructions) {
    if (!code || sizeBytes < 4) {
        return "#version 450\n// Empty GCN shader\nvoid main() {}\n";
    }
    const u64 cacheKey = fnv1a64(code, sizeBytes) ^ (static_cast<u64>(maxInstructions) << 32) ^ static_cast<u64>(sizeBytes);
    {
        std::lock_guard<std::mutex> lock(g_shaderCacheMutex);
        auto it = g_shaderCache.find(cacheKey);
        if (it != g_shaderCache.end() && cacheEntryMatches(it->second, code, sizeBytes, maxInstructions) && !it->second.glsl.empty()) {
            return it->second.glsl;
        }
    }
    GcnShaderSummary s = analyzeGcnShader(code, sizeBytes, maxInstructions);
    std::string out;
    out += "#version 450\n";
    out += "// Lifted from AMD GCN 1.1 (Liverpool) bytecode by Gunther\n";
    out += "// Instructions: " + std::to_string(s.instructionCount) +
           " | SGPRs: " + std::to_string(s.maxSgpr + 1) +
           " | VGPRs: " + std::to_string(s.maxVgpr + 1) +
           " | Exports: " + std::to_string(s.exportCount) + "\n\n";
    out += "layout(location = 0) in vec4 v_in0;\n";
    out += "layout(location = 1) in vec2 v_uv0;\n";
    out += "layout(location = 0) out vec4 o_color0;\n";
    out += "layout(set = 0, binding = 0) uniform sampler2D u_tex0;\n";
    out += "layout(std140, set = 0, binding = 1) uniform PushCB { vec4 cb[16]; };\n\n";
    out += "void main() {\n";
    out += "    uint s[16];\n";
    out += "    vec4 v[16];\n";
    out += "    bool vcc = true;\n";
    out += "    v[1] = v_in0;\n";
    out += "    v[2] = vec4(v_uv0, 0.0, 1.0);\n";
    char line[256];

    auto fmtSrcF = [](u32 src) -> std::string {
        if (src == 255u) return "uintBitsToFloat(lit)";
        if (src == 128u) return "0.0";
        if (src == 240u) return "0.5";
        if (src == 242u) return "1.0";
        if (src >= 256u) {
            return "v[" + std::to_string((src - 256u) & 15u) + "].x";
        }
        return "uintBitsToFloat(s[" + std::to_string(src & 15u) + "])";
    };

    for (const auto& ins : s.instructions) {
        u32 w = ins.word0;
        if (ins.encoding == "SOP1") {
            u32 sdst = (w >> 16) & 15u;
            u32 op = (w >> 8) & 0xFFu;
            u32 ssrc0 = w & 0xFFu;
            if (op == 3) {
                if (ssrc0 == 255u) {
                    std::snprintf(line, sizeof(line), "    s[%u] = 0x%08xu; // s_mov_b32 lit\n", sdst, ins.word1);
                } else if (ssrc0 >= 128u && ssrc0 <= 192u) {
                    std::snprintf(line, sizeof(line), "    s[%u] = %uu; // s_mov_b32 inline\n", sdst, ssrc0 - 128u);
                } else {
                    std::snprintf(line, sizeof(line), "    s[%u] = s[%u]; // s_mov_b32\n", sdst, ssrc0 & 15u);
                }
                out += line;
            } else {
                out += "    // " + ins.disassembly + "\n";
            }
        } else if (ins.encoding == "SOP2") {
            u32 sdst = (w >> 16) & 15u;
            u32 op = (w >> 23) & 0x7Fu;
            u32 s0 = w & 15u;
            u32 s1 = (w >> 8) & 15u;
            const char* sym = (op == 0 || op == 2) ? "+" : (op == 1 || op == 3) ? "-" : (op == 14) ? "&" : (op == 16) ? "|" : (op == 18) ? "^" : (op == 30) ? "<<" : (op == 32) ? ">>" : (op == 38) ? "*" : "+";
            std::snprintf(line, sizeof(line), "    s[%u] = s[%u] %s s[%u]; // %s\n", sdst, s0, sym, s1, ins.mnemonic.c_str());
            out += line;
        } else if (ins.encoding == "VOP3" && (ins.mnemonic == "v_mad_f32" || ins.mnemonic == "v_fma_f32")) {
            u32 vdst = ins.word0 & 15u;
            std::string a = fmtSrcF(ins.word1 & 0x1FFu);
            std::string b = fmtSrcF((ins.word1 >> 9) & 0x1FFu);
            std::string c = fmtSrcF((ins.word1 >> 18) & 0x1FFu);
            out += "    v[" + std::to_string(vdst) + "].x = fma(" + a + ", " + b + ", " + c + "); // " + ins.mnemonic + "\n";
        } else if (ins.encoding == "VOP3" && (ins.mnemonic == "v_min3_f32" || ins.mnemonic == "v_max3_f32" || ins.mnemonic == "v_med3_f32")) {
            u32 vdst = ins.word0 & 15u;
            std::string a = fmtSrcF(ins.word1 & 0x1FFu);
            std::string b = fmtSrcF((ins.word1 >> 9) & 0x1FFu);
            std::string c = fmtSrcF((ins.word1 >> 18) & 0x1FFu);
            if (ins.mnemonic == "v_min3_f32")
                out += "    v[" + std::to_string(vdst) + "].x = min(min(" + a + ", " + b + "), " + c + "); // v_min3_f32\n";
            else if (ins.mnemonic == "v_max3_f32")
                out += "    v[" + std::to_string(vdst) + "].x = max(max(" + a + ", " + b + "), " + c + "); // v_max3_f32\n";
            else
                out += "    v[" + std::to_string(vdst) + "].x = clamp(" + a + ", min(" + b + ", " + c + "), max(" + b + ", " + c + ")); // v_med3_f32\n";
        } else if (ins.encoding == "MIMG") {
            u32 vdata = (ins.word1 >> 8) & 15u;
            std::snprintf(line, sizeof(line), "    v[%u] = texture(u_tex0, v_uv0); // %s\n", vdata, ins.mnemonic.c_str());
            out += line;
        } else if (ins.encoding == "VINTRP") {
            u32 vdst = (w >> 18) & 15u;
            u32 chan = (w >> 8) & 3u;
            std::snprintf(line, sizeof(line), "    v[%u].x = v_in0.%c; // %s\n", vdst, "xyzw"[chan], ins.mnemonic.c_str());
            out += line;
        } else if (ins.encoding == "VOP2") {
            u32 op = (w >> 25) & 0x3Fu;
            u32 vdst = (w >> 17) & 15u;
            u32 vsrc1 = (w >> 9) & 15u;
            u32 src0 = w & 0x1FFu;
            std::string a = fmtSrcF(src0);
            std::snprintf(line, sizeof(line), "    v[%u].x = ", vdst);
            out += line;
            if (op == 0) out += "vcc ? v[" + std::to_string(vsrc1) + "].x : " + a + "; // v_cndmask_b32\n";
            else if (op == 3) out += a + " + v[" + std::to_string(vsrc1) + "].x; // v_add_f32\n";
            else if (op == 4) out += a + " - v[" + std::to_string(vsrc1) + "].x; // v_sub_f32\n";
            else if (op == 5) out += "v[" + std::to_string(vsrc1) + "].x - " + a + "; // v_subrev_f32\n";
            else if (op == 8) out += a + " * v[" + std::to_string(vsrc1) + "].x; // v_mul_f32\n";
            else if (op == 31) out += "fma(" + a + ", v[" + std::to_string(vsrc1) + "].x, v[" + std::to_string(vdst) + "].x); // v_mac_f32\n";
            else if (op == 15) out += "min(" + a + ", v[" + std::to_string(vsrc1) + "].x); // v_min_f32\n";
            else if (op == 16) out += "max(" + a + ", v[" + std::to_string(vsrc1) + "].x); // v_max_f32\n";
            else out += "v[" + std::to_string(vsrc1) + "].x; // " + ins.mnemonic + "\n";
        } else if (ins.encoding == "VOP1") {
            u32 op = (w >> 9) & 0xFFu;
            u32 vdst = (w >> 17) & 15u;
            u32 src0 = w & 0x1FFu;
            std::string a = fmtSrcF(src0);
            std::snprintf(line, sizeof(line), "    v[%u].x = ", vdst);
            out += line;
            if (op == 1) out += a + "; // v_mov_b32\n";
            else if (op == 32) out += "fract(" + a + "); // v_fract_f32\n";
            else if (op == 33) out += "trunc(" + a + "); // v_trunc_f32\n";
            else if (op == 34) out += "1.0 / " + a + "; // v_rcp_f32\n";
            else if (op == 36) out += "floor(" + a + "); // v_floor_f32\n";
            else if (op == 37) out += "exp2(" + a + "); // v_exp_f32\n";
            else if (op == 38) out += "log2(" + a + "); // v_log_f32\n";
            else if (op == 39 || op == 47) out += "inversesqrt(" + a + "); // v_rsq_f32\n";
            else if (op == 40 || op == 51) out += "sqrt(" + a + "); // v_sqrt_f32\n";
            else if (op == 41 || op == 53) out += "sin(" + a + "); // v_sin_f32\n";
            else if (op == 42 || op == 54) out += "cos(" + a + "); // v_cos_f32\n";
            else if (op == 43) out += "ceil(" + a + "); // v_ceil_f32\n";
            else out += a + "; // " + ins.mnemonic + "\n";
        } else if (ins.mnemonic == "s_barrier") {
            out += "    barrier(); // s_barrier\n";
        } else if (ins.encoding == "EXP") {
            u32 target = (w >> 4) & 0x3Fu;
            u32 vsrc0 = ins.word1 & 15u;
            std::snprintf(line, sizeof(line), "    o_color0 = vec4(v[%u].xyz, 1.0); // exp tgt=%u\n", vsrc0, target);
            out += line;
        } else if (ins.mnemonic == "s_endpgm") {
            out += "    return; // s_endpgm\n";
        } else {
            out += "    // " + ins.disassembly + "\n";
        }
    }
    out += "}\n";
    {
        std::lock_guard<std::mutex> lock(g_shaderCacheMutex);
        auto it = g_shaderCache.find(cacheKey);
        if (it != g_shaderCache.end() && cacheEntryMatches(it->second, code, sizeBytes, maxInstructions)) {
            it->second.glsl = out;
        } else {
            if (g_shaderCache.size() >= 64) g_shaderCache.clear();
            g_shaderCache[cacheKey] = ShaderCacheEntry{std::vector<u8>(code, code + sizeBytes), maxInstructions, s, out};
        }
    }
    return out;
}

} // namespace gunther
