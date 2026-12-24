#pragma once

#include "gunther/common/types.h"

#include <cstddef>

namespace gunther {

// Clean-room Castagnoli CRC32C (polynomial 0x82F63B78) for save-state integrity verification.
inline u32 crc32cUpdate(u32 crc, const u8* data, std::size_t size) {
    static const auto kTable = []() {
        struct Table { u32 v[256]; } t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int b = 0; b < 8; ++b) {
                c = (c & 1u) ? ((c >> 1) ^ 0x82F63B78u) : (c >> 1);
            }
            t.v[i] = c;
        }
        return t;
    }();
    u32 c = ~crc;
    for (std::size_t i = 0; i < size; ++i) {
        c = kTable.v[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return ~c;
}

inline u32 crc32c(const u8* data, std::size_t size) {
    return crc32cUpdate(0, data, size);
}

// Fast 64-bit FNV-1a hash for page deduplication & shader cache keys.
inline u64 fnv1a64(const u8* data, std::size_t size) {
    u64 h = 14695981039346656037ULL;
    for (std::size_t i = 0; i < size; ++i) {
        h ^= static_cast<u64>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

inline bool isAllZeroPage(const u8* data, std::size_t size) {
    const u64* q = reinterpret_cast<const u64*>(data);
    std::size_t qCount = size / 8u;
    for (std::size_t i = 0; i < qCount; ++i) {
        if (q[i] != 0) return false;
    }
    for (std::size_t i = qCount * 8u; i < size; ++i) {
        if (data[i] != 0) return false;
    }
    return true;
}

} // namespace gunther
