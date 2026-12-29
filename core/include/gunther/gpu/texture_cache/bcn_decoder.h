#pragma once

#include "gunther/common/types.h"
#include "gunther/gpu/gcn_descriptors.h"

#include <vector>

namespace gunther::gcn {

// Clean-room BC1..BC5 & BC7 (mode 6) block-compression decoder targeting RGBA8888.
// Essential for Android GPUs (Mali / older Adreno) that do not expose VkPhysicalDeviceFeatures::textureCompressionBC.
bool decodeBcnToRgba8(GcnPixelFormat fmt, const u8* src, u32 width, u32 height, std::vector<u8>& outRgba);

} // namespace gunther::gcn
