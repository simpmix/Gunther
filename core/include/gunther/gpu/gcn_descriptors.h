#pragma once

#include "gunther/common/types.h"

#include <array>

namespace gunther::gcn {

// AMD Sea Islands (GCN 1.1 / GFX7 / Liverpool) 128-bit Buffer Resource Descriptor (V#).
struct BufferResourceDesc {
    std::array<u32, 4> words{};

    VAddr baseAddr() const {
        return static_cast<VAddr>(words[0]) | (static_cast<VAddr>(words[1] & 0xFFFFu) << 32);
    }
    u32 stride() const { return (words[1] >> 16) & 0x3FFFu; }
    u32 numRecords() const { return words[2]; }
    u32 numFormat() const { return (words[3] >> 12) & 0x7u; }
    u32 dataFormat() const { return (words[3] >> 15) & 0xFu; }
    bool valid() const { return baseAddr() != 0 && numRecords() > 0; }
};

// AMD Sea Islands (GCN 1.1 / GFX7 / Liverpool) 256-bit Image Resource Descriptor (T#).
struct ImageResourceDesc {
    std::array<u32, 8> words{};

    VAddr baseAddr() const {
        u64 lo = static_cast<u64>(words[0]);
        u64 hi = static_cast<u64>(words[1] & 0xFFu);
        return (lo | (hi << 32)) << 8; // 256-byte aligned base
    }
    u32 dataFormat() const { return (words[1] >> 20) & 0x3Fu; }
    u32 numFormat() const { return (words[1] >> 26) & 0xFu; }
    u32 width() const { return (words[2] & 0x3FFFu) + 1u; }
    u32 height() const { return ((words[2] >> 14) & 0x3FFFu) + 1u; }
    u32 depth() const { return (words[4] & 0x1FFFu) + 1u; }
    u32 tileMode() const { return (words[3] >> 20) & 0x1Fu; }
    u32 imageType() const { return (words[3] >> 28) & 0xFu; } // 8=1D, 9=2D, 10=3D, 11=CUBE, 13=2D_ARRAY
    u32 baseLevel() const { return words[3] & 0xFu; }
    u32 lastLevel() const { return (words[3] >> 4) & 0xFu; }
    u32 mipLevels() const {
        u32 bl = baseLevel(), ll = lastLevel();
        return ll >= bl ? (ll - bl + 1u) : 1u;
    }
    bool isSrgb() const { return numFormat() == 9u; } // BUF_NUM_FORMAT_SRGB
    bool isCompressedBc() const {
        u32 df = dataFormat();
        return df >= 35u && df <= 41u; // BC1..BC7 in CIK IMG_DATA_FORMAT_*
    }
    bool valid() const { return baseAddr() != 0 && width() > 0 && height() > 0; }
};

// AMD Sea Islands (GCN 1.1 / GFX7 / Liverpool) 128-bit Sampler Descriptor (S#).
struct SamplerDesc {
    std::array<u32, 4> words{};

    u32 clampX() const { return words[0] & 0x7u; }
    u32 clampY() const { return (words[0] >> 3) & 0x7u; }
    u32 clampZ() const { return (words[0] >> 6) & 0x7u; }
    u32 maxAnisoRatio() const { return (words[0] >> 9) & 0x7u; }
    u32 minLod() const { return words[1] & 0xFFFu; }
    u32 maxLod() const { return (words[1] >> 12) & 0xFFFu; }
    u32 xyMagFilter() const { return (words[2] >> 20) & 0x3u; }
    u32 xyMinFilter() const { return (words[2] >> 22) & 0x3u; }
    u32 mipFilter() const { return (words[2] >> 28) & 0x3u; }
};

// Liverpool IMG_DATA_FORMAT subsets mapped to human/Vulkan format tags.
enum class GcnPixelFormat : u8 {
    Unknown = 0,
    R8Unorm,
    R8G8Unorm,
    R8G8B8A8Unorm,
    R8G8B8A8Srgb,
    B8G8R8A8Unorm,
    B8G8R8A8Srgb,
    R16G16B16A16Float,
    R32Float,
    R32G32Float,
    R32G32B32A32Float,
    BC1,
    BC2,
    BC3,
    BC4,
    BC5,
    BC6H,
    BC7,
    D32Float,
};

inline GcnPixelFormat classifyImageFormat(u32 dataFormat, u32 numFormat) {
    bool srgb = (numFormat == 9u);
    switch (dataFormat) {
        case 1: return GcnPixelFormat::R8Unorm;
        case 3: return GcnPixelFormat::R8G8Unorm;
        case 4: return GcnPixelFormat::R32Float;
        case 10: return srgb ? GcnPixelFormat::R8G8B8A8Srgb : GcnPixelFormat::R8G8B8A8Unorm;
        case 11: return GcnPixelFormat::R32G32Float;
        case 12: return GcnPixelFormat::R16G16B16A16Float;
        case 14: return GcnPixelFormat::R32G32B32A32Float;
        case 35: return GcnPixelFormat::BC1;
        case 36: return GcnPixelFormat::BC2;
        case 37: return GcnPixelFormat::BC3;
        case 38: return GcnPixelFormat::BC4;
        case 39: return GcnPixelFormat::BC5;
        case 40: return GcnPixelFormat::BC6H;
        case 41: return GcnPixelFormat::BC7;
        default: return GcnPixelFormat::Unknown;
    }
}

inline u32 bytesPerTexelOrBlock(GcnPixelFormat fmt) {
    switch (fmt) {
        case GcnPixelFormat::R8Unorm: return 1;
        case GcnPixelFormat::R8G8Unorm: return 2;
        case GcnPixelFormat::R8G8B8A8Unorm:
        case GcnPixelFormat::R8G8B8A8Srgb:
        case GcnPixelFormat::B8G8R8A8Unorm:
        case GcnPixelFormat::B8G8R8A8Srgb:
        case GcnPixelFormat::R32Float:
        case GcnPixelFormat::D32Float: return 4;
        case GcnPixelFormat::R16G16B16A16Float:
        case GcnPixelFormat::R32G32Float:
        case GcnPixelFormat::BC1:
        case GcnPixelFormat::BC4: return 8;
        case GcnPixelFormat::R32G32B32A32Float:
        case GcnPixelFormat::BC2:
        case GcnPixelFormat::BC3:
        case GcnPixelFormat::BC5:
        case GcnPixelFormat::BC6H:
        case GcnPixelFormat::BC7: return 16;
        default: return 4;
    }
}

inline bool isBlockCompressed(GcnPixelFormat fmt) {
    return fmt >= GcnPixelFormat::BC1 && fmt <= GcnPixelFormat::BC7;
}

} // namespace gunther::gcn
