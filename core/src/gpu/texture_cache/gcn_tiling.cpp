#include "gunther/gpu/texture_cache/gcn_tiling.h"

#include <algorithm>
#include <cstring>

namespace gunther::gcn {

namespace {

// Standard AMD GCN 1.1 (Sea Islands / GFX7) 8x8 micro-tile Morton bit interleaving LUT.
// Maps (ly * 8 + lx) -> linear index in 0..63 within a micro-tile.
inline constexpr u8 kMicroTileLut8x8[64] = {
     0,  1,  4,  5, 16, 17, 20, 21,
     2,  3,  6,  7, 18, 19, 22, 23,
     8,  9, 12, 13, 24, 25, 28, 29,
    10, 11, 14, 15, 26, 27, 30, 31,
    32, 33, 36, 37, 48, 49, 52, 53,
    34, 35, 38, 39, 50, 51, 54, 55,
    40, 41, 44, 45, 56, 57, 60, 61,
    42, 43, 46, 47, 58, 59, 62, 63,
};

inline u64 computeTileBase(u32 tx, u32 ty, u32 tilesX, u32 macroTilesX, TileMode mode) {
    if (mode == TileMode::Thin1D || mode == TileMode::Displayable) {
        return (static_cast<u64>(ty) * tilesX + tx) * 64ULL;
    }
    // Thin2D: 4x4 macro-tile grouping (32x32 elements) with XOR bank swizzle.
    const u32 macroX = tx >> 2;
    const u32 macroY = ty >> 2;
    const u32 subX = tx & 3u;
    const u32 subY = ty & 3u;
    const u32 swizzledBank = (subX ^ (subY & 1u)) & 3u;
    const u32 subTileIdx = (subY << 2) | swizzledBank;
    return ((static_cast<u64>(macroY) * macroTilesX + macroX) * 16ULL + subTileIdx) * 64ULL;
}

template <u32 Bpe>
inline void detileTile(const u8* tiled, u8* linear,
                       u32 xBase, u32 yBase, u32 wLim, u32 hLim,
                       u32 elemsW, u64 tileBase) {
    for (u32 ly = 0; ly < hLim; ++ly) {
        const u32 y = yBase + ly;
        const u8* rowLut = kMicroTileLut8x8 + (ly << 3);
        const u64 linRow = static_cast<u64>(y) * elemsW + xBase;
        for (u32 lx = 0; lx < wLim; ++lx) {
            const u64 tiledOff = (tileBase + rowLut[lx]) * Bpe;
            const u64 linOff = (linRow + lx) * Bpe;
            if constexpr (Bpe == 4) {
                u32 v = 0;
                std::memcpy(&v, tiled + tiledOff, 4);
                std::memcpy(linear + linOff, &v, 4);
            } else if constexpr (Bpe == 8) {
                u64 v = 0;
                std::memcpy(&v, tiled + tiledOff, 8);
                std::memcpy(linear + linOff, &v, 8);
            } else {
                std::memcpy(linear + linOff, tiled + tiledOff, Bpe);
            }
        }
    }
}

template <u32 Bpe>
inline void tileTile(const u8* linear, u8* tiled,
                     u32 xBase, u32 yBase, u32 wLim, u32 hLim,
                     u32 elemsW, u64 tileBase) {
    for (u32 ly = 0; ly < hLim; ++ly) {
        const u32 y = yBase + ly;
        const u8* rowLut = kMicroTileLut8x8 + (ly << 3);
        const u64 linRow = static_cast<u64>(y) * elemsW + xBase;
        for (u32 lx = 0; lx < wLim; ++lx) {
            const u64 tiledOff = (tileBase + rowLut[lx]) * Bpe;
            const u64 linOff = (linRow + lx) * Bpe;
            if constexpr (Bpe == 4) {
                u32 v = 0;
                std::memcpy(&v, linear + linOff, 4);
                std::memcpy(tiled + tiledOff, &v, 4);
            } else if constexpr (Bpe == 8) {
                u64 v = 0;
                std::memcpy(&v, linear + linOff, 8);
                std::memcpy(tiled + tiledOff, &v, 8);
            } else {
                std::memcpy(tiled + tiledOff, linear + linOff, Bpe);
            }
        }
    }
}

} // namespace

void detileSurface(const u8* tiledSrc, u8* linearDst,
                   u32 width, u32 height,
                   u32 bytesPerElement,
                   TileMode mode,
                   bool isBlockCompressed) {
    if (!tiledSrc || !linearDst || width == 0 || height == 0 || bytesPerElement == 0) return;
    const u32 elemsW = isBlockCompressed ? ((width + 3u) / 4u) : width;
    const u32 elemsH = isBlockCompressed ? ((height + 3u) / 4u) : height;
    if (mode == TileMode::Linear) {
        std::memcpy(linearDst, tiledSrc, static_cast<std::size_t>(elemsW) * elemsH * bytesPerElement);
        return;
    }
    const u32 tilesX = (elemsW + 7u) / 8u;
    const u32 tilesY = (elemsH + 7u) / 8u;
    const u32 macroTilesX = (tilesX + 3u) / 4u;
    const u64 maxElems = static_cast<u64>(alignUp(elemsW, mode == TileMode::Thin2D ? 32u : 8u)) *
                         static_cast<u64>(alignUp(elemsH, mode == TileMode::Thin2D ? 32u : 8u));
    for (u32 ty = 0; ty < tilesY; ++ty) {
        const u32 yBase = ty << 3;
        const u32 hLim = std::min(8u, elemsH - yBase);
        for (u32 tx = 0; tx < tilesX; ++tx) {
            const u64 tileBase = computeTileBase(tx, ty, tilesX, macroTilesX, mode);
            if (tileBase + 64ULL > maxElems) continue;
            const u32 xBase = tx << 3;
            const u32 wLim = std::min(8u, elemsW - xBase);
            if (bytesPerElement == 4u) detileTile<4u>(tiledSrc, linearDst, xBase, yBase, wLim, hLim, elemsW, tileBase);
            else if (bytesPerElement == 8u) detileTile<8u>(tiledSrc, linearDst, xBase, yBase, wLim, hLim, elemsW, tileBase);
            else if (bytesPerElement == 16u) detileTile<16u>(tiledSrc, linearDst, xBase, yBase, wLim, hLim, elemsW, tileBase);
            else {
                for (u32 ly = 0; ly < hLim; ++ly) {
                    const u8* rowLut = kMicroTileLut8x8 + (ly << 3);
                    const u64 linRow = static_cast<u64>(yBase + ly) * elemsW + xBase;
                    for (u32 lx = 0; lx < wLim; ++lx) {
                        std::memcpy(linearDst + (linRow + lx) * bytesPerElement,
                                    tiledSrc + (tileBase + rowLut[lx]) * bytesPerElement, bytesPerElement);
                    }
                }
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
    const u32 elemsW = isBlockCompressed ? ((width + 3u) / 4u) : width;
    const u32 elemsH = isBlockCompressed ? ((height + 3u) / 4u) : height;
    if (mode == TileMode::Linear) {
        std::memcpy(tiledDst, linearSrc, static_cast<std::size_t>(elemsW) * elemsH * bytesPerElement);
        return;
    }
    const u32 tilesX = (elemsW + 7u) / 8u;
    const u32 tilesY = (elemsH + 7u) / 8u;
    const u32 macroTilesX = (tilesX + 3u) / 4u;
    const u64 maxElems = static_cast<u64>(alignUp(elemsW, mode == TileMode::Thin2D ? 32u : 8u)) *
                         static_cast<u64>(alignUp(elemsH, mode == TileMode::Thin2D ? 32u : 8u));
    for (u32 ty = 0; ty < tilesY; ++ty) {
        const u32 yBase = ty << 3;
        const u32 hLim = std::min(8u, elemsH - yBase);
        for (u32 tx = 0; tx < tilesX; ++tx) {
            const u64 tileBase = computeTileBase(tx, ty, tilesX, macroTilesX, mode);
            if (tileBase + 64ULL > maxElems) continue;
            const u32 xBase = tx << 3;
            const u32 wLim = std::min(8u, elemsW - xBase);
            if (bytesPerElement == 4u) tileTile<4u>(linearSrc, tiledDst, xBase, yBase, wLim, hLim, elemsW, tileBase);
            else if (bytesPerElement == 8u) tileTile<8u>(linearSrc, tiledDst, xBase, yBase, wLim, hLim, elemsW, tileBase);
            else if (bytesPerElement == 16u) tileTile<16u>(linearSrc, tiledDst, xBase, yBase, wLim, hLim, elemsW, tileBase);
            else {
                for (u32 ly = 0; ly < hLim; ++ly) {
                    const u8* rowLut = kMicroTileLut8x8 + (ly << 3);
                    const u64 linRow = static_cast<u64>(yBase + ly) * elemsW + xBase;
                    for (u32 lx = 0; lx < wLim; ++lx) {
                        std::memcpy(tiledDst + (tileBase + rowLut[lx]) * bytesPerElement,
                                    linearSrc + (linRow + lx) * bytesPerElement, bytesPerElement);
                    }
                }
            }
        }
    }
}

} // namespace gunther::gcn
