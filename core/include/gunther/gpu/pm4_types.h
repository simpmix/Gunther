#pragma once

#include "gunther/common/types.h"

#include <string>
#include <vector>

namespace gunther {

// Real AMD GCN 1.1 (Sea Islands / Liverpool) PM4 Type-3 opcodes
namespace Pm4Opcode {
constexpr u32 IT_NOP                   = 0x10;
constexpr u32 IT_SET_BASE              = 0x11;
constexpr u32 IT_CLEAR_STATE           = 0x12;
constexpr u32 IT_INDEX_BUFFER_SIZE     = 0x13;
constexpr u32 IT_DISPATCH_DIRECT       = 0x15;
constexpr u32 IT_SET_PREDICATION       = 0x20;
constexpr u32 IT_DRAW_INDEX_2          = 0x27;
constexpr u32 IT_INDEX_TYPE            = 0x2A;
constexpr u32 IT_DRAW_INDEX_AUTO       = 0x2D;
constexpr u32 IT_NUM_INSTANCES         = 0x2F;
constexpr u32 IT_INDIRECT_BUFFER       = 0x3F;
constexpr u32 IT_WAIT_REG_MEM          = 0x3C;
constexpr u32 IT_COND_EXEC             = 0x44;
constexpr u32 IT_EVENT_WRITE           = 0x46;
constexpr u32 IT_EVENT_WRITE_EOP       = 0x47;
constexpr u32 IT_RELEASE_MEM           = 0x49;
constexpr u32 IT_DMA_DATA              = 0x50;
constexpr u32 IT_SET_CONFIG_REG        = 0x68;
constexpr u32 IT_SET_CONTEXT_REG       = 0x69;
constexpr u32 IT_SET_SH_REG            = 0x76;
constexpr u32 IT_SET_UCONFIG_REG       = 0x79;
constexpr u32 IT_DRAW_INDEX_OFFSET_2   = 0x35;
// Gunther clean-room accelerated textured/tinted quad packet (sprites, HUD, fonts, particles):
// payload: [dstX, dstY, dstW, dstH (f32 in NDC or i32 pixels when bit0 of flags set),
//           texAddrLo, texAddrHi, texW, texH, u0v0, u1v1, tintRGBA, flags]
constexpr u32 IT_DRAW_TEX_QUAD         = 0x58;
// Payload: [x(f32), y(f32), w(f32), h(f32), colorRGBA] fast screen-aligned rect fill
constexpr u32 IT_DRAW_SOLID_RECT       = 0x59;
} // namespace Pm4Opcode

// Key Liverpool / GCN 1.1 register offsets (relative to their register bank base)
namespace LiverpoolReg {
// Context regs (offset from 0xA000)
constexpr u32 CB_BLEND0_CONTROL        = 0x01E0; // 0xA1E0 (0=opaque, 1=alpha blend, 2=additive)
constexpr u32 DB_DEPTH_CONTROL         = 0x0200; // 0xA200 (0=default test+write, bit15=override: bit0=test, bit1=write)
constexpr u32 CB_COLOR_CONTROL         = 0x0202; // 0xA202
constexpr u32 PA_SC_SCREEN_SCISSOR_TL  = 0x000C; // 0xA00C
constexpr u32 PA_SC_SCREEN_SCISSOR_BR  = 0x000D; // 0xA00D
constexpr u32 PA_CL_VPORT_XSCALE       = 0x010F; // 0xA10F
constexpr u32 VGT_PRIMITIVE_TYPE       = 0x0242; // 0xA242 (UCONFIG on CIK, accepted in both)
constexpr u32 CB_COLOR0_BASE           = 0x0318; // 0xA318
constexpr u32 CB_COLOR0_CLEAR_WORD0    = 0x031F; // 0xA31F
constexpr u32 CB_COLOR0_CLEAR_WORD1    = 0x0320; // 0xA320
constexpr u32 PA_SU_SC_MODE_CNTL       = 0x0205; // 0xA205

// SH regs (offset from 0x2C00)
constexpr u32 SPI_SHADER_PGM_LO_PS     = 0x0008; // 0x2C08
constexpr u32 SPI_SHADER_PGM_HI_PS     = 0x0009; // 0x2C09
constexpr u32 SPI_SHADER_USER_DATA_PS0 = 0x000C; // 0x2C0C..0x2C1B
constexpr u32 SPI_SHADER_PGM_LO_VS     = 0x0048; // 0x2C48
constexpr u32 SPI_SHADER_PGM_HI_VS     = 0x0049; // 0x2C49
constexpr u32 SPI_SHADER_USER_DATA_VS0 = 0x004C; // 0x2C4C..0x2C5B

// UConfig regs (offset from 0xC000)
constexpr u32 VGT_PRIMITIVE_TYPE_UC    = 0x0242; // 0xC242
} // namespace LiverpoolReg

// Clean-room custom Gunther Vertex/Triangle command packet payload passed via
// SPI_SHADER_USER_DATA_VS0 / SH reg or standard memory buffer for fast software/Vulkan rendering.
// Also used by our Orbis homebrew 3D demos via real PM4 Type-3 command buffers!
struct GpuVertex {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    u32 colorRGBA = 0xFFFFFFFFu; // 0xAABBGGRR little-endian RGBA8
};

inline u32 pm4Type3Header(u32 opcode, u32 payloadDwords) {
    // Type 3 packet: [31:30] = 3, [29:16] = count (N-1), [15:8] = opcode
    u32 count = payloadDwords > 0 ? (payloadDwords - 1u) : 0u;
    return (3u << 30) | ((count & 0x3FFFu) << 16) | ((opcode & 0xFFu) << 8);
}

inline const char* pm4OpcodeName(u32 opcode) {
    switch (opcode) {
        case Pm4Opcode::IT_NOP: return "IT_NOP";
        case Pm4Opcode::IT_SET_BASE: return "IT_SET_BASE";
        case Pm4Opcode::IT_CLEAR_STATE: return "IT_CLEAR_STATE";
        case Pm4Opcode::IT_DISPATCH_DIRECT: return "IT_DISPATCH_DIRECT";
        case Pm4Opcode::IT_DRAW_INDEX_2: return "IT_DRAW_INDEX_2";
        case Pm4Opcode::IT_INDEX_TYPE: return "IT_INDEX_TYPE";
        case Pm4Opcode::IT_DRAW_INDEX_AUTO: return "IT_DRAW_INDEX_AUTO";
        case Pm4Opcode::IT_NUM_INSTANCES: return "IT_NUM_INSTANCES";
        case Pm4Opcode::IT_INDIRECT_BUFFER: return "IT_INDIRECT_BUFFER";
        case Pm4Opcode::IT_WAIT_REG_MEM: return "IT_WAIT_REG_MEM";
        case Pm4Opcode::IT_EVENT_WRITE: return "IT_EVENT_WRITE";
        case Pm4Opcode::IT_EVENT_WRITE_EOP: return "IT_EVENT_WRITE_EOP";
        case Pm4Opcode::IT_RELEASE_MEM: return "IT_RELEASE_MEM";
        case Pm4Opcode::IT_DMA_DATA: return "IT_DMA_DATA";
        case Pm4Opcode::IT_SET_CONFIG_REG: return "IT_SET_CONFIG_REG";
        case Pm4Opcode::IT_SET_CONTEXT_REG: return "IT_SET_CONTEXT_REG";
        case Pm4Opcode::IT_SET_SH_REG: return "IT_SET_SH_REG";
        case Pm4Opcode::IT_SET_UCONFIG_REG: return "IT_SET_UCONFIG_REG";
        case Pm4Opcode::IT_DRAW_INDEX_OFFSET_2: return "IT_DRAW_INDEX_OFFSET_2";
        case Pm4Opcode::IT_DRAW_TEX_QUAD: return "IT_DRAW_TEX_QUAD";
        case Pm4Opcode::IT_DRAW_SOLID_RECT: return "IT_DRAW_SOLID_RECT";
        default: return "IT_UNKNOWN";
    }
}

} // namespace gunther
