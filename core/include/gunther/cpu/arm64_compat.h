#pragma once

#include "gunther/common/types.h"

#include <cstddef>
#include <string>

namespace gunther {

// Runtime host ISA profile for Snapdragon / Dimensity ARM64 acceleration & diagnostics.
// Used honestly to report detected hardware capabilities and enable safe runtime-guarded
// NEON / ARMv8 CRC32C fast paths without risking SIGILL on older ARM64 cores.
struct HostArchProfile {
    bool isArm64 = false;
    bool hasNeon = false;
    bool hasCrc32 = false;
    bool hasLseAtomics = false;
    bool hasAes = false;
    bool hasPmull = false;
    bool hasLrcpc = false;
    bool hasFp16 = false;
    bool hasDotProd = false;
    bool hasBf16 = false;
    bool hasI8mm = false;
    bool hasSve = false;
    bool hasSve2 = false;
    u32 cpuCores = 1;
    u32 primeCores = 0;
    u32 perfCores = 0;
    u32 effCores = 0;
    u32 maxFreqMHz = 0;
    std::string archLabel;     // e.g. "ARM64 (NEON+CRC32+LSE)" or "x86-64"
    std::string tierLabel;     // e.g. "FLAGSHIP", "HIGH", "STD", "HOST"
    std::string layerSummary;  // Honest compatibility layer description
};

enum class SocVendor : u8 {
    Unknown = 0,
    QualcommSnapdragon = 1,
    MediaTekDimensity = 2,
    SamsungExynos = 3,
    GoogleTensor = 4,
    HiSiliconKirin = 5,
    X86Host = 6,
};

enum class GpuVendor : u8 {
    Unknown = 0,
    Adreno = 1,
    Mali = 2,
    Immortalis = 3,
    XclipseRdna = 4,
    PowerVr = 5,
    SoftwareFallback = 6,
    Desktop = 7,
};

struct CpuBenchResult {
    f32 memBandwidthMBs = 0.0f;
    f32 crcBandwidthMBs = 0.0f;
    f32 elapsedMs = 0.0f;
};

struct HardwareTuningProfile {
    SocVendor socVendor = SocVendor::Unknown;
    GpuVendor gpuVendor = GpuVendor::Unknown;
    u32 androidApi = 0;
    std::string socLabel = "Generic ARM64";
    std::string gpuLabel = "Vulkan 1.1+";
    std::string tuneSummary = "Balanced mobile preset";
    bool preferRelaxedFp16 = true;
    bool predecodeBcnAggressive = false;
    f32 anisotropyLevel = 2.0f;
    u32 descriptorPoolChunk = 48;
    u64 vbArenaBytes = 4ULL * 1024ULL * 1024ULL;
    u64 ibArenaBytes = 1ULL * 1024ULL * 1024ULL;
    u32 jitHotThreshold = 16;
    u32 jitBurstCap = 4;
    f32 recommendedResScale = 0.85f;
    f32 sweetSpotHeadroom = 0.70f;
    i32 recommendedCoreMode = 0; // 0=AUTO SWEET SPOT
    bool lowHeatPacingDefault = true;
};

// Feed Android Build metadata so SoC/tier classification works accurately even when sysfs is restricted.
void setAndroidDeviceHints(const std::string& socModel, const std::string& hardware,
                           const std::string& board, u32 apiLevel);

const HostArchProfile& hostArchProfile();
std::string describeHostArch();
CpuBenchResult runCpuProbeBench();
HardwareTuningProfile computeHardwareTuningProfile(
    const std::string& gpuDeviceName,
    u32 gpuVendorId,
    bool gpuSupportsBc,
    bool gpuSupportsFp16,
    f32 gpuMaxAniso,
    u32 maxImageDim,
    const CpuBenchResult* bench = nullptr);

namespace simd {

// 128-bit NEON-accelerated RGBA/depth fill on AArch64; 64-bit pair loop on x86-64.
void fillU32(u32* dst, std::size_t count, u32 value);
inline void clearDepthOne(f32* dst, std::size_t count) {
    fillU32(reinterpret_cast<u32*>(dst), count, 0x3F800000u);
}

// 128-bit NEON-accelerated VideoOut row copy & BGRA->RGBA swizzle with forced opaque alpha.
void copyRowForceAlpha(u32* __restrict dst, const u32* __restrict src, std::size_t count, bool isBgra);

// Hardware-accelerated Castagnoli CRC32C when ARMv8 CRC32 feature is detected at runtime.
u32 crc32cFast(u32 seed, const u8* data, std::size_t size);

// 128-bit NEON-accelerated zero-page detector (used by .gstate save-state compression).
bool isAllZero(const u8* data, std::size_t size);

} // namespace simd

} // namespace gunther
