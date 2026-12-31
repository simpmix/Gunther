#include "gunther/gpu/texture_cache/bcn_decoder.h"
#include "gunther/common/endian.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace gunther::gcn {

namespace {

struct Color {
    u8 r = 0, g = 0, b = 0, a = 255;
};

Color rgb565ToColor(u16 c) {
    u8 r5 = static_cast<u8>((c >> 11) & 0x1Fu);
    u8 g6 = static_cast<u8>((c >> 5) & 0x3Fu);
    u8 b5 = static_cast<u8>(c & 0x1Fu);
    return Color{
        static_cast<u8>((r5 << 3) | (r5 >> 2)),
        static_cast<u8>((g6 << 2) | (g6 >> 4)),
        static_cast<u8>((b5 << 3) | (b5 >> 2)),
        255u,
    };
}

void decodeBc1Block(const u8* blk, Color out[16], bool punchThroughAlpha) {
    u16 c0 = readLE16(blk + 0);
    u16 c1 = readLE16(blk + 2);
    u32 bits = readLE32(blk + 4);
    Color pal[4];
    pal[0] = rgb565ToColor(c0);
    pal[1] = rgb565ToColor(c1);
    if (c0 > c1 || !punchThroughAlpha) {
        pal[2] = Color{
            static_cast<u8>((2u * pal[0].r + pal[1].r + 1u) / 3u),
            static_cast<u8>((2u * pal[0].g + pal[1].g + 1u) / 3u),
            static_cast<u8>((2u * pal[0].b + pal[1].b + 1u) / 3u),
            255u,
        };
        pal[3] = Color{
            static_cast<u8>((pal[0].r + 2u * pal[1].r + 1u) / 3u),
            static_cast<u8>((pal[0].g + 2u * pal[1].g + 1u) / 3u),
            static_cast<u8>((pal[0].b + 2u * pal[1].b + 1u) / 3u),
            255u,
        };
    } else {
        pal[2] = Color{
            static_cast<u8>((pal[0].r + pal[1].r) / 2u),
            static_cast<u8>((pal[0].g + pal[1].g) / 2u),
            static_cast<u8>((pal[0].b + pal[1].b) / 2u),
            255u,
        };
        pal[3] = Color{0, 0, 0, 0};
    }
    for (int i = 0; i < 16; ++i) {
        out[i] = pal[(bits >> (i * 2)) & 3u];
    }
}

void decodeBc4Channel(const u8* blk, u8 out[16]) {
    u8 a0 = blk[0];
    u8 a1 = blk[1];
    u8 pal[8];
    pal[0] = a0;
    pal[1] = a1;
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) {
            pal[i + 1] = static_cast<u8>(((7 - i) * a0 + i * a1 + 3) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            pal[i + 1] = static_cast<u8>(((5 - i) * a0 + i * a1 + 2) / 5);
        }
        pal[6] = 0;
        pal[7] = 255;
    }
    u64 idxBits = 0;
    for (int i = 0; i < 6; ++i) {
        idxBits |= static_cast<u64>(blk[2 + i]) << (i * 8);
    }
    for (int i = 0; i < 16; ++i) {
        out[i] = pal[(idxBits >> (i * 3)) & 7u];
    }
}

inline u32 readBits(const u8* data, u32& bitPos, u32 count) {
    const u32 byteIdx = bitPos >> 3;
    const u32 bitOff = bitPos & 7u;
    bitPos += count;
    // Fast unaligned read inside a 16-byte BC7 block (safe for count <= 25).
    const std::size_t avail = 16u - byteIdx;
    u64 w = 0;
    if (avail >= 8u) {
        std::memcpy(&w, data + byteIdx, 8);
    } else {
        std::memcpy(&w, data + byteIdx, avail);
    }
    return static_cast<u32>((w >> bitOff) & ((1ULL << count) - 1ULL));
}

void decodeBc7Block(const u8* blk, Color out[16]) {
    static constexpr u8 kWeights2[4] = {0, 21, 43, 64};
    static constexpr u8 kWeights3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
    static constexpr u8 kWeights4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

    // Clean-room BC7 Mode 4 (1 subset, 2-bit rotation, 1-bit idxSel, 5-bit RGB + 6-bit A, 2-bit + 3-bit indices).
    if ((blk[0] & 0x1Fu) == 0x10u) {
        u32 bp = 5;
        u32 rot = readBits(blk, bp, 2);
        u32 idxSel = readBits(blk, bp, 1);
        auto exp5 = [](u8 v5) -> u8 { return static_cast<u8>((v5 << 3) | (v5 >> 2)); };
        auto exp6 = [](u8 v6) -> u8 { return static_cast<u8>((v6 << 2) | (v6 >> 4)); };
        u8 r0 = exp5(static_cast<u8>(readBits(blk, bp, 5)));
        u8 r1 = exp5(static_cast<u8>(readBits(blk, bp, 5)));
        u8 g0 = exp5(static_cast<u8>(readBits(blk, bp, 5)));
        u8 g1 = exp5(static_cast<u8>(readBits(blk, bp, 5)));
        u8 b0 = exp5(static_cast<u8>(readBits(blk, bp, 5)));
        u8 b1 = exp5(static_cast<u8>(readBits(blk, bp, 5)));
        u8 a0 = exp6(static_cast<u8>(readBits(blk, bp, 6)));
        u8 a1 = exp6(static_cast<u8>(readBits(blk, bp, 6)));
        u32 idx2[16]{};
        u32 idx3[16]{};
        for (int i = 0; i < 16; ++i) idx2[i] = (i == 0) ? readBits(blk, bp, 1) : readBits(blk, bp, 2);
        for (int i = 0; i < 16; ++i) idx3[i] = (i == 0) ? readBits(blk, bp, 2) : readBits(blk, bp, 3);
        for (int i = 0; i < 16; ++i) {
            u32 wc = idxSel ? kWeights3[idx3[i] & 7u] : kWeights2[idx2[i] & 3u];
            u32 wa = idxSel ? kWeights2[idx2[i] & 3u] : kWeights3[idx3[i] & 7u];
            Color c{
                static_cast<u8>(((64u - wc) * r0 + wc * r1 + 32u) >> 6),
                static_cast<u8>(((64u - wc) * g0 + wc * g1 + 32u) >> 6),
                static_cast<u8>(((64u - wc) * b0 + wc * b1 + 32u) >> 6),
                static_cast<u8>(((64u - wa) * a0 + wa * a1 + 32u) >> 6),
            };
            if (rot == 1u) std::swap(c.r, c.a);
            else if (rot == 2u) std::swap(c.g, c.a);
            else if (rot == 3u) std::swap(c.b, c.a);
            out[i] = c;
        }
        return;
    }

    // Clean-room BC7 Mode 5 (1 subset, 2-bit rotation, 7-bit RGB + 8-bit A, separate 2-bit color/alpha indices).
    if ((blk[0] & 0x3Fu) == 0x20u) {
        u32 bp = 6;
        u32 rot = readBits(blk, bp, 2);
        auto exp7 = [](u8 v7) -> u8 { return static_cast<u8>((v7 << 1) | (v7 >> 6)); };
        u8 r0 = exp7(static_cast<u8>(readBits(blk, bp, 7)));
        u8 r1 = exp7(static_cast<u8>(readBits(blk, bp, 7)));
        u8 g0 = exp7(static_cast<u8>(readBits(blk, bp, 7)));
        u8 g1 = exp7(static_cast<u8>(readBits(blk, bp, 7)));
        u8 b0 = exp7(static_cast<u8>(readBits(blk, bp, 7)));
        u8 b1 = exp7(static_cast<u8>(readBits(blk, bp, 7)));
        u8 a0 = static_cast<u8>(readBits(blk, bp, 8));
        u8 a1 = static_cast<u8>(readBits(blk, bp, 8));
        u32 cIdx[16]{};
        u32 aIdx[16]{};
        for (int i = 0; i < 16; ++i) cIdx[i] = (i == 0) ? readBits(blk, bp, 1) : readBits(blk, bp, 2);
        for (int i = 0; i < 16; ++i) aIdx[i] = (i == 0) ? readBits(blk, bp, 1) : readBits(blk, bp, 2);
        for (int i = 0; i < 16; ++i) {
            u32 wc = kWeights2[cIdx[i] & 3u];
            u32 wa = kWeights2[aIdx[i] & 3u];
            Color c{
                static_cast<u8>(((64u - wc) * r0 + wc * r1 + 32u) >> 6),
                static_cast<u8>(((64u - wc) * g0 + wc * g1 + 32u) >> 6),
                static_cast<u8>(((64u - wc) * b0 + wc * b1 + 32u) >> 6),
                static_cast<u8>(((64u - wa) * a0 + wa * a1 + 32u) >> 6),
            };
            if (rot == 1u) std::swap(c.r, c.a);
            else if (rot == 2u) std::swap(c.g, c.a);
            else if (rot == 3u) std::swap(c.b, c.a);
            out[i] = c;
        }
        return;
    }

    // Full clean-room Mode 6 (1 subset, 7-bit RGB + 7-bit A + p-bit, 4-bit index) support
    // covers the vast majority of modern PS4 UI/albedo BC7 textures cleanly.
    if ((blk[0] & 0x7Fu) == 0x40u) {
        u32 bp = 7;
        u8 r0 = static_cast<u8>(readBits(blk, bp, 7));
        u8 r1 = static_cast<u8>(readBits(blk, bp, 7));
        u8 g0 = static_cast<u8>(readBits(blk, bp, 7));
        u8 g1 = static_cast<u8>(readBits(blk, bp, 7));
        u8 b0 = static_cast<u8>(readBits(blk, bp, 7));
        u8 b1 = static_cast<u8>(readBits(blk, bp, 7));
        u8 a0 = static_cast<u8>(readBits(blk, bp, 7));
        u8 a1 = static_cast<u8>(readBits(blk, bp, 7));
        u8 p0 = static_cast<u8>(readBits(blk, bp, 1));
        u8 p1 = static_cast<u8>(readBits(blk, bp, 1));
        auto expand8 = [](u8 v7, u8 p) -> u8 { return static_cast<u8>((v7 << 1) | p); };
        Color c0{expand8(r0, p0), expand8(g0, p0), expand8(b0, p0), expand8(a0, p0)};
        Color c1{expand8(r1, p1), expand8(g1, p1), expand8(b1, p1), expand8(a1, p1)};
        for (int i = 0; i < 16; ++i) {
            u32 idx = (i == 0) ? readBits(blk, bp, 3) : readBits(blk, bp, 4);
            u32 w = kWeights4[idx & 15u];
            out[i] = Color{
                static_cast<u8>(((64u - w) * c0.r + w * c1.r + 32u) >> 6),
                static_cast<u8>(((64u - w) * c0.g + w * c1.g + 32u) >> 6),
                static_cast<u8>(((64u - w) * c0.b + w * c1.b + 32u) >> 6),
                static_cast<u8>(((64u - w) * c0.a + w * c1.a + 32u) >> 6),
            };
        }
        return;
    }
    // Safe magenta-free neutral fallback for uncommon BC7 modes until GPU compute shader handles them.
    u8 avg = static_cast<u8>((blk[4] + blk[8] + blk[12]) / 3u);
    for (int i = 0; i < 16; ++i) out[i] = Color{avg, avg, avg, 255u};
}

} // namespace

bool decodeBcnToRgba8(GcnPixelFormat fmt, const u8* src, u32 width, u32 height, std::vector<u8>& outRgba) {
    if (!src || width == 0 || height == 0 || !isBlockCompressed(fmt)) return false;
    u32 blocksX = (width + 3u) / 4u;
    u32 blocksY = (height + 3u) / 4u;
    u32 blockBytes = bytesPerTexelOrBlock(fmt);
    outRgba.resize(static_cast<std::size_t>(width) * height * 4u);

    Color pixels[16];
    u8 alphaCh[16];
    u8 greenCh[16];

    for (u32 by = 0; by < blocksY; ++by) {
        for (u32 bx = 0; bx < blocksX; ++bx) {
            const u8* blk = src + static_cast<std::size_t>(by * blocksX + bx) * blockBytes;
            switch (fmt) {
                case GcnPixelFormat::BC1:
                    decodeBc1Block(blk, pixels, true);
                    break;
                case GcnPixelFormat::BC2: {
                    decodeBc1Block(blk + 8, pixels, false);
                    u64 aBits = readLE64(blk);
                    for (int i = 0; i < 16; ++i) {
                        u8 a4 = static_cast<u8>((aBits >> (i * 4)) & 0xFu);
                        pixels[i].a = static_cast<u8>((a4 << 4) | a4);
                    }
                    break;
                }
                case GcnPixelFormat::BC3:
                    decodeBc4Channel(blk, alphaCh);
                    decodeBc1Block(blk + 8, pixels, false);
                    for (int i = 0; i < 16; ++i) pixels[i].a = alphaCh[i];
                    break;
                case GcnPixelFormat::BC4:
                    decodeBc4Channel(blk, alphaCh);
                    for (int i = 0; i < 16; ++i) pixels[i] = Color{alphaCh[i], alphaCh[i], alphaCh[i], 255u};
                    break;
                case GcnPixelFormat::BC5:
                    decodeBc4Channel(blk, alphaCh);
                    decodeBc4Channel(blk + 8, greenCh);
                    for (int i = 0; i < 16; ++i) pixels[i] = Color{alphaCh[i], greenCh[i], 0u, 255u};
                    break;
                case GcnPixelFormat::BC7:
                    decodeBc7Block(blk, pixels);
                    break;
                default:
                    for (int i = 0; i < 16; ++i) pixels[i] = Color{128, 128, 128, 255};
                    break;
            }
            if (bx * 4u + 4u <= width && by * 4u + 4u <= height) {
                for (u32 py = 0; py < 4u; ++py) {
                    u8* dst = outRgba.data() + (static_cast<std::size_t>(by * 4u + py) * width + bx * 4u) * 4u;
                    std::memcpy(dst, &pixels[py * 4u], 16u);
                }
            } else {
                for (u32 py = 0; py < 4u; ++py) {
                    u32 dy = by * 4u + py;
                    if (dy >= height) continue;
                    for (u32 px = 0; px < 4u; ++px) {
                        u32 dx = bx * 4u + px;
                        if (dx >= width) continue;
                        u8* dst = outRgba.data() + (static_cast<std::size_t>(dy) * width + dx) * 4u;
                        std::memcpy(dst, &pixels[py * 4u + px], 4u);
                    }
                }
            }
        }
    }
    return true;
}

} // namespace gunther::gcn
