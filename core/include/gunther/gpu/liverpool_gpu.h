#pragma once

#include "gunther/common/types.h"
#include "gunther/diagnostics/flight_recorder.h"
#include "gunther/gpu/gpu_backend.h"
#include "gunther/gpu/pm4_types.h"

#include <array>
#include <mutex>
#include <string>
#include <vector>

namespace gunther {

class MemoryManager;

struct GpuStats {
    u64 framesPresented = 0;
    u64 pm4PacketsProcessed = 0;
    u64 drawCalls = 0;
    u64 primitivesDrawn = 0;
    u64 dmaTransfers = 0;
    u64 clearOps = 0;
    u64 indirectBuffers = 0;
    u64 lastCommandBufferDwords = 0;
    u32 fbWidth = 640;
    u32 fbHeight = 360;
    u32 lastClearColor = 0xFF141824u;
    std::string lastPm4Op = "IDLE";
};

struct DisplayBuffer {
    VAddr address = 0;
    u32 width = 0;
    u32 height = 0;
    u32 pitch = 0;
    u32 pixelFormat = 0; // 0x80000000 = B8G8R8A8_SRGB, 0x80002200 = R8G8B8A8_SRGB
};

struct GpuStateSnapshot {
    u32 fbWidth = 640;
    u32 fbHeight = 360;
    std::vector<u32> backBuffer;
    std::vector<f32> depthBuffer;
    std::array<u32, 0x400> configRegs{};
    std::array<u32, 0x400> contextRegs{};
    std::array<u32, 0x200> shRegs{};
    std::array<u32, 0x400> uconfigRegs{};
    std::array<DisplayBuffer, 16> displayBuffers{};
    u32 numInstances = 1;
    u32 indexType = 0;
    u32 lastClearColor = 0xFF141824u;
};

// Liverpool (AMD GCN 1.1) command processor + depth-buffered software rasterizer
// producing RGBA8888 frames consumed by the Android Vulkan swapchain renderer.
class LiverpoolGpu {
public:
    static constexpr u32 kDefaultWidth = 640;
    static constexpr u32 kDefaultHeight = 360;

    explicit LiverpoolGpu(MemoryManager& mem);

    void reset();
    void resizeFramebuffer(u32 width, u32 height);
    // Attach optional hardware GPU backend (e.g., VulkanGpuBackend) for real GCN draws/dispatches.
    void setBackend(gpu::IGpuBackend* backend) { backend_ = backend; }
    gpu::IGpuBackend* backend() const { return backend_; }

    u32 width() const { return fbWidth_; }
    u32 height() const { return fbHeight_; }

    // Register a VideoOut guest framebuffer slot
    i32 registerBuffer(i32 index, VAddr addr, u32 width, u32 height, u32 pitch, u32 pixelFormat);
    void clearFramebuffer(u32 rgbaColor);

    // Execute an AMD PM4 Type-3 command buffer living in guest virtual memory
    void submitCommandBuffer(VAddr dcbAddr, u32 sizeInBytes, int depth = 0);

    // Present a VideoOut guest framebuffer (copies guest RAM pixels if present, or keeps PM4-rendered frame)
    void presentVideoOutBuffer(i32 bufferIndex, bool preferGuestMemory = true);
    void presentDirect();

    // Thread-safe copy of the latest presented RGBA8888 frame
    void copyFrontBuffer(std::vector<u8>& outRgba, u32& outWidth, u32& outHeight, u64& outFrameId) const;
    u64 frameId() const;
    GpuStats stats() const;

    // Exposed raster helpers for both PM4 draws and unit tests
    void drawTriangleList(const GpuVertex* verts, u32 vertexCount, bool depthTest = true);
    void drawLineList(const GpuVertex* verts, u32 vertexCount);

    // Register reads for tests/inspector
    u32 contextReg(u32 offset) const;
    u32 shReg(u32 offset) const;

    // Flight Recorder PM4 opcode histogram & save-state snapshot
    std::vector<Pm4OpStat> topPm4Opcodes(std::size_t maxCount = 8) const;
    GpuStateSnapshot captureSnapshot() const;
    void restoreSnapshot(const GpuStateSnapshot& snap);

private:
    void executePacket(u32 opcode, const u32* payload, u32 count, int depth);
    void executeDrawAuto(u32 vertexCount, u32 primitiveType);
    void rasterizeTriangle(const GpuVertex& v0, const GpuVertex& v1, const GpuVertex& v2, bool depthTest);
    void rasterizeLine(const GpuVertex& v0, const GpuVertex& v1);
    void computeScissorLocked(i32& minX, i32& minY, i32& maxX, i32& maxY) const;
    void populateBackendDrawLocked(gpu::DrawCallState& d, u32 vertexOrIndexCount, u32 prim,
                                   bool indexed, bool index32, VAddr indexAddr,
                                   const GpuVertex* verts, u32 vertexCount,
                                   const u8* indexData, u32 indexCount) const;
    void swapToFrontLocked();

    MemoryManager& mem_;
    gpu::IGpuBackend* backend_ = nullptr;
    u32 fbWidth_ = kDefaultWidth;
    u32 fbHeight_ = kDefaultHeight;

    std::vector<u32> backBuffer_; // RGBA8888 packed as 0xAABBGGRR (bytes R, G, B, A on LE)
    std::vector<f32> depthBuffer_;
    std::vector<u8> frontBuffer_; // RGBA8888 bytes
    // Persistent scratch buffers to eliminate per-frame / per-draw heap allocations
    std::vector<u32> pm4Scratch_;
    std::array<std::vector<u32>, 9> ibScratch_;
    std::vector<u8> indexScratch_;
    std::vector<GpuVertex> vbScratch_;
    std::vector<GpuVertex> vertexScratch_;
    std::vector<u32> rowScratch_;
    std::array<u64, 256> pm4OpcodeCounts_{};
    u64 frontFrameId_ = 0;
    u32 frontWidth_ = kDefaultWidth;
    u32 frontHeight_ = kDefaultHeight;

    std::array<u32, 0x400> configRegs_{};
    std::array<u32, 0x400> contextRegs_{};
    std::array<u32, 0x200> shRegs_{};
    std::array<u32, 0x400> uconfigRegs_{};
    std::array<DisplayBuffer, 16> displayBuffers_{};
    u32 numInstances_ = 1;
    u32 indexType_ = 0;
    bool backBufferClean_ = false;
    u32 cleanColor_ = 0;

    GpuStats stats_{};
    mutable std::mutex mutex_;
};

} // namespace gunther
