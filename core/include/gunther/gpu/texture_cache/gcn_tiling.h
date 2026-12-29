#pragma once

#include "gunther/common/types.h"

#include <cstddef>

namespace gunther::gcn {

enum class TileMode : u8 {
    Linear = 0,
    Thin1D = 1,
    Thin2D = 2,
    Displayable = 3,
};

// Clean-room AMD Sea Islands (GCN 1.1 / Liverpool) 8x8 Morton micro-tile & macro-tile detiler.
// Converts tiled PS4 guest texture/surface memory into linear Vulkan upload layout.
void detileSurface(const u8* tiledSrc, u8* linearDst,
                   u32 width, u32 height,
                   u32 bytesPerElement,
                   TileMode mode,
                   bool isBlockCompressed = false);

// Inverse helper for tests and guest readbacks.
void tileSurface(const u8* linearSrc, u8* tiledDst,
                 u32 width, u32 height,
                 u32 bytesPerElement,
                 TileMode mode,
                 bool isBlockCompressed = false);

} // namespace gunther::gcn
