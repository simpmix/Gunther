#pragma once

#include "gunther/common/types.h"
#include "gunther/gpu/gcn_descriptors.h"
#include "gunther/gpu/texture_cache/gcn_tiling.h"

#include <list>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace gunther {
class MemoryManager;
}

namespace gunther::gcn {

struct CachedTexture {
    u64 key = 0;
    u64 contentHash = 0;
    VAddr guestAddr = 0;
    u32 width = 0;
    u32 height = 0;
    GcnPixelFormat format = GcnPixelFormat::Unknown;
    TileMode tileMode = TileMode::Linear;
    bool wasBcnDecoded = false;
    std::vector<u8> rgba8; // width * height * 4 linear RGBA8888
};

struct TextureCacheStats {
    u64 hits = 0;
    u64 misses = 0;
    u64 evictions = 0;
    u64 bcnDecoded = 0;
    u64 usedBytes = 0;
    std::size_t entryCount = 0;
};

// Bounded LRU Texture Cache bridging GCN T# descriptors, Sea Islands detiling,
// BC1-BC5 / BC7 (Mode 5 & 6) decoding, and uncompressed/FP16/R32F RGBA8 conversion.
class TextureCache {
public:
    explicit TextureCache(std::size_t maxBytes = 64u * 1024u * 1024u);

    void clear();
    void setMaxBytes(std::size_t maxBytes);

    // Fetches and decodes a texture from guest memory using a GCN 1.1 T# descriptor.
    // Returns nullptr if descriptor or guest memory is invalid / exceeds safe bounds.
    const CachedTexture* fetch(const MemoryManager& mem, const ImageResourceDesc& desc);

    // Direct helper converting any linear pixel format (including R16G16B16A16F & R32F) into RGBA8888.
    static bool convertLinearToRgba8(GcnPixelFormat fmt, const u8* src, std::size_t srcBytes,
                                     u32 width, u32 height, std::vector<u8>& outRgba);

    // Pre-warms staple procedural textures common to almost all PS4 games & loading screens
    // (1x1 white/black/transparent/flat-normal, 4x4 Bayer dither, 8x8 checker, 64x64 radial glow, 256x1 LUT).
    u32 preloadCommonTextures();

    // Maps Liverpool tileMode enum values (from T# word3 bits [24:20]) into TileMode.
    static TileMode classifyTileMode(u32 gcnTileMode);

    TextureCacheStats stats() const;

private:
    void evictIfNeededLocked(bool keepFront = false);

    mutable std::mutex mutex_;
    std::size_t maxBytes_;
    std::size_t usedBytes_ = 0;
    std::list<CachedTexture> lru_;
    std::unordered_map<u64, std::list<CachedTexture>::iterator> map_;
    std::vector<u8> tiledScratch_;
    std::vector<u8> linearScratch_;
    TextureCacheStats stats_{};
};

} // namespace gunther::gcn
