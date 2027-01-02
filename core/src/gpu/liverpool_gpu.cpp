#include "gunther/gpu/liverpool_gpu.h"
#include "gunther/common/endian.h"
#include "gunther/common/logger.h"
#include "gunther/cpu/arm64_compat.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gunther {

namespace {

inline void unpackRGBA(u32 c, f32& r, f32& g, f32& b, f32& a) {
    r = static_cast<f32>(c & 0xFFu);
    g = static_cast<f32>((c >> 8) & 0xFFu);
    b = static_cast<f32>((c >> 16) & 0xFFu);
    a = static_cast<f32>((c >> 24) & 0xFFu);
}

inline f32 edgeFunc(f32 ax, f32 ay, f32 bx, f32 by, f32 px, f32 py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

inline void fastFillU32(u32* dst, std::size_t count, u32 val) {
    simd::fillU32(dst, count, val);
}

inline void fastClearDepth1(f32* dst, std::size_t count) {
    simd::clearDepthOne(dst, count);
}

// Fast exact integer divide-by-255 rounding: (x + 128 + ((x + 128) >> 8)) >> 8 == round(x / 255)
inline u32 div255(u32 x) {
    x += 128u;
    return (x + (x >> 8)) >> 8;
}

// Fast integer pixel blend helper: mode 0=opaque, 1=alpha blend, 2=additive
inline u32 blendPixel(u32 dst, u32 src, u32 mode) {
    if (mode == 0) return src | 0xFF000000u;
    const u32 sa = (src >> 24) & 0xFFu;
    if (mode == 2) {
        if (sa == 0u) return dst;
        u32 r = std::min(255u, (dst & 0xFFu) + div255((src & 0xFFu) * sa));
        u32 g = std::min(255u, ((dst >> 8) & 0xFFu) + div255(((src >> 8) & 0xFFu) * sa));
        u32 b = std::min(255u, ((dst >> 16) & 0xFFu) + div255(((src >> 16) & 0xFFu) * sa));
        return r | (g << 8) | (b << 16) | 0xFF000000u;
    }
    if (sa == 255u) return src | 0xFF000000u;
    if (sa == 0u) return dst;
    const u32 inv = 255u - sa;
    u32 r = div255((src & 0xFFu) * sa + (dst & 0xFFu) * inv);
    u32 g = div255(((src >> 8) & 0xFFu) * sa + ((dst >> 8) & 0xFFu) * inv);
    u32 b = div255(((src >> 16) & 0xFFu) * sa + ((dst >> 16) & 0xFFu) * inv);
    return r | (g << 8) | (b << 16) | 0xFF000000u;
}

inline u32 modulateColor(u32 tex, u32 tint) {
    if (tint == 0xFFFFFFFFu) return tex;
    u32 r = div255((tex & 0xFFu) * (tint & 0xFFu));
    u32 g = div255(((tex >> 8) & 0xFFu) * ((tint >> 8) & 0xFFu));
    u32 b = div255(((tex >> 16) & 0xFFu) * ((tint >> 16) & 0xFFu));
    u32 a = div255(((tex >> 24) & 0xFFu) * ((tint >> 24) & 0xFFu));
    return r | (g << 8) | (b << 16) | (a << 24);
}

} // namespace

LiverpoolGpu::LiverpoolGpu(MemoryManager& mem) : mem_(mem) {
    resizeFramebuffer(kDefaultWidth, kDefaultHeight);
}

void LiverpoolGpu::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    configRegs_.fill(0);
    contextRegs_.fill(0);
    shRegs_.fill(0);
    uconfigRegs_.fill(0);
    displayBuffers_ = {};
    numInstances_ = 1;
    indexType_ = 0;
    pm4OpcodeCounts_.fill(0);
    stats_ = GpuStats{};
    stats_.fbWidth = fbWidth_;
    stats_.fbHeight = fbHeight_;
    fastFillU32(backBuffer_.data(), backBuffer_.size(), 0xFF1A120Bu);
    fastClearDepth1(depthBuffer_.data(), depthBuffer_.size());
    backBufferClean_ = true;
    cleanColor_ = 0xFF1A120Bu;
    swapToFrontLocked();
}

void LiverpoolGpu::resizeFramebuffer(u32 width, u32 height) {
    std::lock_guard<std::mutex> lock(mutex_);
    fbWidth_ = std::clamp(width, 64u, 1920u);
    fbHeight_ = std::clamp(height, 64u, 1080u);
    std::size_t pixels = static_cast<std::size_t>(fbWidth_) * static_cast<std::size_t>(fbHeight_);
    backBuffer_.assign(pixels, 0xFF1A120Bu);
    depthBuffer_.assign(pixels, 1.0f);
    frontBuffer_.assign(pixels * 4u, 0);
    frontWidth_ = fbWidth_;
    frontHeight_ = fbHeight_;
    stats_.fbWidth = fbWidth_;
    stats_.fbHeight = fbHeight_;
    backBufferClean_ = true;
    cleanColor_ = 0xFF1A120Bu;
}

i32 LiverpoolGpu::registerBuffer(i32 index, VAddr addr, u32 width, u32 height, u32 pitch, u32 pixelFormat) {
    if (index < 0 || index >= static_cast<i32>(displayBuffers_.size())) {
        return SCE_KERNEL_ERROR_EINVAL;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    displayBuffers_[static_cast<std::size_t>(index)] = DisplayBuffer{addr, width, height, pitch, pixelFormat};
    LOG_DEBUG("gpu", "Registered VideoOut buffer[%d] addr=%llx %ux%u pitch=%u fmt=%x",
              index, static_cast<unsigned long long>(addr), width, height, pitch, pixelFormat);
    return SCE_OK;
}

void LiverpoolGpu::clearFramebuffer(u32 rgbaColor) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!backBufferClean_ || cleanColor_ != rgbaColor) {
        fastFillU32(backBuffer_.data(), backBuffer_.size(), rgbaColor);
        fastClearDepth1(depthBuffer_.data(), depthBuffer_.size());
        backBufferClean_ = true;
        cleanColor_ = rgbaColor;
    }
    stats_.clearOps++;
    stats_.lastClearColor = rgbaColor;
}

void LiverpoolGpu::submitCommandBuffer(VAddr dcbAddr, u32 sizeInBytes, int depth) {
    if (depth > 8 || dcbAddr == 0 || sizeInBytes < 4) return;
    u32 dwordsCount = sizeInBytes / 4u;
    if (dwordsCount > 65536u) dwordsCount = 65536u;

    std::lock_guard<std::mutex> lock(mutex_);
    pm4Scratch_.resize(dwordsCount);
    if (!mem_.readBytes(dcbAddr, pm4Scratch_.data(), static_cast<std::size_t>(dwordsCount) * 4u)) {
        LOG_WARN("gpu", "Failed reading PM4 command buffer at %llx (%u bytes)",
                 static_cast<unsigned long long>(dcbAddr), sizeInBytes);
        return;
    }

    if (depth == 0) {
        stats_.lastCommandBufferDwords = dwordsCount;
    }

    const u32* words = pm4Scratch_.data();
    u32 i = 0;
    while (i < dwordsCount) {
        u32 header = words[i++];
        u32 type = (header >> 30) & 3u;
        if (type == 2u) {
            stats_.pm4PacketsProcessed++;
            continue;
        }
        if (type != 3u) continue;
        u32 count = ((header >> 16) & 0x3FFFu) + 1u;
        u32 opcode = (header >> 8) & 0xFFu;
        if (i + count > dwordsCount) break;
        stats_.pm4PacketsProcessed++;
        stats_.lastPm4Op = pm4OpcodeName(opcode);
        pm4OpcodeCounts_[opcode & 0xFFu]++;
        executePacket(opcode, words + i, count, depth);
        i += count;
    }
}

void LiverpoolGpu::executePacket(u32 opcode, const u32* payload, u32 count, int depth) {
    switch (opcode) {
        case Pm4Opcode::IT_NOP:
        case Pm4Opcode::IT_CLEAR_STATE:
            if (opcode == Pm4Opcode::IT_CLEAR_STATE) {
                contextRegs_.fill(0);
                shRegs_.fill(0);
            }
            break;

        case Pm4Opcode::IT_SET_CONFIG_REG:
            if (count >= 1) {
                u32 reg = payload[0] & 0x3FFu;
                for (u32 k = 1; k < count && (reg + k - 1) < configRegs_.size(); ++k) {
                    configRegs_[reg + k - 1] = payload[k];
                }
            }
            break;

        case Pm4Opcode::IT_SET_CONTEXT_REG:
            if (count >= 1) {
                u32 reg = payload[0] & 0x3FFu;
                for (u32 k = 1; k < count && (reg + k - 1) < contextRegs_.size(); ++k) {
                    contextRegs_[reg + k - 1] = payload[k];
                }
                // Gunther fast-clear trigger: writing CB_COLOR0_CLEAR_WORD0 clears the backbuffer!
                if (reg <= LiverpoolReg::CB_COLOR0_CLEAR_WORD0 &&
                    (reg + count - 1) > LiverpoolReg::CB_COLOR0_CLEAR_WORD0) {
                    u32 clearColor = contextRegs_[LiverpoolReg::CB_COLOR0_CLEAR_WORD0];
                    if ((clearColor & 0xFF000000u) == 0) clearColor |= 0xFF000000u;
                    if (!backBufferClean_ || cleanColor_ != clearColor) {
                        fastFillU32(backBuffer_.data(), backBuffer_.size(), clearColor);
                        fastClearDepth1(depthBuffer_.data(), depthBuffer_.size());
                        backBufferClean_ = true;
                        cleanColor_ = clearColor;
                    }
                    stats_.clearOps++;
                    stats_.lastClearColor = clearColor;
                }
            }
            break;

        case Pm4Opcode::IT_SET_SH_REG:
            if (count >= 1) {
                u32 reg = payload[0] & 0x1FFu;
                for (u32 k = 1; k < count && (reg + k - 1) < shRegs_.size(); ++k) {
                    shRegs_[reg + k - 1] = payload[k];
                }
            }
            break;

        case Pm4Opcode::IT_SET_UCONFIG_REG:
            if (count >= 1) {
                u32 reg = payload[0] & 0x3FFu;
                for (u32 k = 1; k < count && (reg + k - 1) < uconfigRegs_.size(); ++k) {
                    uconfigRegs_[reg + k - 1] = payload[k];
                }
            }
            break;

        case Pm4Opcode::IT_NUM_INSTANCES:
            if (count >= 1) numInstances_ = std::max(1u, payload[0]);
            break;

        case Pm4Opcode::IT_INDEX_TYPE:
            if (count >= 1) indexType_ = payload[0];
            break;

        case Pm4Opcode::IT_DRAW_INDEX_AUTO:
            if (count >= 1) {
                u32 vertexCount = payload[0];
                u32 prim = uconfigRegs_[LiverpoolReg::VGT_PRIMITIVE_TYPE_UC];
                if (prim == 0) prim = contextRegs_[LiverpoolReg::VGT_PRIMITIVE_TYPE];
                if (prim == 0) prim = 4; // DI_PT_TRILIST
                executeDrawAuto(vertexCount, prim);
            }
            break;

        case Pm4Opcode::IT_DRAW_INDEX_OFFSET_2:
        case Pm4Opcode::IT_DRAW_INDEX_2:
            if (count >= 4) {
                const u32 indexOffset = (opcode == Pm4Opcode::IT_DRAW_INDEX_OFFSET_2) ? payload[0] : 0u;
                u32 indexCount = payload[1];
                VAddr indexAddr = static_cast<VAddr>(payload[2]) | (static_cast<VAddr>(payload[3]) << 32);
                VAddr vbAddr = static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_USER_DATA_VS0]) |
                               (static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_USER_DATA_VS0 + 1]) << 32);
                if (vbAddr != 0 && indexAddr != 0 && indexCount > 0 && indexCount <= 30000) {
                    bool is32 = (indexType_ == 1);
                    std::size_t idxElemSize = is32 ? 4u : 2u;
                    std::size_t idxBytes = static_cast<std::size_t>(indexCount) * idxElemSize;
                    indexScratch_.resize(idxBytes);
                    if (!mem_.readBytes(indexAddr, indexScratch_.data(), idxBytes)) break;

                    u64 maxIdx = 0;
                    bool anyOverflow = false;
                    const u8* idxBytesPtr = indexScratch_.data();
                    if (is32) {
                        for (u32 k = 0; k < indexCount; ++k) {
                            u64 effIdx = static_cast<u64>(readLE32(idxBytesPtr + static_cast<std::size_t>(k) * 4u)) +
                                         static_cast<u64>(indexOffset);
                            if (effIdx > 0xFFFFFFFFULL) { anyOverflow = true; continue; }
                            if (effIdx > maxIdx) maxIdx = effIdx;
                        }
                    } else {
                        for (u32 k = 0; k < indexCount; ++k) {
                            u64 effIdx = static_cast<u64>(readLE16(idxBytesPtr + static_cast<std::size_t>(k) * 2u)) +
                                         static_cast<u64>(indexOffset);
                            if (effIdx > maxIdx) maxIdx = effIdx;
                        }
                    }

                    // Batch-read dense vertex buffers in 1 lock; fall back to sparse per-vertex reads otherwise.
                    u64 vbCount = maxIdx + 1u;
                    bool batched = false;
                    if (!anyOverflow && maxIdx <= 65535u && vbCount <= static_cast<u64>(indexCount) * 4u + 64u) {
                        vbScratch_.resize(static_cast<std::size_t>(vbCount));
                        if (mem_.readBytes(vbAddr, vbScratch_.data(), static_cast<std::size_t>(vbCount) * sizeof(GpuVertex))) {
                            vertexScratch_.resize(indexCount);
                            const GpuVertex* __restrict srcVerts = vbScratch_.data();
                            GpuVertex* __restrict dstVerts = vertexScratch_.data();
                            if (is32) {
                                for (u32 k = 0; k < indexCount; ++k) {
                                    u32 idx = readLE32(idxBytesPtr + static_cast<std::size_t>(k) * 4u);
                                    dstVerts[k] = srcVerts[static_cast<std::size_t>(idx) + static_cast<std::size_t>(indexOffset)];
                                }
                            } else {
                                for (u32 k = 0; k < indexCount; ++k) {
                                    u32 idx = static_cast<u32>(readLE16(idxBytesPtr + static_cast<std::size_t>(k) * 2u));
                                    dstVerts[k] = srcVerts[static_cast<std::size_t>(idx) + static_cast<std::size_t>(indexOffset)];
                                }
                            }
                            batched = true;
                        }
                    }
                    if (!batched) {
                        vertexScratch_.clear();
                        if (vertexScratch_.capacity() < indexCount) vertexScratch_.reserve(indexCount);
                        for (u32 k = 0; k < indexCount; ++k) {
                            u32 idx = is32 ? readLE32(idxBytesPtr + static_cast<std::size_t>(k) * 4u)
                                           : static_cast<u32>(readLE16(idxBytesPtr + static_cast<std::size_t>(k) * 2u));
                            u64 effIdx = static_cast<u64>(idx) + static_cast<u64>(indexOffset);
                            if (effIdx > 0xFFFFFFFFULL) continue;
                            u64 byteOff = effIdx * sizeof(GpuVertex);
                            if (vbAddr + byteOff < vbAddr) continue;
                            GpuVertex v{};
                            if (mem_.read(vbAddr + byteOff, v)) vertexScratch_.push_back(v);
                        }
                    }
                    u32 prim = uconfigRegs_[LiverpoolReg::VGT_PRIMITIVE_TYPE_UC];
                    if (prim == 0) prim = contextRegs_[LiverpoolReg::VGT_PRIMITIVE_TYPE];
                    if (prim == 0) prim = 4u;
                    if (backend_) {
                        gpu::DrawCallState d{};
                        populateBackendDrawLocked(d, indexCount, prim, true, is32, indexAddr,
                                                  vertexScratch_.data(), static_cast<u32>(vertexScratch_.size()),
                                                  indexScratch_.data(), indexCount);
                        if (d.vsPgmAddr != 0 && d.psPgmAddr != 0) {
                            backend_->executeDraw(d);
                        }
                    }
                    backBufferClean_ = false;
                    const GpuVertex* verts = vertexScratch_.data();
                    const u32 vc = static_cast<u32>(vertexScratch_.size());
                    if (prim == 1u) {
                        i32 scMinX = 0, scMinY = 0, scMaxX = static_cast<i32>(fbWidth_) - 1, scMaxY = static_cast<i32>(fbHeight_) - 1;
                        computeScissorLocked(scMinX, scMinY, scMaxX, scMaxY);
                        f32 hw = static_cast<f32>(fbWidth_) * 0.5f, hh = static_cast<f32>(fbHeight_) * 0.5f;
                        const u32 blendMode = contextRegs_[LiverpoolReg::CB_BLEND0_CONTROL] & 3u;
                        for (u32 k = 0; k < vc; ++k) {
                            if (!std::isfinite(verts[k].x) || !std::isfinite(verts[k].y)) continue;
                            i32 px = static_cast<i32>((verts[k].x + 1.0f) * hw);
                            i32 py = static_cast<i32>((1.0f - verts[k].y) * hh);
                            if (px >= scMinX && px <= scMaxX && py >= scMinY && py <= scMaxY) {
                                std::size_t idx = static_cast<std::size_t>(py) * fbWidth_ + static_cast<std::size_t>(px);
                                backBuffer_[idx] = blendPixel(backBuffer_[idx], verts[k].colorRGBA, blendMode);
                            }
                            stats_.primitivesDrawn++;
                        }
                    } else if (prim == 2u) {
                        for (u32 k = 0; k + 1 < vc; k += 2) {
                            rasterizeLine(verts[k], verts[k + 1]);
                            stats_.primitivesDrawn++;
                        }
                    } else if (prim == 3u) {
                        for (u32 k = 0; k + 1 < vc; ++k) {
                            rasterizeLine(verts[k], verts[k + 1]);
                            stats_.primitivesDrawn++;
                        }
                    } else if (prim == 5u) {
                        for (u32 k = 1; k + 1 < vc; ++k) {
                            rasterizeTriangle(verts[0], verts[k], verts[k + 1], true);
                            stats_.primitivesDrawn++;
                        }
                    } else if (prim == 6u) {
                        for (u32 k = 0; k + 2 < vc; ++k) {
                            if ((k & 1u) == 0u) rasterizeTriangle(verts[k], verts[k + 1], verts[k + 2], true);
                            else rasterizeTriangle(verts[k + 1], verts[k], verts[k + 2], true);
                            stats_.primitivesDrawn++;
                        }
                    } else if (prim == 13u) {
                        for (u32 k = 0; k + 3 < vc; k += 4) {
                            rasterizeTriangle(verts[k], verts[k + 1], verts[k + 2], true);
                            rasterizeTriangle(verts[k], verts[k + 2], verts[k + 3], true);
                            stats_.primitivesDrawn += 2;
                        }
                    } else {
                        for (u32 k = 0; k + 2 < vc; k += 3) {
                            rasterizeTriangle(verts[k], verts[k + 1], verts[k + 2], true);
                            stats_.primitivesDrawn++;
                        }
                    }
                    stats_.drawCalls++;
                }
            }
            break;

        case Pm4Opcode::IT_DMA_DATA:
            if (count >= 6) {
                VAddr src = static_cast<VAddr>(payload[1]) | (static_cast<VAddr>(payload[2]) << 32);
                VAddr dst = static_cast<VAddr>(payload[3]) | (static_cast<VAddr>(payload[4]) << 32);
                u32 byteCount = payload[5] & 0x001FFFFFu;
                if (src != 0 && dst != 0 && byteCount > 0 && byteCount <= 16u * 1024u * 1024u) {
                    mem_.copyWithin(dst, src, byteCount);
                    stats_.dmaTransfers++;
                }
            }
            break;

        case Pm4Opcode::IT_INDIRECT_BUFFER:
            if (count >= 3) {
                VAddr ibAddr = static_cast<VAddr>(payload[0]) | (static_cast<VAddr>(payload[1] & 0xFFFFu) << 32);
                u32 ibDwords = payload[2] & 0xFFFFFu;
                stats_.indirectBuffers++;
                if (depth < 8 && ibAddr != 0 && ibDwords > 0 && ibDwords <= 32768) {
                    auto& words = ibScratch_[static_cast<std::size_t>(depth + 1)];
                    words.resize(ibDwords);
                    if (mem_.readBytes(ibAddr, words.data(), static_cast<std::size_t>(ibDwords) * 4u)) {
                        u32 p = 0;
                        while (p < ibDwords) {
                            u32 h = words[p++];
                            u32 type = (h >> 30) & 3u;
                            if (type == 2u) { stats_.pm4PacketsProcessed++; continue; }
                            if (type != 3u) continue;
                            u32 cnt = ((h >> 16) & 0x3FFFu) + 1u;
                            u32 op = (h >> 8) & 0xFFu;
                            if (p + cnt > ibDwords) break;
                            stats_.pm4PacketsProcessed++;
                            stats_.lastPm4Op = pm4OpcodeName(op);
                            pm4OpcodeCounts_[op & 0xFFu]++;
                            executePacket(op, words.data() + p, cnt, depth + 1);
                            p += cnt;
                        }
                    }
                }
            }
            break;

        case Pm4Opcode::IT_EVENT_WRITE_EOP:
            if (count >= 5) {
                VAddr addr = static_cast<VAddr>(payload[1]) | (static_cast<VAddr>(payload[2] & 0xFFFFu) << 32);
                u32 dataSel = (payload[2] >> 29) & 7u;
                if (addr != 0) {
                    if (dataSel == 1u) {
                        u32 val = payload[3];
                        mem_.write(addr, val);
                    } else if (dataSel == 2u) {
                        u64 val = static_cast<u64>(payload[3]) | (static_cast<u64>(payload[4]) << 32);
                        mem_.write(addr, val);
                    }
                }
            }
            break;

        case Pm4Opcode::IT_RELEASE_MEM:
            if (count >= 6) {
                VAddr addr = static_cast<VAddr>(payload[2]) | (static_cast<VAddr>(payload[3]) << 32);
                u64 val = static_cast<u64>(payload[4]) | (static_cast<u64>(payload[5]) << 32);
                if (addr != 0) mem_.write(addr, val);
            }
            break;

        case Pm4Opcode::IT_DRAW_SOLID_RECT:
            if (count >= 5) {
                f32 fx = 0, fy = 0, fw = 0, fh = 0;
                std::memcpy(&fx, &payload[0], 4);
                std::memcpy(&fy, &payload[1], 4);
                std::memcpy(&fw, &payload[2], 4);
                std::memcpy(&fh, &payload[3], 4);
                u32 col = payload[4];
                if (!std::isfinite(fx) || !std::isfinite(fy) || !std::isfinite(fw) || !std::isfinite(fh) ||
                    fw <= 0.0f || fh <= 0.0f) {
                    break;
                }
                i32 x0, y0, x1, y1;
                if (count >= 6 && (payload[5] & 1u)) {
                    // Normalized 0..640x360 virtual space scaled to actual framebuffer (resolution-independent!)
                    f32 sx = static_cast<f32>(fbWidth_) / 640.0f;
                    f32 sy = static_cast<f32>(fbHeight_) / 360.0f;
                    x0 = static_cast<i32>(std::floor(fx * sx));
                    y0 = static_cast<i32>(std::floor(fy * sy));
                    x1 = static_cast<i32>(std::ceil((fx + fw) * sx));
                    y1 = static_cast<i32>(std::ceil((fy + fh) * sy));
                } else {
                    f32 hw = static_cast<f32>(fbWidth_) * 0.5f;
                    f32 hh = static_cast<f32>(fbHeight_) * 0.5f;
                    x0 = static_cast<i32>(std::floor((fx + 1.0f) * hw));
                    y0 = static_cast<i32>(std::floor((1.0f - (fy + fh)) * hh));
                    x1 = static_cast<i32>(std::ceil((fx + fw + 1.0f) * hw));
                    y1 = static_cast<i32>(std::ceil((1.0f - fy) * hh));
                }
                i32 scMinX = 0, scMinY = 0, scMaxX = static_cast<i32>(fbWidth_) - 1, scMaxY = static_cast<i32>(fbHeight_) - 1;
                computeScissorLocked(scMinX, scMinY, scMaxX, scMaxY);
                x0 = std::max(x0, scMinX); y0 = std::max(y0, scMinY);
                x1 = std::min(x1 - 1, scMaxX); y1 = std::min(y1 - 1, scMaxY);
                if (x0 <= x1 && y0 <= y1) {
                    const u32 blendMode = contextRegs_[LiverpoolReg::CB_BLEND0_CONTROL] & 3u;
                    const u32 span = static_cast<u32>(x1 - x0 + 1);
                    if (blendMode == 0) {
                        u32 opaque = col | 0xFF000000u;
                        for (i32 y = y0; y <= y1; ++y) {
                            fastFillU32(backBuffer_.data() + static_cast<std::size_t>(y) * fbWidth_ + static_cast<std::size_t>(x0), span, opaque);
                        }
                    } else if (((col >> 24) & 0xFFu) != 0u) {
                        for (i32 y = y0; y <= y1; ++y) {
                            u32* dst = backBuffer_.data() + static_cast<std::size_t>(y) * fbWidth_ + static_cast<std::size_t>(x0);
                            for (u32 x = 0; x < span; ++x) dst[x] = blendPixel(dst[x], col, blendMode);
                        }
                    }
                    backBufferClean_ = false;
                    stats_.primitivesDrawn += 2;
                    stats_.drawCalls++;
                }
            }
            break;

        case Pm4Opcode::IT_DRAW_TEX_QUAD:
            if (count >= 12) {
                f32 fx = 0, fy = 0, fw = 0, fh = 0;
                std::memcpy(&fx, &payload[0], 4);
                std::memcpy(&fy, &payload[1], 4);
                std::memcpy(&fw, &payload[2], 4);
                std::memcpy(&fh, &payload[3], 4);
                VAddr texAddr = static_cast<VAddr>(payload[4]) | (static_cast<VAddr>(payload[5]) << 32);
                u32 texW = payload[6], texH = payload[7];
                u32 u0 = payload[8] & 0xFFFFu, v0 = (payload[8] >> 16) & 0xFFFFu;
                u32 u1 = payload[9] & 0xFFFFu, v1 = (payload[9] >> 16) & 0xFFFFu;
                u32 tint = payload[10];
                u32 flags = payload[11];
                if (!std::isfinite(fx) || !std::isfinite(fy) || !std::isfinite(fw) || !std::isfinite(fh) ||
                    texAddr == 0 || texW == 0 || texH == 0 || texW > 1024 || texH > 1024 || fw <= 0.0f || fh <= 0.0f) {
                    break;
                }
                u0 = std::min(u0, texW - 1u);
                v0 = std::min(v0, texH - 1u);
                if (u1 == 0) u1 = texW;
                if (v1 == 0) v1 = texH;
                u1 = std::clamp(u1, u0 + 1u, texW);
                v1 = std::clamp(v1, v0 + 1u, texH);

                f32 sx = (flags & 1u) ? (static_cast<f32>(fbWidth_) / 640.0f) : 1.0f;
                f32 sy = (flags & 1u) ? (static_cast<f32>(fbHeight_) / 360.0f) : 1.0f;
                i32 x0 = static_cast<i32>(std::clamp(std::floor(fx * sx), -16384.0f, 16384.0f));
                i32 y0 = static_cast<i32>(std::clamp(std::floor(fy * sy), -16384.0f, 16384.0f));
                i32 x1 = static_cast<i32>(std::clamp(std::ceil((fx + fw) * sx), -16384.0f, 16384.0f));
                i32 y1 = static_cast<i32>(std::clamp(std::ceil((fy + fh) * sy), -16384.0f, 16384.0f));
                i32 dx = std::max(1, x1 - x0), dy = std::max(1, y1 - y0);
                i32 scMinX = 0, scMinY = 0, scMaxX = static_cast<i32>(fbWidth_) - 1, scMaxY = static_cast<i32>(fbHeight_) - 1;
                computeScissorLocked(scMinX, scMinY, scMaxX, scMaxY);
                const i32 xStart = std::max(x0, scMinX);
                const i32 xEnd   = std::min(x1 - 1, scMaxX);
                const i32 yStart = std::max(y0, scMinY);
                const i32 yEnd   = std::min(y1 - 1, scMaxY);
                // Early-out before reading guest RAM for fully clipped sprites
                if (xStart > xEnd || yStart > yEnd) break;

                std::size_t texBytes = static_cast<std::size_t>(texW) * texH * 4u;
                rowScratch_.resize(static_cast<std::size_t>(texW) * texH);
                if (!mem_.readBytes(texAddr, rowScratch_.data(), texBytes)) break;

                const u32 blendMode = (flags & 4u) ? 2u : ((flags & 2u) ? 1u : (contextRegs_[LiverpoolReg::CB_BLEND0_CONTROL] & 3u));
                const bool bilinear = (flags & 8u) != 0;
                const bool noTint = (tint == 0xFFFFFFFFu);
                const u32 srcW = u1 - u0;
                const u32 srcH = v1 - v0;
                const u32* __restrict tex = rowScratch_.data();

                if (!bilinear) {
                    // 16.16 fixed-point stepping eliminates per-pixel integer divisions.
                    const u32 uStep = static_cast<u32>((static_cast<u64>(srcW) << 16) / static_cast<u64>(dx));
                    const u32 vStep = static_cast<u32>((static_cast<u64>(srcH) << 16) / static_cast<u64>(dy));
                    const u32 maxU = u1 - 1u;
                    const u32 maxV = v1 - 1u;
                    u32 vAcc = (v0 << 16) + static_cast<u32>(yStart - y0) * vStep;
                    const u32 uInit = (u0 << 16) + static_cast<u32>(xStart - x0) * uStep;
                    for (i32 y = yStart; y <= yEnd; ++y) {
                        const u32 ty = std::min(maxV, vAcc >> 16);
                        const u32* __restrict trow = tex + static_cast<std::size_t>(ty) * texW;
                        u32* __restrict fbRow = backBuffer_.data() + static_cast<std::size_t>(y) * fbWidth_;
                        u32 uAcc = uInit;
                        if (noTint && blendMode == 0u) {
                            for (i32 x = xStart; x <= xEnd; ++x) {
                                const u32 sample = trow[std::min(maxU, uAcc >> 16)];
                                uAcc += uStep;
                                if (sample >> 24) fbRow[x] = sample | 0xFF000000u;
                            }
                        } else if (noTint) {
                            for (i32 x = xStart; x <= xEnd; ++x) {
                                const u32 sample = trow[std::min(maxU, uAcc >> 16)];
                                uAcc += uStep;
                                if (sample >> 24) fbRow[x] = blendPixel(fbRow[x], sample, blendMode);
                            }
                        } else {
                            for (i32 x = xStart; x <= xEnd; ++x) {
                                const u32 rawTex = trow[std::min(maxU, uAcc >> 16)];
                                uAcc += uStep;
                                const u32 sample = modulateColor(rawTex, tint);
                                if (sample >> 24) fbRow[x] = blendPixel(fbRow[x], sample, blendMode);
                            }
                        }
                        vAcc += vStep;
                    }
                } else {
                    const f32 invDx = static_cast<f32>(srcW) / static_cast<f32>(dx);
                    const f32 invDy = static_cast<f32>(srcH) / static_cast<f32>(dy);
                    const f32 minU = static_cast<f32>(u0);
                    const f32 maxUf = static_cast<f32>(u1 - 1u);
                    const f32 minV = static_cast<f32>(v0);
                    const f32 maxVf = static_cast<f32>(v1 - 1u);
                    f32 fv = minV + (static_cast<f32>(yStart - y0) + 0.5f) * invDy - 0.5f;
                    const f32 fuStart = minU + (static_cast<f32>(xStart - x0) + 0.5f) * invDx - 0.5f;
                    for (i32 y = yStart; y <= yEnd; ++y) {
                        const f32 cv = std::clamp(fv, minV, maxVf);
                        const u32 iy0 = static_cast<u32>(cv);
                        const u32 iy1 = std::min(texH - 1u, iy0 + 1u);
                        const u32 wy = static_cast<u32>((cv - static_cast<f32>(iy0)) * 256.0f + 0.5f);
                        const u32 invWy = 256u - wy;
                        const u32* __restrict row0 = tex + static_cast<std::size_t>(iy0) * texW;
                        const u32* __restrict row1 = tex + static_cast<std::size_t>(iy1) * texW;
                        u32* __restrict fbRow = backBuffer_.data() + static_cast<std::size_t>(y) * fbWidth_;
                        f32 fu = fuStart;
                        for (i32 x = xStart; x <= xEnd; ++x) {
                            const f32 cu = std::clamp(fu, minU, maxUf);
                            const u32 ix0 = static_cast<u32>(cu);
                            const u32 ix1 = std::min(texW - 1u, ix0 + 1u);
                            const u32 wx = static_cast<u32>((cu - static_cast<f32>(ix0)) * 256.0f + 0.5f);
                            const u32 invWx = 256u - wx;
                            const u32 c00 = row0[ix0], c10 = row0[ix1];
                            const u32 c01 = row1[ix0], c11 = row1[ix1];
                            auto lerpCh = [&](int sh) -> u32 {
                                const u32 top = ((c00 >> sh) & 0xFFu) * invWx + ((c10 >> sh) & 0xFFu) * wx;
                                const u32 bot = ((c01 >> sh) & 0xFFu) * invWx + ((c11 >> sh) & 0xFFu) * wx;
                                return (top * invWy + bot * wy + 32768u) >> 16;
                            };
                            const u32 rawTex = lerpCh(0) | (lerpCh(8) << 8) | (lerpCh(16) << 16) | (lerpCh(24) << 24);
                            fu += invDx;
                            const u32 sample = noTint ? rawTex : modulateColor(rawTex, tint);
                            if (sample >> 24) fbRow[x] = blendPixel(fbRow[x], sample, blendMode);
                        }
                        fv += invDy;
                    }
                }
                backBufferClean_ = false;
                stats_.primitivesDrawn += 2;
                stats_.drawCalls++;
            }
            break;

        case Pm4Opcode::IT_DISPATCH_DIRECT:
            if (backend_ && count >= 3) {
                gpu::ComputeDispatchState disp{};
                disp.csPgmAddr = static_cast<VAddr>(shRegs_[0x000C]) | (static_cast<VAddr>(shRegs_[0x000D]) << 32);
                disp.groupsX = std::max(1u, payload[0]);
                disp.groupsY = std::max(1u, payload[1]);
                disp.groupsZ = std::max(1u, payload[2]);
                backend_->executeCompute(disp);
            }
            break;

        case Pm4Opcode::IT_EVENT_WRITE:
        case Pm4Opcode::IT_WAIT_REG_MEM:
        case Pm4Opcode::IT_SET_BASE:
        default:
            break;
    }
}

void LiverpoolGpu::populateBackendDrawLocked(gpu::DrawCallState& d, u32 vertexOrIndexCount, u32 prim,
                                             bool indexed, bool index32, VAddr indexAddr,
                                             const GpuVertex* verts, u32 vertexCount,
                                             const u8* indexData, u32 indexCount) const {
    d.vsPgmAddr = static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_PGM_LO_VS]) |
                  (static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_PGM_HI_VS]) << 32);
    d.psPgmAddr = static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_PGM_LO_PS]) |
                  (static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_PGM_HI_PS]) << 32);
    if (d.vsPgmAddr == 0 || d.psPgmAddr == 0) return;
    d.vertexOrIndexCount = vertexOrIndexCount;
    d.instanceCount = numInstances_;
    d.primitiveType = prim;
    d.indexed = indexed;
    d.index32 = index32;
    d.indexAddr = indexAddr;
    d.colorTargetBase = static_cast<VAddr>(contextRegs_[LiverpoolReg::CB_COLOR0_BASE]) << 8;
    d.blendMode = contextRegs_[LiverpoolReg::CB_BLEND0_CONTROL] & 3u;
    d.depthControl = contextRegs_[LiverpoolReg::DB_DEPTH_CONTROL];
    d.cullMode = contextRegs_[LiverpoolReg::PA_SU_SC_MODE_CNTL] & 7u;
    d.viewportWidth = fbWidth_;
    d.viewportHeight = fbHeight_;
    d.vertices = verts;
    d.vertexCount = vertexCount;
    d.indexData = indexData;
    d.indexCount = indexCount;
    gcn::ImageResourceDesc t0{};
    for (u32 w = 0; w < 8u; ++w) t0.words[w] = shRegs_[LiverpoolReg::SPI_SHADER_USER_DATA_PS0 + w];
    if (t0.valid() && t0.width() <= 2048u && t0.height() <= 2048u &&
        gcn::classifyImageFormat(t0.dataFormat(), t0.numFormat()) != gcn::GcnPixelFormat::Unknown) {
        d.textures[0] = t0;
    }
}

void LiverpoolGpu::executeDrawAuto(u32 vertexCount, u32 primitiveType) {
    if (vertexCount == 0 || vertexCount > 60000) return;
    // Fetch vertex stream pointer placed in SPI_SHADER_USER_DATA_VS0/1 (LO/HI)
    VAddr vbAddr = static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_USER_DATA_VS0]) |
                   (static_cast<VAddr>(shRegs_[LiverpoolReg::SPI_SHADER_USER_DATA_VS0 + 1]) << 32);
    if (vbAddr == 0) return;

    vertexScratch_.resize(vertexCount);
    if (!mem_.readBytes(vbAddr, vertexScratch_.data(), static_cast<std::size_t>(vertexCount) * sizeof(GpuVertex))) {
        return;
    }
    const GpuVertex* verts = vertexScratch_.data();

    if (backend_) {
        gpu::DrawCallState d{};
        populateBackendDrawLocked(d, vertexCount, primitiveType, false, false, 0,
                                  verts, vertexCount, nullptr, 0);
        if (d.vsPgmAddr != 0 && d.psPgmAddr != 0) {
            backend_->executeDraw(d);
        }
    }
    backBufferClean_ = false;

    stats_.drawCalls++;
    if (primitiveType == 1u /* DI_PT_POINTLIST */) {
        i32 scMinX = 0, scMinY = 0, scMaxX = static_cast<i32>(fbWidth_) - 1, scMaxY = static_cast<i32>(fbHeight_) - 1;
        computeScissorLocked(scMinX, scMinY, scMaxX, scMaxY);
        f32 hw = static_cast<f32>(fbWidth_) * 0.5f, hh = static_cast<f32>(fbHeight_) * 0.5f;
        const u32 blendMode = contextRegs_[LiverpoolReg::CB_BLEND0_CONTROL] & 3u;
        for (u32 i = 0; i < vertexCount; ++i) {
            if (!std::isfinite(verts[i].x) || !std::isfinite(verts[i].y)) continue;
            i32 px = static_cast<i32>((verts[i].x + 1.0f) * hw);
            i32 py = static_cast<i32>((1.0f - verts[i].y) * hh);
            if (px >= scMinX && px <= scMaxX && py >= scMinY && py <= scMaxY) {
                std::size_t idx = static_cast<std::size_t>(py) * fbWidth_ + static_cast<std::size_t>(px);
                backBuffer_[idx] = blendPixel(backBuffer_[idx], verts[i].colorRGBA, blendMode);
            }
            stats_.primitivesDrawn++;
        }
    } else if (primitiveType == 2u /* DI_PT_LINELIST */) {
        for (u32 i = 0; i + 1 < vertexCount; i += 2) {
            rasterizeLine(verts[i], verts[i + 1]);
            stats_.primitivesDrawn++;
        }
    } else if (primitiveType == 3u /* DI_PT_LINESTRIP */) {
        for (u32 i = 0; i + 1 < vertexCount; ++i) {
            rasterizeLine(verts[i], verts[i + 1]);
            stats_.primitivesDrawn++;
        }
    } else if (primitiveType == 5u /* DI_PT_TRIFAN */) {
        for (u32 i = 1; i + 1 < vertexCount; ++i) {
            rasterizeTriangle(verts[0], verts[i], verts[i + 1], true);
            stats_.primitivesDrawn++;
        }
    } else if (primitiveType == 6u /* DI_PT_TRISTRIP */) {
        for (u32 i = 0; i + 2 < vertexCount; ++i) {
            if ((i & 1) == 0) rasterizeTriangle(verts[i], verts[i + 1], verts[i + 2], true);
            else rasterizeTriangle(verts[i + 1], verts[i], verts[i + 2], true);
            stats_.primitivesDrawn++;
        }
    } else if (primitiveType == 13u /* DI_PT_QUADLIST */) {
        for (u32 i = 0; i + 3 < vertexCount; i += 4) {
            rasterizeTriangle(verts[i], verts[i + 1], verts[i + 2], true);
            rasterizeTriangle(verts[i], verts[i + 2], verts[i + 3], true);
            stats_.primitivesDrawn += 2;
        }
    } else {
        // DI_PT_TRILIST (default = 4)
        for (u32 i = 0; i + 2 < vertexCount; i += 3) {
            rasterizeTriangle(verts[i], verts[i + 1], verts[i + 2], true);
            stats_.primitivesDrawn++;
        }
    }
}

void LiverpoolGpu::drawTriangleList(const GpuVertex* verts, u32 vertexCount, bool depthTest) {
    if (!verts || vertexCount < 3) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (u32 i = 0; i + 2 < vertexCount; i += 3) {
        rasterizeTriangle(verts[i], verts[i + 1], verts[i + 2], depthTest);
        stats_.primitivesDrawn++;
    }
    backBufferClean_ = false;
    stats_.drawCalls++;
}

void LiverpoolGpu::drawLineList(const GpuVertex* verts, u32 vertexCount) {
    if (!verts || vertexCount < 2) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (u32 i = 0; i + 1 < vertexCount; i += 2) {
        rasterizeLine(verts[i], verts[i + 1]);
        stats_.primitivesDrawn++;
    }
    backBufferClean_ = false;
    stats_.drawCalls++;
}

void LiverpoolGpu::computeScissorLocked(i32& minX, i32& minY, i32& maxX, i32& maxY) const {
    i32 scMinX = 0, scMinY = 0;
    i32 scMaxX = static_cast<i32>(fbWidth_) - 1;
    i32 scMaxY = static_cast<i32>(fbHeight_) - 1;
    u32 tl = contextRegs_[LiverpoolReg::PA_SC_SCREEN_SCISSOR_TL];
    u32 br = contextRegs_[LiverpoolReg::PA_SC_SCREEN_SCISSOR_BR];
    if (br != 0 || tl != 0) {
        i32 tlX = static_cast<i32>(tl & 0x7FFFu);
        i32 tlY = static_cast<i32>((tl >> 16) & 0x7FFFu);
        i32 brX = static_cast<i32>(br & 0x7FFFu);
        i32 brY = static_cast<i32>((br >> 16) & 0x7FFFu);
        if (brX <= tlX || brY <= tlY) {
            minX = 1;
            maxX = 0;
            minY = 1;
            maxY = 0;
            return;
        }
        scMinX = std::max(0, tlX);
        scMinY = std::max(0, tlY);
        scMaxX = std::min(scMaxX, brX - 1);
        scMaxY = std::min(scMaxY, brY - 1);
    }
    minX = std::max(minX, scMinX);
    minY = std::max(minY, scMinY);
    maxX = std::min(maxX, scMaxX);
    maxY = std::min(maxY, scMaxY);
}

void LiverpoolGpu::rasterizeTriangle(const GpuVertex& v0, const GpuVertex& v1, const GpuVertex& v2, bool depthTest) {
    // Reject NaN/Inf vertices safely to prevent UB or unbounded raster loops
    if (!std::isfinite(v0.x) || !std::isfinite(v0.y) || !std::isfinite(v0.z) ||
        !std::isfinite(v1.x) || !std::isfinite(v1.y) || !std::isfinite(v1.z) ||
        !std::isfinite(v2.x) || !std::isfinite(v2.y) || !std::isfinite(v2.z)) {
        return;
    }

    // Fast frustum rejection in NDC [-1, 1] x [-1, 1] x [0, 1] before screen transform
    if ((v0.x < -1.0f && v1.x < -1.0f && v2.x < -1.0f) ||
        (v0.x >  1.0f && v1.x >  1.0f && v2.x >  1.0f) ||
        (v0.y < -1.0f && v1.y < -1.0f && v2.y < -1.0f) ||
        (v0.y >  1.0f && v1.y >  1.0f && v2.y >  1.0f) ||
        (v0.z <  0.0f && v1.z <  0.0f && v2.z <  0.0f) ||
        (v0.z >  1.0f && v1.z >  1.0f && v2.z >  1.0f)) {
        return;
    }

    // Early-out collapsed/degenerate triangles (e.g., triangle-strip stitch primitives) before transform.
    if ((v0.x == v1.x && v0.y == v1.y) ||
        (v1.x == v2.x && v1.y == v2.y) ||
        (v2.x == v0.x && v2.y == v0.y)) {
        return;
    }

    // Vertices are in NDC [-1, +1] for X, Y and [0, 1] for Z
    f32 hw = static_cast<f32>(fbWidth_) * 0.5f;
    f32 hh = static_cast<f32>(fbHeight_) * 0.5f;

    f32 x0 = (v0.x + 1.0f) * hw, y0 = (1.0f - v0.y) * hh, z0 = v0.z;
    f32 x1 = (v1.x + 1.0f) * hw, y1 = (1.0f - v1.y) * hh, z1 = v1.z;
    f32 x2 = (v2.x + 1.0f) * hw, y2 = (1.0f - v2.y) * hh, z2 = v2.z;

    f32 area = edgeFunc(x0, y0, x1, y1, x2, y2);
    if (!std::isfinite(area) || std::fabs(area) < 1e-4f) return;

    // Backface culling controlled by PA_SU_SC_MODE_CNTL (bit 0=CULL_FRONT, 1=CULL_BACK, 2=FACE 0:CCW/1:CW)
    u32 scMode = contextRegs_[LiverpoolReg::PA_SU_SC_MODE_CNTL];
    bool cwFront = (scMode & 0x4u) != 0;
    bool isFront = cwFront ? (area < 0.0f) : (area > 0.0f);
    if ((scMode & 0x2u) && !isFront) return;
    if ((scMode & 0x1u) && isFront) return;

    f32 fMinX = std::clamp(std::floor(std::min({x0, x1, x2})), -16384.0f, 16384.0f);
    f32 fMaxX = std::clamp(std::ceil(std::max({x0, x1, x2})), -16384.0f, 16384.0f);
    f32 fMinY = std::clamp(std::floor(std::min({y0, y1, y2})), -16384.0f, 16384.0f);
    f32 fMaxY = std::clamp(std::ceil(std::max({y0, y1, y2})), -16384.0f, 16384.0f);

    i32 minX = static_cast<i32>(fMinX);
    i32 maxX = static_cast<i32>(fMaxX);
    i32 minY = static_cast<i32>(fMinY);
    i32 maxY = static_cast<i32>(fMaxY);
    computeScissorLocked(minX, minY, maxX, maxY);
    if (minX > maxX || minY > maxY) return;

    const f32 invArea = 1.0f / area;

    // Fast path for flat-shaded triangles (identical vertex colors — avoids 3x per-pixel color interpolation)
    const u32 blendMode = contextRegs_[LiverpoolReg::CB_BLEND0_CONTROL] & 3u;
    const u32 depthCtl = contextRegs_[LiverpoolReg::DB_DEPTH_CONTROL];
    const bool depthOverride = (depthCtl & 0x8000u) != 0;
    const bool effDepthTest = depthOverride ? ((depthCtl & 1u) != 0) : depthTest;
    const bool effDepthWrite = depthOverride ? ((depthCtl & 2u) != 0) : effDepthTest;
    const bool flatColor = (v0.colorRGBA == v1.colorRGBA) && (v1.colorRGBA == v2.colorRGBA);
    const u32 flatRGBA = (blendMode == 0) ? (v0.colorRGBA | 0xFF000000u) : v0.colorRGBA;

    // Incremental barycentric edge stepping + incremental depth/color stepping
    const f32 dw0dx = (y2 - y1) * invArea, dw0dy = (x1 - x2) * invArea;
    const f32 dw1dx = (y0 - y2) * invArea, dw1dy = (x2 - x0) * invArea;
    const f32 dw2dx = (y1 - y0) * invArea, dw2dy = (x0 - x1) * invArea;
    const f32 startX = static_cast<f32>(minX) + 0.5f;
    const f32 startY = static_cast<f32>(minY) + 0.5f;
    f32 w0Row = edgeFunc(x1, y1, x2, y2, startX, startY) * invArea;
    f32 w1Row = edgeFunc(x2, y2, x0, y0, startX, startY) * invArea;
    f32 w2Row = edgeFunc(x0, y0, x1, y1, startX, startY) * invArea;

    const f32 dzdx = dw0dx * z0 + dw1dx * z1 + dw2dx * z2;
    const f32 dzdy = dw0dy * z0 + dw1dy * z1 + dw2dy * z2;
    f32 zRow = w0Row * z0 + w1Row * z1 + w2Row * z2;
    const bool zAlwaysInRange = (z0 >= 0.0f && z0 <= 1.0f && z1 >= 0.0f && z1 <= 1.0f && z2 >= 0.0f && z2 <= 1.0f);

    u32* __restrict fb = backBuffer_.data();
    f32* __restrict db = depthBuffer_.data();
    const std::size_t fbW = static_cast<std::size_t>(fbWidth_);

    // Helper: tighten [rowMinX, rowMaxX] analytically for a single convex half-space edge (w >= 0).
    // Returns false if the entire scanline misses the half-space.
    auto clipEdgeSpan = [&](f32 wStart, f32 dwdx, i32& xL, i32& xR) -> bool {
        if (dwdx > 1e-8f) {
            if (wStart < 0.0f) {
                f32 shift = std::ceil((-wStart) / dwdx);
                if (shift > static_cast<f32>(xR - minX + 1)) return false;
                if (shift > 0.0f) xL = std::max(xL, minX + static_cast<i32>(shift));
            }
        } else if (dwdx < -1e-8f) {
            if (wStart < 0.0f) return false;
            f32 shift = std::floor((-wStart) / dwdx);
            if (shift >= 0.0f && shift < static_cast<f32>(xR - minX)) {
                xR = std::min(xR, minX + static_cast<i32>(shift));
            }
        } else if (wStart < 0.0f) {
            return false;
        }
        return xL <= xR;
    };

    if (flatColor) {
        if (effDepthTest && effDepthWrite && blendMode == 0 && zAlwaysInRange) {
            for (i32 y = minY; y <= maxY; ++y) {
                i32 xL = minX, xR = maxX;
                if (clipEdgeSpan(w0Row, dw0dx, xL, xR) &&
                    clipEdgeSpan(w1Row, dw1dx, xL, xR) &&
                    clipEdgeSpan(w2Row, dw2dx, xL, xR)) {
                    const std::size_t row = static_cast<std::size_t>(y) * fbW;
                    f32 z = zRow + static_cast<f32>(xL - minX) * dzdx;
                    for (i32 x = xL; x <= xR; ++x) {
                        std::size_t idx = row + static_cast<std::size_t>(x);
                        if (z < db[idx]) {
                            db[idx] = z;
                            fb[idx] = flatRGBA;
                        }
                        z += dzdx;
                    }
                }
                w0Row += dw0dy;
                w1Row += dw1dy;
                w2Row += dw2dy;
                zRow += dzdy;
            }
            return;
        }
        for (i32 y = minY; y <= maxY; ++y) {
            i32 xL = minX, xR = maxX;
            if (clipEdgeSpan(w0Row, dw0dx, xL, xR) &&
                clipEdgeSpan(w1Row, dw1dx, xL, xR) &&
                clipEdgeSpan(w2Row, dw2dx, xL, xR)) {
                const std::size_t row = static_cast<std::size_t>(y) * fbW;
                f32 z = zRow + static_cast<f32>(xL - minX) * dzdx;
                for (i32 x = xL; x <= xR; ++x) {
                    std::size_t idx = row + static_cast<std::size_t>(x);
                    if ((!effDepthTest || z < db[idx]) && z >= 0.0f && z <= 1.0f) {
                        if (effDepthWrite) db[idx] = z;
                        fb[idx] = blendPixel(fb[idx], flatRGBA, blendMode);
                    }
                    z += dzdx;
                }
            }
            w0Row += dw0dy;
            w1Row += dw1dy;
            w2Row += dw2dy;
            zRow += dzdy;
        }
        return;
    }

    f32 r0, g0, b0, a0, r1, g1, b1, a1, r2, g2, b2, a2;
    unpackRGBA(v0.colorRGBA, r0, g0, b0, a0);
    unpackRGBA(v1.colorRGBA, r1, g1, b1, a1);
    unpackRGBA(v2.colorRGBA, r2, g2, b2, a2);
    const f32 drdx = dw0dx * r0 + dw1dx * r1 + dw2dx * r2;
    const f32 drdy = dw0dy * r0 + dw1dy * r1 + dw2dy * r2;
    const f32 dgdx = dw0dx * g0 + dw1dx * g1 + dw2dx * g2;
    const f32 dgdy = dw0dy * g0 + dw1dy * g1 + dw2dy * g2;
    const f32 dbdx = dw0dx * b0 + dw1dx * b1 + dw2dx * b2;
    const f32 dbdy = dw0dy * b0 + dw1dy * b1 + dw2dy * b2;
    const f32 dadx = dw0dx * a0 + dw1dx * a1 + dw2dx * a2;
    const f32 dady = dw0dy * a0 + dw1dy * a1 + dw2dy * a2;
    f32 rRow = w0Row * r0 + w1Row * r1 + w2Row * r2;
    f32 gRow = w0Row * g0 + w1Row * g1 + w2Row * g2;
    f32 bRow = w0Row * b0 + w1Row * b1 + w2Row * b2;
    f32 aRow = w0Row * a0 + w1Row * a1 + w2Row * a2;

    if (effDepthTest && effDepthWrite && blendMode == 0 && zAlwaysInRange) {
        for (i32 y = minY; y <= maxY; ++y) {
            i32 xL = minX, xR = maxX;
            if (clipEdgeSpan(w0Row, dw0dx, xL, xR) &&
                clipEdgeSpan(w1Row, dw1dx, xL, xR) &&
                clipEdgeSpan(w2Row, dw2dx, xL, xR)) {
                const std::size_t row = static_cast<std::size_t>(y) * fbW;
                const f32 dx = static_cast<f32>(xL - minX);
                f32 z = zRow + dx * dzdx;
                f32 r = rRow + dx * drdx;
                f32 g = gRow + dx * dgdx;
                f32 b = bRow + dx * dbdx;
                for (i32 x = xL; x <= xR; ++x) {
                    std::size_t idx = row + static_cast<std::size_t>(x);
                    if (z < db[idx]) {
                        db[idx] = z;
                        u32 ri = r <= 0.0f ? 0u : (r >= 255.0f ? 255u : static_cast<u32>(r));
                        u32 gi = g <= 0.0f ? 0u : (g >= 255.0f ? 255u : static_cast<u32>(g));
                        u32 bi = b <= 0.0f ? 0u : (b >= 255.0f ? 255u : static_cast<u32>(b));
                        fb[idx] = ri | (gi << 8) | (bi << 16) | 0xFF000000u;
                    }
                    z += dzdx;
                    r += drdx;
                    g += dgdx;
                    b += dbdx;
                }
            }
            w0Row += dw0dy;
            w1Row += dw1dy;
            w2Row += dw2dy;
            zRow += dzdy;
            rRow += drdy;
            gRow += dgdy;
            bRow += dbdy;
        }
        return;
    }

    for (i32 y = minY; y <= maxY; ++y) {
        i32 xL = minX, xR = maxX;
        if (clipEdgeSpan(w0Row, dw0dx, xL, xR) &&
            clipEdgeSpan(w1Row, dw1dx, xL, xR) &&
            clipEdgeSpan(w2Row, dw2dx, xL, xR)) {
            const std::size_t row = static_cast<std::size_t>(y) * fbW;
            const f32 dx = static_cast<f32>(xL - minX);
            f32 z = zRow + dx * dzdx;
            f32 r = rRow + dx * drdx;
            f32 g = gRow + dx * dgdx;
            f32 b = bRow + dx * dbdx;
            f32 a = aRow + dx * dadx;
            for (i32 x = xL; x <= xR; ++x) {
                std::size_t idx = row + static_cast<std::size_t>(x);
                if ((!effDepthTest || z < db[idx]) && z >= 0.0f && z <= 1.0f) {
                    if (effDepthWrite) db[idx] = z;
                    u32 ri = r <= 0.0f ? 0u : (r >= 255.0f ? 255u : static_cast<u32>(r));
                    u32 gi = g <= 0.0f ? 0u : (g >= 255.0f ? 255u : static_cast<u32>(g));
                    u32 bi = b <= 0.0f ? 0u : (b >= 255.0f ? 255u : static_cast<u32>(b));
                    u32 ai = (blendMode == 0) ? 255u : (a <= 0.0f ? 0u : (a >= 255.0f ? 255u : static_cast<u32>(a)));
                    u32 srcCol = ri | (gi << 8) | (bi << 16) | (ai << 24);
                    fb[idx] = blendPixel(fb[idx], srcCol, blendMode);
                }
                z += dzdx;
                r += drdx;
                g += dgdx;
                b += dbdx;
                a += dadx;
            }
        }
        w0Row += dw0dy;
        w1Row += dw1dy;
        w2Row += dw2dy;
        zRow += dzdy;
        rRow += drdy;
        gRow += dgdy;
        bRow += dbdy;
        aRow += dady;
    }
}

void LiverpoolGpu::rasterizeLine(const GpuVertex& v0, const GpuVertex& v1) {
    if (!std::isfinite(v0.x) || !std::isfinite(v0.y) || !std::isfinite(v1.x) || !std::isfinite(v1.y)) {
        return;
    }
    f32 hw = static_cast<f32>(fbWidth_) * 0.5f;
    f32 hh = static_cast<f32>(fbHeight_) * 0.5f;
    i32 x0 = static_cast<i32>(std::clamp((v0.x + 1.0f) * hw, -4096.0f, 4096.0f));
    i32 y0 = static_cast<i32>(std::clamp((1.0f - v0.y) * hh, -4096.0f, 4096.0f));
    i32 x1 = static_cast<i32>(std::clamp((v1.x + 1.0f) * hw, -4096.0f, 4096.0f));
    i32 y1 = static_cast<i32>(std::clamp((1.0f - v1.y) * hh, -4096.0f, 4096.0f));
    i32 scMinX = 0, scMinY = 0, scMaxX = static_cast<i32>(fbWidth_) - 1, scMaxY = static_cast<i32>(fbHeight_) - 1;
    computeScissorLocked(scMinX, scMinY, scMaxX, scMaxY);
    if (std::max(x0, x1) < scMinX || std::min(x0, x1) > scMaxX ||
        std::max(y0, y1) < scMinY || std::min(y0, y1) > scMaxY) {
        return;
    }
    i32 dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    i32 dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    i32 err = dx + dy;
    u32 col = v0.colorRGBA | 0xFF000000u;
    for (int step = 0; step < 4096; ++step) {
        if (x0 >= scMinX && x0 <= scMaxX && y0 >= scMinY && y0 <= scMaxY) {
            backBuffer_[static_cast<std::size_t>(y0) * fbWidth_ + static_cast<std::size_t>(x0)] = col;
        }
        if (x0 == x1 && y0 == y1) break;
        i32 e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void LiverpoolGpu::presentVideoOutBuffer(i32 bufferIndex, bool preferGuestMemory) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (preferGuestMemory && bufferIndex >= 0 && bufferIndex < static_cast<i32>(displayBuffers_.size())) {
        const auto& db = displayBuffers_[static_cast<std::size_t>(bufferIndex)];
        if (db.address != 0 && db.width > 0 && db.height > 0) {
            u32 srcW = std::min(db.width, 1920u);
            u32 srcH = std::min(db.height, 1080u);
            u32 pitch = db.pitch >= srcW ? db.pitch : srcW;
            if (srcW != fbWidth_ || srcH != fbHeight_) {
                fbWidth_ = srcW;
                fbHeight_ = srcH;
                std::size_t px = static_cast<std::size_t>(fbWidth_) * fbHeight_;
                backBuffer_.assign(px, 0xFF000000u);
                depthBuffer_.assign(px, 1.0f);
                stats_.fbWidth = fbWidth_;
                stats_.fbHeight = fbHeight_;
            }
            bool isBgra = (db.pixelFormat == 0x80000000u);
            rowScratch_.resize(srcW);
            u32* rowPtr = rowScratch_.data();
            const std::size_t rowBytes = static_cast<std::size_t>(srcW) * 4u;
            const u64 tlbGen = mem_.tlbGeneration();
            for (u32 y = 0; y < srcH; ++y) {
                VAddr rowAddr = db.address + static_cast<u64>(y) * pitch * 4u;
                const u32* srcRow = rowPtr;
                if ((rowAddr & kPageMask) + rowBytes <= kPageSize) {
                    if (u8* hp = mem_.tlbLookupFast(rowAddr >> 12, tlbGen)) {
                        srcRow = reinterpret_cast<const u32*>(hp + (rowAddr & kPageMask));
                    } else break;
                } else if (!mem_.readBytes(rowAddr, rowPtr, rowBytes)) {
                    break;
                }
                u32* __restrict dst = backBuffer_.data() + static_cast<std::size_t>(y) * fbWidth_;
                simd::copyRowForceAlpha(dst, srcRow, srcW, isBgra);
            }
            backBufferClean_ = false;
        }
    }
    swapToFrontLocked();
}

void LiverpoolGpu::presentDirect() {
    std::lock_guard<std::mutex> lock(mutex_);
    swapToFrontLocked();
}

void LiverpoolGpu::swapToFrontLocked() {
    std::size_t bytes = backBuffer_.size() * 4u;
    if (frontBuffer_.size() != bytes) {
        frontBuffer_.resize(bytes);
    }
    std::memcpy(frontBuffer_.data(), backBuffer_.data(), bytes);
    frontWidth_ = fbWidth_;
    frontHeight_ = fbHeight_;
    frontFrameId_++;
    stats_.framesPresented++;
}

void LiverpoolGpu::copyFrontBuffer(std::vector<u8>& outRgba, u32& outWidth, u32& outHeight, u64& outFrameId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    outRgba = frontBuffer_;
    outWidth = frontWidth_;
    outHeight = frontHeight_;
    outFrameId = frontFrameId_;
}

u64 LiverpoolGpu::frameId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return frontFrameId_;
}

GpuStats LiverpoolGpu::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

u32 LiverpoolGpu::contextReg(u32 offset) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return offset < contextRegs_.size() ? contextRegs_[offset] : 0;
}

u32 LiverpoolGpu::shReg(u32 offset) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return offset < shRegs_.size() ? shRegs_[offset] : 0;
}

std::vector<Pm4OpStat> LiverpoolGpu::topPm4Opcodes(std::size_t maxCount) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Pm4OpStat> out;
    for (u32 op = 0; op < 256; ++op) {
        if (pm4OpcodeCounts_[op] > 0) {
            out.push_back(Pm4OpStat{op, pm4OpcodeName(op), pm4OpcodeCounts_[op]});
        }
    }
    std::sort(out.begin(), out.end(), [](const Pm4OpStat& a, const Pm4OpStat& b) {
        return a.count > b.count;
    });
    if (out.size() > maxCount) out.resize(maxCount);
    return out;
}

GpuStateSnapshot LiverpoolGpu::captureSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    GpuStateSnapshot s;
    s.fbWidth = fbWidth_;
    s.fbHeight = fbHeight_;
    s.backBuffer = backBuffer_;
    s.depthBuffer = depthBuffer_;
    s.configRegs = configRegs_;
    s.contextRegs = contextRegs_;
    s.shRegs = shRegs_;
    s.uconfigRegs = uconfigRegs_;
    s.displayBuffers = displayBuffers_;
    s.numInstances = numInstances_;
    s.indexType = indexType_;
    s.lastClearColor = stats_.lastClearColor;
    return s;
}

void LiverpoolGpu::restoreSnapshot(const GpuStateSnapshot& snap) {
    std::lock_guard<std::mutex> lock(mutex_);
    fbWidth_ = std::clamp(snap.fbWidth, 64u, 1920u);
    fbHeight_ = std::clamp(snap.fbHeight, 64u, 1080u);
    std::size_t expected = static_cast<std::size_t>(fbWidth_) * static_cast<std::size_t>(fbHeight_);
    if (snap.backBuffer.size() == expected) backBuffer_ = snap.backBuffer;
    else backBuffer_.assign(expected, 0xFF000000u);
    if (snap.depthBuffer.size() == expected) depthBuffer_ = snap.depthBuffer;
    else depthBuffer_.assign(expected, 1.0f);
    configRegs_ = snap.configRegs;
    contextRegs_ = snap.contextRegs;
    shRegs_ = snap.shRegs;
    uconfigRegs_ = snap.uconfigRegs;
    displayBuffers_ = snap.displayBuffers;
    numInstances_ = std::max(1u, snap.numInstances);
    indexType_ = snap.indexType;
    backBufferClean_ = false;
    stats_.fbWidth = fbWidth_;
    stats_.fbHeight = fbHeight_;
    stats_.lastClearColor = snap.lastClearColor;
    swapToFrontLocked();
}

} // namespace gunther
