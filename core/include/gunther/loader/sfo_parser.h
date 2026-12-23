#pragma once

#include "gunther/common/types.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

struct SfoEntry {
    std::string key;
    u16 format = 0; // 0x0004 = UTF-8 (unterminated), 0x0204 = UTF-8 (null-terminated), 0x0404 = u32 LE
    u32 u32Value = 0;
    std::string strValue;
    std::vector<u8> rawValue;
};

struct SfoDocument {
    u32 version = 0;
    std::vector<SfoEntry> entries;
    std::unordered_map<std::string, std::size_t> indexByKey;

    std::string getString(const std::string& key, const std::string& fallback = "") const;
    u32 getU32(const std::string& key, u32 fallback = 0) const;
    bool hasKey(const std::string& key) const;
};

Result<SfoDocument> parseSfo(const u8* data, std::size_t size);
Result<SfoDocument> parseSfoFile(const std::string& path);

} // namespace gunther
