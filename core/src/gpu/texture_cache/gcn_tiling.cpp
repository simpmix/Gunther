#include "gunther/gpu/texture_cache/gcn_tiling.h"

#include <algorithm>
#include <cstring>

namespace gunther::gcn {

namespace {

// Standard AMD GCN 1.1 (Sea Islands / GFX7) 8x8 micro-tile Morton bit interleaving.
// Maps (x in 0..7, y in 0..7) -> linear index in 0..63 within a micro-tile.
inline u32 microTileIndex8x8(u32 x, u32 y) {
    // Element index bits for 32bpp/thin tiling: [y2 x2 y1 x1 y0 x0]
    u32 idx = ((x & 1u) << 0) | ((y & 1u) << 1) |
              ((x & 2u) << 1) | ((y & 2u) << 2) |
              ((x & 4u) << 2) | ((y & 4u) << 3);
    return idx;
}

// 2D thin macro-tile address computation using 4x4 micro-tile bank/pipe swizzling (clean-room GFX7).
inline u64 computeTiledElementOffset(u32 x, u32 y, u32 elemsW, u32 elemsH, TileMode mode) {
    if (mode == TileMode::Linear) {
        return static_cast<u64>(y) * elemsW + x;
    }
    const u32 microW = 8u;
    const u32 microH = 8u;
    const u32 tx = x / microW;
    const u32 ty = y / microH;
    const u32 lx = x & 7u;
    const u32 ly = y & 7u;
    const u32 microIdx = microTileIndex8x8(lx, ly);

    if (mode == TileMode::Thin1D || mode == TileMode::Displayable) {
        const u32 tilesX = (elemsW + microW - 1u) / microW;
        return (static_cast<u64>(ty) * tilesX + tx) * 64ULL + microIdx;
    }

    // Thin2D: 4x4 macro-tile grouping (32x32 elements) with XOR bank swizzle.
    (void)elemsH;
    const u32 macroX = tx / 4u;
    const u32 macroY = ty / 4u;
    const u32 subX = tx & 3u;
    const u32 subY = ty & 3u;
    const u32 swizzledBank = (subX ^ (subY & 1u)) & 3u;
    const u32 macroTilesX = (((elemsW + microW - 1u) / microW) + 3u) / 4u;
    const u32 subTileIdx = subY * 4u + swizzledBank;
    return ((static_cast<u64>(macroY) * macroTilesX + macroX) * 16ULL + subTileIdx) * 64ULL + microIdx;
}

} // namespace

void detileSurface(const u8* tiledSrc, u8* linearDst,
                   u32 width, u32 height,
                   u32 bytesPerElement,
                   TileMode mode,
                   bool isBlockCompressed) {
    if (!tiledSrc || !linearDst || width == 0 || height == 0 || bytesPerElement == 0) return;
    u32 elemsW = isBlockCompressed ? ((width + 3u) / 4u) : width;
    u32 elemsH = isBlockCompressed ? ((height + 3u) / 4u) : height;
    if (mode == TileMode::Linear) {
        std::memcpy(linearDst, tiledSrc, static_cast<std::size_t>(elemsW) * elemsH * bytesPerElement);
        return;
    }
    const u64 maxElems = static_cast<u64>(alignUp(elemsW, mode == TileMode::Thin2D ? 32u : 8u)) *
                         static_cast<u64>(alignUp(elemsH, mode == TileMode::Thin2D ? 32u : 8u));
    for (u32 y = 0; y < elemsH; ++y) {
        for (u32 x = 0; x < elemsW; ++x) {
            u64 srcElem = computeTiledElementOffset(x, y, elemsW, elemsH, mode);
            u64 dstElem = static_cast<u64>(y) * elemsW + x;
            if (srcElem < maxElems) {
                std::memcpy(linearDst + dstElem * bytesPerElement,
                            tiledSrc + srcElem * bytesPerElement,
                            bytesPerElement);
            }
        }
    }
}

void tileSurface(const u8* linearSrc, u8* tiledDst,
                 u32 width, u32 height,
                 u32 bytesPerElement,
                 TileMode mode,
                 bool isBlockCompressed) {
    if (!linearSrc || !tiledDst || width == 0 || height == 0 || bytesPerElement == 0) return;
    u32 elemsW = isBlockCompressed ? ((width + 3u) / 4u) : width;
    u32 elemsH = isBlockCompressed ? ((height + 3u) / 4u) : height;
    if (mode == TileMode::Linear) {
        std::memcpy(tiledDst, linearSrc, static_cast<std::size_t>(elemsW) * elemsH * bytesPerElement);
        return;
    }
    const u64 maxElems = static_cast<u64>(alignUp(elemsW, mode == TileMode::Thin2D ? 32u : 8u)) *
                         static_cast<u64>(alignUp(elemsH, mode == TileMode::Thin2D ? 32u : 8u));
    for (u32 y = 0; y < elemsH; ++y) {
        for (u32 x = 0; x < elemsW; ++x) {
            u64 srcElem = static_cast<u64>(y) * elemsW + x;
            u64 dstElem = computeTiledElementOffset(x, y, elemsW, elemsH, mode);
            if (dstElem < maxElems) {
                std::memcpy(tiledDst + dstElem * bytesPerElement,
                            linearSrc + srcElem * bytesPerElement,
                            bytesPerElement);
            }
        }
    }
}

} // namespace gunther::gcn
