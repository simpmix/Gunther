#include "gunther/cpu/arm64_compat.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/host_vm.h"

#include <cstring>
#include <sstream>
#include <thread>

#if defined(__aarch64__)
#include <arm_neon.h>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/auxv.h>
#include <asm/hwcap.h>
#endif
#endif

namespace gunther {

namespace {

HostArchProfile probeProfile() {
    HostArchProfile p;
    unsigned hw = std::thread::hardware_concurrency();
    p.cpuCores = hw > 0 ? hw : 1u;
    auto topo = vm::queryCpuTopology();
    p.primeCores = topo.primeCores;
    p.perfCores = topo.perfCores;
    p.effCores = topo.effCores;
    p.maxFreqMHz = topo.maxFreqMHz;

#if defined(__aarch64__)
    p.isArm64 = true;
    p.hasNeon = true; // Mandatory in AArch64
#if defined(__linux__) || defined(__ANDROID__)
    unsigned long hwc = getauxval(AT_HWCAP);
    unsigned long hwc2 = 0;
#ifdef AT_HWCAP2
    hwc2 = getauxval(AT_HWCAP2);
#endif
#ifdef HWCAP_CRC32
    p.hasCrc32 = (hwc & HWCAP_CRC32) != 0;
#endif
#ifdef HWCAP_ATOMICS
    p.hasLseAtomics = (hwc & HWCAP_ATOMICS) != 0;
#endif
#ifdef HWCAP_AES
    p.hasAes = (hwc & HWCAP_AES) != 0;
#endif
#ifdef HWCAP_PMULL
    p.hasPmull = (hwc & HWCAP_PMULL) != 0;
#endif
#ifdef HWCAP_LRCPC
    p.hasLrcpc = (hwc & HWCAP_LRCPC) != 0;
#endif
#if defined(HWCAP_ASIMDHP)
    p.hasFp16 = (hwc & HWCAP_ASIMDHP) != 0;
#elif defined(HWCAP_FPHP)
    p.hasFp16 = (hwc & HWCAP_FPHP) != 0;
#endif
#ifdef HWCAP_ASIMDDP
    p.hasDotProd = (hwc & HWCAP_ASIMDDP) != 0;
#endif
#ifdef HWCAP_SVE
    p.hasSve = (hwc & HWCAP_SVE) != 0;
#endif
#ifdef HWCAP2_BF16
    p.hasBf16 = (hwc2 & HWCAP2_BF16) != 0;
#endif
#ifdef HWCAP2_I8MM
    p.hasI8mm = (hwc2 & HWCAP2_I8MM) != 0;
#endif
#ifdef HWCAP2_SVE2
    p.hasSve2 = (hwc2 & HWCAP2_SVE2) != 0;
#endif
#endif
    std::ostringstream ss;
    ss << "ARM64 (NEON";
    if (p.hasCrc32) ss << "+CRC32";
    if (p.hasLseAtomics) ss << "+LSE";
    if (p.hasFp16) ss << "+FP16";
    if (p.hasDotProd) ss << "+DP";
    if (p.hasI8mm) ss << "+I8MM";
    if (p.hasSve2) ss << "+SVE2";
    else if (p.hasSve) ss << "+SVE";
    ss << ")";
    p.archLabel = ss.str();

    if (p.hasSve || p.hasSve2 || (p.hasDotProd && p.hasLseAtomics && p.cpuCores >= 8)) {
        p.tierLabel = "FLAGSHIP";
    } else if (p.hasCrc32 && p.cpuCores >= 6) {
        p.tierLabel = "HIGH";
    } else {
        p.tierLabel = "STD";
    }
    p.layerSummary = "Tier-1 AArch64 JIT + Big.LITTLE Core Pinning + NEON/CRC32";
#elif defined(__x86_64__) || defined(_M_X64)
    p.isArm64 = false;
    p.archLabel = "x86-64";
    p.tierLabel = "HOST";
    p.layerSummary = "IR Pre-Decode + Peephole Fusion + 64-bit Fast-Path Interpreter";
#else
    p.archLabel = "Generic";
    p.tierLabel = "PORTABLE";
    p.layerSummary = "IR Pre-Decode + Peephole Fusion Portable Interpreter";
#endif
    return p;
}

#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
#if defined(__clang__)
__attribute__((target("crc")))
#else
__attribute__((target("+crc")))
#endif
u32 crc32cArmv8(u32 seed, const u8* data, std::size_t size) {
    u32 c = ~seed;
    std::size_t i = 0;
    while (i + 8 <= size) {
        u64 q = 0;
        std::memcpy(&q, data + i, 8);
#if defined(__clang__)
        c = __builtin_arm_crc32cd(c, q);
#else
        c = __builtin_aarch64_crc32cx(c, q);
#endif
        i += 8;
    }
    while (i + 4 <= size) {
        u32 d = 0;
        std::memcpy(&d, data + i, 4);
#if defined(__clang__)
        c = __builtin_arm_crc32cw(c, d);
#else
        c = __builtin_aarch64_crc32cw(c, d);
#endif
        i += 4;
    }
    while (i < size) {
#if defined(__clang__)
        c = __builtin_arm_crc32cb(c, data[i++]);
#else
        c = __builtin_aarch64_crc32cb(c, data[i++]);
#endif
    }
    return ~c;
}
#endif

} // namespace

const HostArchProfile& hostArchProfile() {
    static const HostArchProfile kProfile = probeProfile();
    return kProfile;
}

std::string describeHostArch() {
    const auto& p = hostArchProfile();
    std::ostringstream ss;
    ss << p.archLabel << " | ";
    if (p.primeCores + p.perfCores + p.effCores > 0) {
        ss << p.primeCores << "P+" << p.perfCores << "B+" << p.effCores << "L";
        if (p.maxFreqMHz > 0) {
            ss << " @ " << (p.maxFreqMHz / 1000u) << "." << ((p.maxFreqMHz % 1000u) / 100u) << "GHz";
        }
    } else {
        ss << p.cpuCores << " cores";
    }
    ss << " | " << p.tierLabel << "\n" << p.layerSummary;
    return ss.str();
}

namespace simd {

void fillU32(u32* dst, std::size_t count, u32 value) {
    if (!dst || count == 0) return;
#if defined(__aarch64__)
    const uint32x4_t v = vdupq_n_u32(value);
    std::size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        vst1q_u32(dst + i + 0,  v);
        vst1q_u32(dst + i + 4,  v);
        vst1q_u32(dst + i + 8,  v);
        vst1q_u32(dst + i + 12, v);
    }
    for (; i + 4 <= count; i += 4) {
        vst1q_u32(dst + i, v);
    }
    for (; i < count; ++i) {
        dst[i] = value;
    }
#else
    const u64 pair = static_cast<u64>(value) | (static_cast<u64>(value) << 32);
    std::size_t i = 0;
    for (; i + 2 <= count; i += 2) {
        std::memcpy(dst + i, &pair, 8);
    }
    if (i < count) {
        dst[i] = value;
    }
#endif
}

void copyRowForceAlpha(u32* __restrict dst, const u32* __restrict src, std::size_t count, bool isBgra) {
    if (!dst || !src || count == 0) return;
#if defined(__aarch64__)
    const uint32x4_t alphaMask = vdupq_n_u32(0xFF000000u);
    std::size_t i = 0;
    if (isBgra) {
        const uint8x16_t tbl = {
            2, 1, 0, 3,  6, 5, 4, 7,  10, 9, 8, 11,  14, 13, 12, 15
        };
        // 4x unrolled 16-pixel (64-byte) loop hides load/tbl latency on Cortex-X/A7xx/Oryon.
        for (; i + 16 <= count; i += 16) {
            uint8x16_t p0 = vld1q_u8(reinterpret_cast<const uint8_t*>(src + i + 0));
            uint8x16_t p1 = vld1q_u8(reinterpret_cast<const uint8_t*>(src + i + 4));
            uint8x16_t p2 = vld1q_u8(reinterpret_cast<const uint8_t*>(src + i + 8));
            uint8x16_t p3 = vld1q_u8(reinterpret_cast<const uint8_t*>(src + i + 12));
            vst1q_u32(dst + i + 0,  vorrq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(p0, tbl)), alphaMask));
            vst1q_u32(dst + i + 4,  vorrq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(p1, tbl)), alphaMask));
            vst1q_u32(dst + i + 8,  vorrq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(p2, tbl)), alphaMask));
            vst1q_u32(dst + i + 12, vorrq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(p3, tbl)), alphaMask));
        }
        for (; i + 4 <= count; i += 4) {
            uint8x16_t px = vld1q_u8(reinterpret_cast<const uint8_t*>(src + i));
            uint8x16_t sw = vqtbl1q_u8(px, tbl);
            uint32x4_t out = vorrq_u32(vreinterpretq_u32_u8(sw), alphaMask);
            vst1q_u32(dst + i, out);
        }
    } else {
        for (; i + 16 <= count; i += 16) {
            uint32x4_t p0 = vld1q_u32(src + i + 0);
            uint32x4_t p1 = vld1q_u32(src + i + 4);
            uint32x4_t p2 = vld1q_u32(src + i + 8);
            uint32x4_t p3 = vld1q_u32(src + i + 12);
            vst1q_u32(dst + i + 0,  vorrq_u32(p0, alphaMask));
            vst1q_u32(dst + i + 4,  vorrq_u32(p1, alphaMask));
            vst1q_u32(dst + i + 8,  vorrq_u32(p2, alphaMask));
            vst1q_u32(dst + i + 12, vorrq_u32(p3, alphaMask));
        }
        for (; i + 4 <= count; i += 4) {
            uint32x4_t px = vld1q_u32(src + i);
            vst1q_u32(dst + i, vorrq_u32(px, alphaMask));
        }
    }
    for (; i < count; ++i) {
        u32 px = src[i];
        dst[i] = isBgra
                     ? (((px >> 16) & 0xFFu) | (px & 0x0000FF00u) | ((px & 0xFFu) << 16) | 0xFF000000u)
                     : (px | 0xFF000000u);
    }
#else
    if (isBgra) {
        for (std::size_t i = 0; i < count; ++i) {
            u32 px = src[i];
            dst[i] = ((px >> 16) & 0xFFu) | (px & 0x0000FF00u) | ((px & 0xFFu) << 16) | 0xFF000000u;
        }
    } else {
        for (std::size_t i = 0; i < count; ++i) {
            dst[i] = src[i] | 0xFF000000u;
        }
    }
#endif
}

u32 crc32cFast(u32 seed, const u8* data, std::size_t size) {
#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
    if (hostArchProfile().hasCrc32) {
        return crc32cArmv8(seed, data, size);
    }
#endif
    return crc32cUpdate(seed, data, size);
}

bool isAllZero(const u8* data, std::size_t size) {
    if (!data || size == 0) return true;
#if defined(__aarch64__)
    std::size_t i = 0;
    for (; i + 64 <= size; i += 64) {
        uint8x16_t v0 = vld1q_u8(data + i + 0);
        uint8x16_t v1 = vld1q_u8(data + i + 16);
        uint8x16_t v2 = vld1q_u8(data + i + 32);
        uint8x16_t v3 = vld1q_u8(data + i + 48);
        uint8x16_t acc = vorrq_u8(vorrq_u8(v0, v1), vorrq_u8(v2, v3));
        if (vmaxvq_u32(vreinterpretq_u32_u8(acc)) != 0u) return false;
    }
    for (; i + 16 <= size; i += 16) {
        uint8x16_t v = vld1q_u8(data + i);
        if (vmaxvq_u32(vreinterpretq_u32_u8(v)) != 0u) return false;
    }
    for (; i < size; ++i) {
        if (data[i] != 0) return false;
    }
    return true;
#else
    return isAllZeroPage(data, size);
#endif
}

} // namespace simd

} // namespace gunther
