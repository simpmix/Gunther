#pragma once

#include "gunther/common/types.h"

#include <cstring>

namespace gunther {

inline u16 readLE16(const u8* p) {
    return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8);
}

inline u32 readLE32(const u8* p) {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

inline u64 readLE64(const u8* p) {
    return static_cast<u64>(readLE32(p)) | (static_cast<u64>(readLE32(p + 4)) << 32);
}

inline u16 readBE16(const u8* p) {
    return (static_cast<u16>(p[0]) << 8) | static_cast<u16>(p[1]);
}

inline u32 readBE32(const u8* p) {
    return (static_cast<u32>(p[0]) << 24) |
           (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8) |
           static_cast<u32>(p[3]);
}

inline u64 readBE64(const u8* p) {
    return (static_cast<u64>(readBE32(p)) << 32) | static_cast<u64>(readBE32(p + 4));
}

inline void writeLE16(u8* p, u16 v) {
    p[0] = static_cast<u8>(v & 0xFF);
    p[1] = static_cast<u8>((v >> 8) & 0xFF);
}

inline void writeLE32(u8* p, u32 v) {
    p[0] = static_cast<u8>(v & 0xFF);
    p[1] = static_cast<u8>((v >> 8) & 0xFF);
    p[2] = static_cast<u8>((v >> 16) & 0xFF);
    p[3] = static_cast<u8>((v >> 24) & 0xFF);
}

inline void writeLE64(u8* p, u64 v) {
    writeLE32(p, static_cast<u32>(v & 0xFFFFFFFFULL));
    writeLE32(p + 4, static_cast<u32>(v >> 32));
}

inline void writeBE32(u8* p, u32 v) {
    p[0] = static_cast<u8>((v >> 24) & 0xFF);
    p[1] = static_cast<u8>((v >> 16) & 0xFF);
    p[2] = static_cast<u8>((v >> 8) & 0xFF);
    p[3] = static_cast<u8>(v & 0xFF);
}

template <typename T>
inline T readUnaligned(const void* ptr) {
    T val{};
    std::memcpy(&val, ptr, sizeof(T));
    return val;
}

template <typename T>
inline void writeUnaligned(void* ptr, const T& val) {
    std::memcpy(ptr, &val, sizeof(T));
}

} // namespace gunther
