#pragma once

#include "gunther/common/types.h"
#include "gunther/loader/sfo_parser.h"

#include <string>
#include <vector>

namespace gunther {

struct PkgEntry {
    u32 id = 0;
    std::string name;
    u32 filenameOffset = 0;
    u32 flags1 = 0;
    u32 flags2 = 0;
    u32 offset = 0;
    u32 size = 0;
    bool encrypted = false;
};

struct PkgInfo {
    std::string contentId;
    u32 flags = 0;
    u32 entryCount = 0;
    u32 scEntryCount = 0;
    u32 entryTableOffset = 0;
    u32 drmType = 0;
    u32 contentType = 0;
    u64 bodyOffset = 0;
    u64 bodySize = 0;
    u64 totalFileSize = 0;
    u32 encryptedEntryCount = 0;
    bool hasBootBinary = false;
    bool isFakePkg = false;
    std::vector<PkgEntry> entries;
    bool hasSfo = false;
    SfoDocument sfo{};
};

Result<PkgInfo> parsePkgHeader(const u8* data, std::size_t size, u64 fullFileSize = 0);
Result<PkgInfo> parsePkgFile(const std::string& path);
// Extracts plain/unencrypted entries from a fake/homebrew PKG (\x7FCNT) into outDir.
// Handles up to 4096 entries, entry_names past 4 MiB, app/ prefix normalization,
// and case-insensitive eboot.bin / sce_sys/param.sfo layout.
// Cleanly refuses encrypted retail PKGs (Gunther never embeds Sony decryption keys).
Result<u32> extractFakePkgToDir(const std::string& pkgPath, const std::string& outDir);
std::string pkgEntryNameById(u32 id);

} // namespace gunther
