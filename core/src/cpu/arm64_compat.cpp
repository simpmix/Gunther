#include "gunther/cpu/arm64_compat.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/host_vm.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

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

namespace {
std::mutex g_hintMutex;
std::string g_hintSocModel;
std::string g_hintHardware;
std::string g_hintBoard;
u32 g_hintApiLevel = 0;

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string readTrimmedFile(const char* path) {
    std::ifstream ifs(path);
    if (!ifs) return {};
    std::string line;
    std::getline(ifs, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.pop_back();
    }
    return line;
}

std::string probeProcCpuinfoModel() {
#if defined(__linux__) || defined(__ANDROID__)
    std::ifstream ifs("/proc/cpuinfo");
    if (!ifs) return {};
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.rfind("Hardware", 0) == 0 || line.rfind("model name", 0) == 0) {
            auto colon = line.find(':');
            if (colon != std::string::npos) {
                std::string v = line.substr(colon + 1);
                auto first = v.find_first_not_of(" \t");
                if (first != std::string::npos) return v.substr(first);
            }
        }
    }
#endif
    return {};
}
} // namespace

void setAndroidDeviceHints(const std::string& socModel, const std::string& hardware,
                           const std::string& board, u32 apiLevel) {
    std::lock_guard<std::mutex> lk(g_hintMutex);
    g_hintSocModel = socModel;
    g_hintHardware = hardware;
    g_hintBoard = board;
    g_hintApiLevel = apiLevel;
}

CpuBenchResult runCpuProbeBench() {
    CpuBenchResult out{};
    const auto t0 = std::chrono::steady_clock::now();

    // 1) Measure real NEON/SIMD fill bandwidth over 4 MiB (16x passes -> 64 MiB traffic)
    constexpr std::size_t kPixels = 1024u * 1024u; // 4 MiB buffer
    std::vector<u32> buf(kPixels, 0u);
    const auto m0 = std::chrono::steady_clock::now();
    for (u32 pass = 0; pass < 16u; ++pass) {
        simd::fillU32(buf.data(), kPixels, 0xFF000000u | pass);
        volatile u32 s = buf[(static_cast<std::size_t>(pass) * 4099u) & (kPixels - 1u)];
        (void)s;
#if defined(__GNUC__) || defined(__clang__)
        asm volatile("" : : "r"(buf.data()) : "memory");
#endif
    }
    const auto m1 = std::chrono::steady_clock::now();
    const double memSec = std::max(1e-6, std::chrono::duration<double>(m1 - m0).count());
    const double memMB = (static_cast<double>(kPixels) * 4.0 * 16.0) / (1024.0 * 1024.0);
    out.memBandwidthMBs = static_cast<f32>(memMB / memSec);

    // 2) Measure real CRC32C throughput (hardware ARMv8 CRC32 when detected) over 16 MiB
    const auto c0 = std::chrono::steady_clock::now();
    volatile u32 crcSink = 0;
    u32 acc = 0;
    for (u32 pass = 0; pass < 4u; ++pass) {
        acc = simd::crc32cFast(acc, reinterpret_cast<const u8*>(buf.data()), kPixels * 4u);
    }
    crcSink = acc;
    (void)crcSink;
    const auto c1 = std::chrono::steady_clock::now();
    const double crcSec = std::max(1e-6, std::chrono::duration<double>(c1 - c0).count());
    const double crcMB = (static_cast<double>(kPixels) * 4.0 * 4.0) / (1024.0 * 1024.0);
    out.crcBandwidthMBs = static_cast<f32>(crcMB / crcSec);

    const auto t1 = std::chrono::steady_clock::now();
    out.elapsedMs = static_cast<f32>(std::chrono::duration<double, std::milli>(t1 - t0).count());
    return out;
}

HardwareTuningProfile computeHardwareTuningProfile(
    const std::string& gpuDeviceName,
    u32 gpuVendorId,
    bool gpuSupportsBc,
    bool gpuSupportsFp16,
    f32 gpuMaxAniso,
    u32 maxImageDim,
    const CpuBenchResult* bench) {
    HardwareTuningProfile tp;
    const auto& arch = hostArchProfile();
    const u64 ramBytes = vm::queryHostRamBytes();
    const u64 ramGiB = ramBytes / (1024ULL * 1024ULL * 1024ULL);

    std::string hSoc, hHw, hBoard;
    u32 apiLevel = 0;
    {
        std::lock_guard<std::mutex> lk(g_hintMutex);
        hSoc = g_hintSocModel;
        hHw = g_hintHardware;
        hBoard = g_hintBoard;
        apiLevel = g_hintApiLevel;
    }
    tp.androidApi = apiLevel;

    std::string sysSoc = readTrimmedFile("/sys/devices/soc0/machine");
    if (sysSoc.empty()) sysSoc = readTrimmedFile("/sys/devices/soc0/family");
    std::string procHw = probeProcCpuinfoModel();
    std::string sig = toLowerCopy(hSoc + " " + hHw + " " + hBoard + " " + sysSoc + " " + procHw);
    std::string gpuLow = toLowerCopy(gpuDeviceName);

    // 1) Classify SoC Vendor (Android 9.0+ Snapdragon, Dimensity, Exynos, Tensor, Kirin)
    if (!arch.isArm64) {
        tp.socVendor = SocVendor::X86Host;
        tp.socLabel = procHw.empty() ? "x86-64 Host" : procHw;
    } else if (sig.find("qcom") != std::string::npos || sig.find("qualcomm") != std::string::npos ||
               sig.find("snapdragon") != std::string::npos || sig.find("sm8") != std::string::npos ||
               sig.find("sm7") != std::string::npos || sig.find("sm6") != std::string::npos ||
               sig.find("sdm") != std::string::npos || sig.find("taro") != std::string::npos ||
               sig.find("kalama") != std::string::npos || sig.find("pineapple") != std::string::npos ||
               sig.find("sun") != std::string::npos || gpuLow.find("adreno") != std::string::npos) {
        tp.socVendor = SocVendor::QualcommSnapdragon;
        tp.socLabel = !hSoc.empty() ? ("Snapdragon " + hSoc) : "Qualcomm Snapdragon";
    } else if (sig.find("mt68") != std::string::npos || sig.find("mt69") != std::string::npos ||
               sig.find("dimensity") != std::string::npos || sig.find("mediatek") != std::string::npos ||
               sig.find("mtk") != std::string::npos || sig.find("mt8") != std::string::npos) {
        tp.socVendor = SocVendor::MediaTekDimensity;
        tp.socLabel = !hSoc.empty() ? ("Dimensity " + hSoc) : "MediaTek Dimensity";
    } else if (sig.find("exynos") != std::string::npos || sig.find("s5e") != std::string::npos ||
               sig.find("universal") != std::string::npos || sig.find("samsung") != std::string::npos ||
               gpuLow.find("xclipse") != std::string::npos) {
        tp.socVendor = SocVendor::SamsungExynos;
        tp.socLabel = !hSoc.empty() ? ("Exynos " + hSoc) : "Samsung Exynos";
    } else if (sig.find("tensor") != std::string::npos || sig.find("gs101") != std::string::npos ||
               sig.find("gs201") != std::string::npos || sig.find("zuma") != std::string::npos ||
               sig.find("zumapro") != std::string::npos) {
        tp.socVendor = SocVendor::GoogleTensor;
        tp.socLabel = !hSoc.empty() ? ("Tensor " + hSoc) : "Google Tensor";
    } else if (sig.find("kirin") != std::string::npos || sig.find("hi36") != std::string::npos ||
               sig.find("hi62") != std::string::npos) {
        tp.socVendor = SocVendor::HiSiliconKirin;
        tp.socLabel = !hSoc.empty() ? ("Kirin " + hSoc) : "HiSilicon Kirin";
    } else {
        tp.socVendor = SocVendor::Unknown;
        tp.socLabel = !hSoc.empty() ? hSoc : "ARM64 Android";
    }

    // 2) Classify GPU Family (Vulkan vendorIDs + deviceName)
    if (gpuLow.find("fallback") != std::string::npos || gpuLow.find("llvmpipe") != std::string::npos ||
        gpuLow.find("swiftshader") != std::string::npos) {
        tp.gpuVendor = GpuVendor::SoftwareFallback;
        tp.gpuLabel = gpuDeviceName.empty() ? "Software Fallback" : gpuDeviceName;
    } else if (gpuVendorId == 0x5143u || gpuLow.find("adreno") != std::string::npos) {
        tp.gpuVendor = GpuVendor::Adreno;
        tp.gpuLabel = gpuDeviceName;
    } else if (gpuLow.find("immortalis") != std::string::npos) {
        tp.gpuVendor = GpuVendor::Immortalis;
        tp.gpuLabel = gpuDeviceName;
    } else if (gpuVendorId == 0x13B5u || gpuLow.find("mali") != std::string::npos) {
        tp.gpuVendor = GpuVendor::Mali;
        tp.gpuLabel = gpuDeviceName;
    } else if (gpuVendorId == 0x144Du || gpuVendorId == 0x1002u || gpuLow.find("xclipse") != std::string::npos ||
               gpuLow.find("amd") != std::string::npos) {
        tp.gpuVendor = GpuVendor::XclipseRdna;
        tp.gpuLabel = gpuDeviceName;
    } else if (gpuVendorId == 0x1010u || gpuLow.find("powervr") != std::string::npos) {
        tp.gpuVendor = GpuVendor::PowerVr;
        tp.gpuLabel = gpuDeviceName;
    } else {
        tp.gpuVendor = arch.isArm64 ? GpuVendor::Unknown : GpuVendor::Desktop;
        tp.gpuLabel = gpuDeviceName.empty() ? "Vulkan 1.1+" : gpuDeviceName;
    }

    // 3) Tier classification (Android 9.0 / legacy 4-6 GiB vs Mid vs Flagship)
    const bool isLegacy = (apiLevel > 0 && apiLevel <= 29) || ramGiB <= 4 || arch.tierLabel == "STD";
    const bool isFlagship = !isLegacy && ((arch.tierLabel == "FLAGSHIP" && ramGiB >= 7) ||
                                          (bench && bench->memBandwidthMBs >= 18000.0f && ramGiB >= 7));

    // 4) Custom per-SoC / per-GPU tuning parameters
    tp.predecodeBcnAggressive = !gpuSupportsBc;
    tp.lowHeatPacingDefault = true;
    tp.recommendedCoreMode = 0; // AUTO SWEET SPOT (Prime+Big when cool -> BigOnly when warm)

    switch (tp.gpuVendor) {
        case GpuVendor::Adreno: {
            // Adreno 6xx/7xx/8xx: 2x FP16 ALU rate, TBDR batching sweet spot, aggressive heat guard on 8 Gen 1/2/3.
            // Parse the Adreno series number after "adreno" (e.g. "Adreno (TM) 750" -> 750)
            // so 508/518/608/617/618/628 are not misclassified as 7xx/8xx.
            u32 adrenoNum = 0u;
            const std::size_t pos = gpuLow.find("adreno");
            if (pos != std::string::npos) {
                std::size_t i = pos + 6u;
                while (i < gpuLow.size() && !std::isdigit(static_cast<unsigned char>(gpuLow[i]))) {
                    ++i;
                }
                u32 digits = 0u;
                while (i < gpuLow.size() && std::isdigit(static_cast<unsigned char>(gpuLow[i])) && digits < 4u) {
                    adrenoNum = adrenoNum * 10u + static_cast<u32>(gpuLow[i] - '0');
                    ++i;
                    ++digits;
                }
            }
            const bool adreno7xxPlus = (adrenoNum >= 700u);
            tp.preferRelaxedFp16 = true;
            tp.anisotropyLevel = std::min(gpuMaxAniso, adreno7xxPlus ? 4.0f : 2.0f);
            tp.descriptorPoolChunk = adreno7xxPlus ? 64u : 48u;
            tp.vbArenaBytes = (adreno7xxPlus && !isLegacy) ? (6ULL * 1024ULL * 1024ULL) : (4ULL * 1024ULL * 1024ULL);
            tp.ibArenaBytes = (adreno7xxPlus && !isLegacy) ? (2ULL * 1024ULL * 1024ULL) : (1ULL * 1024ULL * 1024ULL);
            tp.recommendedResScale = adreno7xxPlus && !isLegacy ? 1.00f : (isLegacy ? 0.75f : 0.85f);
            tp.sweetSpotHeadroom = adreno7xxPlus ? 0.72f : 0.66f;
            tp.tuneSummary = adreno7xxPlus
                ? "Adreno 7xx/8xx · FP16 2x · TBDR 6M VB · 4x Aniso · Sweet Spot"
                : "Adreno 6xx · FP16 2x · TBDR 4M VB · 2x Aniso · Cool Guard";
            break;
        }
        case GpuVendor::Immortalis:
        case GpuVendor::Mali: {
            // Dimensity / Exynos Mali & Immortalis: FP16 mandatory win, smaller descriptor pools, pre-decode BCn!
            const bool isImmortalis = (tp.gpuVendor == GpuVendor::Immortalis) || isFlagship;
            tp.preferRelaxedFp16 = true;
            tp.predecodeBcnAggressive = !gpuSupportsBc;
            tp.anisotropyLevel = std::min(gpuMaxAniso, isImmortalis ? 4.0f : 2.0f);
            tp.descriptorPoolChunk = isImmortalis ? 48u : 32u;
            tp.vbArenaBytes = isImmortalis ? (4ULL * 1024ULL * 1024ULL) : (3ULL * 1024ULL * 1024ULL);
            tp.ibArenaBytes = isImmortalis ? (1ULL * 1024ULL * 1024ULL) : (768ULL * 1024ULL);
            tp.recommendedResScale = isImmortalis && !isLegacy ? 0.90f : (isLegacy ? 0.75f : 0.85f);
            tp.sweetSpotHeadroom = isImmortalis ? 0.70f : 0.65f;
            tp.tuneSummary = isImmortalis
                ? "Immortalis/Mali Flagship · FP16 · BCn Pre-Decode · 48-Set Pools"
                : "Mali Mobile · FP16 · BCn Pre-Decode · Cool 0.75-0.85x";
            break;
        }
        case GpuVendor::XclipseRdna: {
            // Exynos 2200/2400/2500 Xclipse (AMD RDNA): native FP32/FP16 balanced, native BCn when reported.
            tp.preferRelaxedFp16 = gpuSupportsFp16;
            tp.anisotropyLevel = std::min(gpuMaxAniso, 4.0f);
            tp.descriptorPoolChunk = 64u;
            tp.vbArenaBytes = 6ULL * 1024ULL * 1024ULL;
            tp.ibArenaBytes = 2ULL * 1024ULL * 1024ULL;
            tp.recommendedResScale = isLegacy ? 0.85f : 1.00f;
            tp.sweetSpotHeadroom = 0.70f;
            tp.tuneSummary = gpuSupportsFp16
                ? "Exynos Xclipse RDNA · FP16+BCn · 6M VB · 4x Aniso"
                : "Exynos Xclipse RDNA · FP32+BCn · 6M VB · 4x Aniso";
            break;
        }
        case GpuVendor::PowerVr:
        case GpuVendor::SoftwareFallback: {
            tp.preferRelaxedFp16 = true;
            tp.anisotropyLevel = 1.0f;
            tp.descriptorPoolChunk = 32u;
            tp.vbArenaBytes = 2ULL * 1024ULL * 1024ULL;
            tp.ibArenaBytes = 512ULL * 1024ULL;
            tp.recommendedResScale = 0.75f;
            tp.sweetSpotHeadroom = 0.64f;
            tp.tuneSummary = "Legacy/Fallback · FP16 Safe · 2M VB · 0.75x Cool";
            break;
        }
        default: {
            tp.preferRelaxedFp16 = arch.isArm64 && gpuSupportsFp16;
            tp.anisotropyLevel = std::min(gpuMaxAniso, isFlagship ? 4.0f : 2.0f);
            tp.descriptorPoolChunk = isFlagship ? 64u : 48u;
            tp.vbArenaBytes = isFlagship ? (4ULL * 1024ULL * 1024ULL) : (2ULL * 1024ULL * 1024ULL);
            tp.ibArenaBytes = isFlagship ? (1ULL * 1024ULL * 1024ULL) : (512ULL * 1024ULL);
            tp.recommendedResScale = isFlagship ? 0.90f : (isLegacy ? 0.75f : 0.85f);
            tp.sweetSpotHeadroom = isFlagship ? 0.72f : 0.66f;
            tp.tuneSummary = arch.isArm64 ? "ARM64 Tuned · FP16 · Sweet Spot Guard" : "Desktop Host · Full Precision";
            break;
        }
    }

    // CPU JIT thresholds tailored per tier (avoiding compile spikes on older Android 9.0 chips)
    if (isLegacy) {
        tp.jitHotThreshold = 24u;
        tp.jitBurstCap = 2u;
    } else if (isFlagship) {
        tp.jitHotThreshold = 10u;
        tp.jitBurstCap = 6u;
    } else {
        tp.jitHotThreshold = 16u;
        tp.jitBurstCap = 4u;
    }
    if (maxImageDim > 0 && maxImageDim < 4096u) {
        tp.recommendedResScale = std::min(tp.recommendedResScale, 0.75f);
    }
    if (tp.anisotropyLevel < 1.0f) tp.anisotropyLevel = 1.0f;
    return tp;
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
