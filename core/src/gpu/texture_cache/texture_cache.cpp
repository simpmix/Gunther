#include "gunther/gpu/texture_cache/texture_cache.h"
#include "gunther/common/crc32c.h"
#include "gunther/common/endian.h"
#include "gunther/gpu/texture_cache/bcn_decoder.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gunther::gcn {

namespace {

f32 halfToFloat(u16 h) {
    u32 sign = (static_cast<u32>(h) & 0x8000u) << 16;
    u32 exp = (static_cast<u32>(h) >> 10) & 0x1Fu;
    u32 mant = static_cast<u32>(h) & 0x3FFu;
    u32 bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            // Subnormal FP16 -> normalized FP32
            exp = 1;
            while ((mant & 0x400u) == 0) {
                mant <<= 1;
                exp--;
            }
            mant &= 0x3FFu;
            bits = sign | ((exp + 112u) << 23) | (mant << 13);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    f32 out = 0.0f;
    std::memcpy(&out, &bits, 4);
    return out;
}

inline u8 floatToUnorm8(f32 v) {
    if (!std::isfinite(v) || v <= 0.0f) return 0u;
    if (v >= 1.0f) return 255u;
    return static_cast<u8>(v * 255.0f + 0.5f);
}

// Fast 8-byte-at-a-time content hash (substantially faster than byte-wise FNV-1a on large textures).
u64 fastTextureHash64(const u8* data, std::size_t bytes) {
    u64 h = 0x9E3779B97F4A7C15ULL ^ (static_cast<u64>(bytes) * 0xBF58476D1CE4E5B9ULL);
    std::size_t i = 0;
    while (i + 8 <= bytes) {
        u64 w = 0;
        std::memcpy(&w, data + i, 8);
        h ^= w + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
        h *= 0x94D049BB133111EBULL;
        h ^= h >> 29;
        i += 8;
    }
    while (i < bytes) {
        h ^= static_cast<u64>(data[i++]);
        h *= 0x100000001B3ULL;
    }
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDULL;
    return h ^ (h >> 33);
}

u64 makeTexKey(const ImageResourceDesc& desc, GcnPixelFormat fmt, TileMode tm) {
    u64 h = desc.baseAddr();
    h ^= (static_cast<u64>(desc.width()) << 32) ^ (static_cast<u64>(desc.height()) << 16);
    h ^= (static_cast<u64>(fmt) * 0x9E3779B97F4A7C15ULL);
    h ^= (static_cast<u64>(tm) << 8);
    return h;
}

} // namespace

TextureCache::TextureCache(std::size_t maxBytes) : maxBytes_(std::max<std::size_t>(maxBytes, 64u * 1024u)) {}

void TextureCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    lru_.clear();
    map_.clear();
    usedBytes_ = 0;
    stats_ = TextureCacheStats{};
}

void TextureCache::setMaxBytes(std::size_t maxBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    maxBytes_ = std::max<std::size_t>(maxBytes, 64u * 1024u);
    evictIfNeededLocked();
}

TileMode TextureCache::classifyTileMode(u32 gcnTileMode) {
    if (gcnTileMode == 8u) return TileMode::Linear;      // kTileModeDisplay_LinearAligned / linear
    if (gcnTileMode == 0u) return TileMode::Linear;
    if (gcnTileMode == 10u || gcnTileMode == 11u || gcnTileMode == 12u) return TileMode::Displayable;
    if (gcnTileMode >= 13u && gcnTileMode <= 17u) return TileMode::Thin1D;
    return TileMode::Thin2D;
}

bool TextureCache::convertLinearToRgba8(GcnPixelFormat fmt, const u8* src, std::size_t srcBytes,
                                        u32 width, u32 height, std::vector<u8>& outRgba) {
    if (!src || width == 0 || height == 0) return false;
    if (isBlockCompressed(fmt)) {
        u32 bx = (width + 3u) / 4u;
        u32 by = (height + 3u) / 4u;
        std::size_t need = static_cast<std::size_t>(bx) * by * bytesPerTexelOrBlock(fmt);
        if (srcBytes < need) return false;
        return decodeBcnToRgba8(fmt, src, width, height, outRgba);
    }

    const std::size_t pxCount = static_cast<std::size_t>(width) * height;
    const u32 bpp = bytesPerTexelOrBlock(fmt);
    if (srcBytes < pxCount * bpp) return false;
    outRgba.resize(pxCount * 4u);

    switch (fmt) {
        case GcnPixelFormat::R8Unorm:
            for (std::size_t i = 0; i < pxCount; ++i) {
                u8 v = src[i];
                outRgba[i * 4 + 0] = v;
                outRgba[i * 4 + 1] = v;
                outRgba[i * 4 + 2] = v;
                outRgba[i * 4 + 3] = 255u;
            }
            return true;
        case GcnPixelFormat::R8G8Unorm:
            for (std::size_t i = 0; i < pxCount; ++i) {
                outRgba[i * 4 + 0] = src[i * 2 + 0];
                outRgba[i * 4 + 1] = src[i * 2 + 1];
                outRgba[i * 4 + 2] = 0u;
                outRgba[i * 4 + 3] = 255u;
            }
            return true;
        case GcnPixelFormat::R8G8B8A8Unorm:
        case GcnPixelFormat::R8G8B8A8Srgb:
            std::memcpy(outRgba.data(), src, pxCount * 4u);
            return true;
        case GcnPixelFormat::B8G8R8A8Unorm:
        case GcnPixelFormat::B8G8R8A8Srgb: {
            const u8* __restrict sp = src;
            u32* __restrict dp = reinterpret_cast<u32*>(outRgba.data());
            for (std::size_t i = 0; i < pxCount; ++i) {
                u32 px = 0;
                std::memcpy(&px, sp + i * 4u, 4);
                // Swap B and R while preserving G and A
                dp[i] = ((px & 0x000000FFu) << 16) | (px & 0xFF00FF00u) | ((px >> 16) & 0x000000FFu);
            }
            return true;
        }
        case GcnPixelFormat::R32Float:
        case GcnPixelFormat::D32Float:
            for (std::size_t i = 0; i < pxCount; ++i) {
                f32 fv = 0.0f;
                std::memcpy(&fv, src + i * 4u, 4);
                u8 c = floatToUnorm8(fv);
                outRgba[i * 4 + 0] = c;
                outRgba[i * 4 + 1] = c;
                outRgba[i * 4 + 2] = c;
                outRgba[i * 4 + 3] = 255u;
            }
            return true;
        case GcnPixelFormat::R32G32Float:
            for (std::size_t i = 0; i < pxCount; ++i) {
                f32 fx = 0.0f, fy = 0.0f;
                std::memcpy(&fx, src + i * 8u + 0, 4);
                std::memcpy(&fy, src + i * 8u + 4, 4);
                outRgba[i * 4 + 0] = floatToUnorm8(fx);
                outRgba[i * 4 + 1] = floatToUnorm8(fy);
                outRgba[i * 4 + 2] = 0u;
                outRgba[i * 4 + 3] = 255u;
            }
            return true;
        case GcnPixelFormat::R16G16B16A16Float:
            for (std::size_t i = 0; i < pxCount; ++i) {
                const u8* p = src + i * 8u;
                outRgba[i * 4 + 0] = floatToUnorm8(halfToFloat(readLE16(p + 0)));
                outRgba[i * 4 + 1] = floatToUnorm8(halfToFloat(readLE16(p + 2)));
                outRgba[i * 4 + 2] = floatToUnorm8(halfToFloat(readLE16(p + 4)));
                outRgba[i * 4 + 3] = floatToUnorm8(halfToFloat(readLE16(p + 6)));
            }
            return true;
        case GcnPixelFormat::R32G32B32A32Float:
            for (std::size_t i = 0; i < pxCount; ++i) {
                const u8* p = src + i * 16u;
                f32 r = 0, g = 0, b = 0, a = 1;
                std::memcpy(&r, p + 0, 4);
                std::memcpy(&g, p + 4, 4);
                std::memcpy(&b, p + 8, 4);
                std::memcpy(&a, p + 12, 4);
                outRgba[i * 4 + 0] = floatToUnorm8(r);
                outRgba[i * 4 + 1] = floatToUnorm8(g);
                outRgba[i * 4 + 2] = floatToUnorm8(b);
                outRgba[i * 4 + 3] = floatToUnorm8(a);
            }
            return true;
        default:
            return false;
    }
}

void TextureCache::evictIfNeededLocked(bool keepFront) {
    const std::size_t minKeep = keepFront ? 1u : 0u;
    while (usedBytes_ > maxBytes_ && lru_.size() > minKeep) {
        const auto& tail = lru_.back();
        usedBytes_ -= std::min(usedBytes_, tail.rgba8.size());
        map_.erase(tail.key);
        lru_.pop_back();
        stats_.evictions++;
    }
    stats_.usedBytes = usedBytes_;
    stats_.entryCount = lru_.size();
}

const CachedTexture* TextureCache::fetch(const MemoryManager& mem, const ImageResourceDesc& desc) {
    if (!desc.valid()) return nullptr;
    const u32 w = desc.width();
    const u32 h = desc.height();
    if (w == 0 || h == 0 || w > 2048u || h > 2048u) return nullptr;

    const GcnPixelFormat fmt = classifyImageFormat(desc.dataFormat(), desc.numFormat());
    if (fmt == GcnPixelFormat::Unknown) return nullptr;
    const TileMode tm = classifyTileMode(desc.tileMode());
    const bool bcn = isBlockCompressed(fmt);
    const u32 bpe = bytesPerTexelOrBlock(fmt);
    const u32 elemsW = bcn ? ((w + 3u) / 4u) : w;
    const u32 elemsH = bcn ? ((h + 3u) / 4u) : h;
    const u32 paddedW = (tm == TileMode::Linear) ? elemsW : alignUp(elemsW, tm == TileMode::Thin2D ? 32u : 8u);
    const u32 paddedH = (tm == TileMode::Linear) ? elemsH : alignUp(elemsH, tm == TileMode::Thin2D ? 32u : 8u);
    const std::size_t readBytes = static_cast<std::size_t>(paddedW) * paddedH * bpe;
    const std::size_t linearBytes = static_cast<std::size_t>(elemsW) * elemsH * bpe;
    if (readBytes == 0 || readBytes > 32u * 1024u * 1024u) return nullptr;

    std::lock_guard<std::mutex> lock(mutex_);
    if (tiledScratch_.size() < readBytes) tiledScratch_.resize(readBytes);
    if (!mem.readBytes(desc.baseAddr(), tiledScratch_.data(), readBytes)) {
        return nullptr;
    }
    const u64 contentHash = fastTextureHash64(tiledScratch_.data(), readBytes);
    const u64 key = makeTexKey(desc, fmt, tm);

    auto it = map_.find(key);
    if (it != map_.end() && it->second->contentHash == contentHash) {
        lru_.splice(lru_.begin(), lru_, it->second);
        stats_.hits++;
        return &(*it->second);
    }
    if (it != map_.end()) {
        usedBytes_ -= std::min(usedBytes_, it->second->rgba8.size());
        lru_.erase(it->second);
        map_.erase(it);
    }

    const u8* linearSrc = tiledScratch_.data();
    if (tm != TileMode::Linear) {
        if (linearScratch_.size() < linearBytes) linearScratch_.resize(linearBytes);
        std::memset(linearScratch_.data(), 0, linearBytes);
        detileSurface(tiledScratch_.data(), linearScratch_.data(), w, h, bpe, tm, bcn);
        linearSrc = linearScratch_.data();
    }

    CachedTexture entry{};
    entry.key = key;
    entry.contentHash = contentHash;
    entry.guestAddr = desc.baseAddr();
    entry.width = w;
    entry.height = h;
    entry.format = fmt;
    entry.tileMode = tm;
    entry.wasBcnDecoded = bcn;
    if (!convertLinearToRgba8(fmt, linearSrc, linearBytes, w, h, entry.rgba8)) {
        return nullptr;
    }

    usedBytes_ += entry.rgba8.size();
    lru_.push_front(std::move(entry));
    map_[key] = lru_.begin();
    stats_.misses++;
    if (bcn) stats_.bcnDecoded++;
    evictIfNeededLocked(true);
    return &lru_.front();
}

TextureCacheStats TextureCache::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

u32 TextureCache::preloadCommonTextures() {
    auto linearToSrgb8 = [](f32 c) -> u8 {
        c = std::clamp(c, 0.0f, 1.0f);
        const f32 s = (c <= 0.0031308f) ? (c * 12.92f)
                                        : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
        return static_cast<u8>(std::clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
    };

    auto insertProcedural = [&](u64 key, u32 w, u32 h, std::vector<u8>&& rgba) -> bool {
        if (map_.find(key) != map_.end()) return false;
        CachedTexture entry{};
        entry.key = key;
        entry.contentHash = fastTextureHash64(rgba.data(), rgba.size());
        entry.guestAddr = 0;
        entry.width = w;
        entry.height = h;
        entry.format = GcnPixelFormat::R8G8B8A8Unorm;
        entry.tileMode = TileMode::Linear;
        entry.wasBcnDecoded = false;
        entry.rgba8 = std::move(rgba);
        usedBytes_ += entry.rgba8.size();
        lru_.push_front(std::move(entry));
        map_[key] = lru_.begin();
        return true;
    };

    std::lock_guard<std::mutex> lock(mutex_);
    u32 warmed = 0;
    constexpr u64 kBaseKey = 0xF100000000000000ULL;

    // 1. 1x1 Opaque White (default fallback multiplier / UI quad tint)
    if (insertProcedural(kBaseKey + 1u, 1u, 1u, {255u, 255u, 255u, 255u})) warmed++;
    // 2. 1x1 Opaque Black (fade overlays / letterbox masks)
    if (insertProcedural(kBaseKey + 2u, 1u, 1u, {0u, 0u, 0u, 255u})) warmed++;
    // 3. 1x1 Transparent (empty sprite / disabled mask)
    if (insertProcedural(kBaseKey + 3u, 1u, 1u, {0u, 0u, 0u, 0u})) warmed++;
    // 4. 1x1 Flat Tangent-Space Normal (0.5, 0.5, 1.0, 1.0)
    if (insertProcedural(kBaseKey + 4u, 1u, 1u, {128u, 128u, 255u, 255u})) warmed++;

    // 5. 4x4 Ordered Bayer Dither Matrix (anti-banding on dark splash/loading gradients)
    {
        static constexpr u8 kBayer4[16] = {
             0u,  8u,  2u, 10u,
            12u,  4u, 14u,  6u,
             3u, 11u,  1u,  9u,
            15u,  7u, 13u,  5u
        };
        std::vector<u8> rgba(4u * 4u * 4u);
        for (std::size_t i = 0; i < 16u; ++i) {
            const u8 v = static_cast<u8>((kBayer4[i] * 255u + 7u) / 15u);
            rgba[i * 4u + 0u] = v;
            rgba[i * 4u + 1u] = v;
            rgba[i * 4u + 2u] = v;
            rgba[i * 4u + 3u] = 255u;
        }
        if (insertProcedural(kBaseKey + 5u, 4u, 4u, std::move(rgba))) warmed++;
    }

    // 6. 8x8 Neutral Checkerboard (loading tile / placeholder albedo)
    {
        std::vector<u8> rgba(8u * 8u * 4u);
        for (u32 y = 0; y < 8u; ++y) {
            for (u32 x = 0; x < 8u; ++x) {
                const u8 v = ((x + y) & 1u) ? 148u : 76u;
                const std::size_t off = (static_cast<std::size_t>(y) * 8u + x) * 4u;
                rgba[off + 0u] = v;
                rgba[off + 1u] = v;
                rgba[off + 2u] = v;
                rgba[off + 3u] = 255u;
            }
        }
        if (insertProcedural(kBaseKey + 6u, 8u, 8u, std::move(rgba))) warmed++;
    }

    // 7. 64x64 Soft Radial Glow / Vignette Sprite (particles, bloom halos, spinners)
    {
        std::vector<u8> rgba(64u * 64u * 4u);
        for (u32 y = 0; y < 64u; ++y) {
            for (u32 x = 0; x < 64u; ++x) {
                const f32 dx = (static_cast<f32>(x) + 0.5f) / 32.0f - 1.0f;
                const f32 dy = (static_cast<f32>(y) + 0.5f) / 32.0f - 1.0f;
                const f32 r = std::sqrt(dx * dx + dy * dy);
                const f32 falloff = std::clamp(1.0f - r, 0.0f, 1.0f);
                const f32 smooth = falloff * falloff * (3.0f - 2.0f * falloff);
                const u8 a = static_cast<u8>(std::clamp(smooth * 255.0f + 0.5f, 0.0f, 255.0f));
                const std::size_t off = (static_cast<std::size_t>(y) * 64u + x) * 4u;
                rgba[off + 0u] = 255u;
                rgba[off + 1u] = 255u;
                rgba[off + 2u] = 255u;
                rgba[off + 3u] = a;
            }
        }
        if (insertProcedural(kBaseKey + 7u, 64u, 64u, std::move(rgba))) warmed++;
    }

    // 8. 256x1 Linear -> sRGB Ramp LUT (post-FX gamma / loading fade ramps)
    {
        std::vector<u8> rgba(256u * 4u);
        for (u32 x = 0; x < 256u; ++x) {
            const u8 s = linearToSrgb8(static_cast<f32>(x) / 255.0f);
            rgba[x * 4u + 0u] = s;
            rgba[x * 4u + 1u] = s;
            rgba[x * 4u + 2u] = s;
            rgba[x * 4u + 3u] = 255u;
        }
        if (insertProcedural(kBaseKey + 8u, 256u, 1u, std::move(rgba))) warmed++;
    }

    evictIfNeededLocked(true);
    stats_.usedBytes = usedBytes_;
    stats_.entryCount = lru_.size();
    return warmed;
}

} // namespace gunther::gcn
