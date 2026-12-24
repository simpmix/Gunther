#include "gunther/loader/sfo_parser.h"
#include "gunther/common/endian.h"

#include <fstream>

namespace gunther {

std::string SfoDocument::getString(const std::string& key, const std::string& fallback) const {
    auto it = indexByKey.find(key);
    if (it == indexByKey.end()) return fallback;
    return entries[it->second].strValue;
}

u32 SfoDocument::getU32(const std::string& key, u32 fallback) const {
    auto it = indexByKey.find(key);
    if (it == indexByKey.end()) return fallback;
    return entries[it->second].u32Value;
}

bool SfoDocument::hasKey(const std::string& key) const {
    return indexByKey.find(key) != indexByKey.end();
}

Result<SfoDocument> parseSfo(const u8* data, std::size_t size) {
    if (!data || size < 20) {
        return Result<SfoDocument>::failure("SFO buffer too small");
    }
    u32 magic = readLE32(data);
    if (magic != 0x46535000u) { // "\0PSF"
        return Result<SfoDocument>::failure("Invalid PARAM.SFO magic");
    }
    SfoDocument doc;
    doc.version = readLE32(data + 4);
    u32 keyTableStart = readLE32(data + 8);
    u32 dataTableStart = readLE32(data + 12);
    u32 entryCount = readLE32(data + 16);

    if (entryCount > 4096 || 20u + static_cast<std::size_t>(entryCount) * 16u > size) {
        return Result<SfoDocument>::failure("Corrupt PARAM.SFO index table");
    }
    if (keyTableStart > size || dataTableStart > size) {
        return Result<SfoDocument>::failure("PARAM.SFO tables out of bounds");
    }

    doc.entries.reserve(entryCount);
    for (u32 i = 0; i < entryCount; ++i) {
        const u8* rec = data + 20 + i * 16;
        u16 keyOff = readLE16(rec + 0);
        u16 fmt = readLE16(rec + 2);
        u32 dataLen = readLE32(rec + 4);
        u32 dataMaxLen = readLE32(rec + 8);
        u32 dataOff = readLE32(rec + 12);

        std::size_t absKey = static_cast<std::size_t>(keyTableStart) + keyOff;
        if (absKey < keyTableStart || absKey >= size) continue;
        std::string key;
        while (absKey < size && data[absKey] != 0 && key.size() < 256) {
            key.push_back(static_cast<char>(data[absKey++]));
        }

        std::size_t absData = static_cast<std::size_t>(dataTableStart) + dataOff;
        if (absData < dataTableStart || absData > size) continue;
        std::size_t avail = size - absData;
        std::size_t copyLen = dataLen <= avail ? dataLen : avail;
        if (dataMaxLen > 0 && copyLen > dataMaxLen && dataMaxLen <= avail) {
            copyLen = dataMaxLen;
        }

        SfoEntry entry;
        entry.key = key;
        entry.format = fmt;
        entry.rawValue.assign(data + absData, data + absData + copyLen);
        if (fmt == 0x0404 && copyLen >= 4) {
            entry.u32Value = readLE32(data + absData);
            entry.strValue = std::to_string(entry.u32Value);
        } else {
            std::size_t slen = copyLen;
            while (slen > 0 && entry.rawValue[slen - 1] == 0) --slen;
            entry.strValue.assign(reinterpret_cast<const char*>(entry.rawValue.data()), slen);
        }

        doc.indexByKey[entry.key] = doc.entries.size();
        doc.entries.push_back(std::move(entry));
    }

    return Result<SfoDocument>::success(std::move(doc));
}

Result<SfoDocument> parseSfoFile(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return Result<SfoDocument>::failure("Failed to open SFO file: " + path);
    auto sz = ifs.tellg();
    if (sz <= 0 || sz > 1024 * 1024) return Result<SfoDocument>::failure("Invalid SFO file size");
    std::vector<u8> buf(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    return parseSfo(buf.data(), buf.size());
}

} // namespace gunther
