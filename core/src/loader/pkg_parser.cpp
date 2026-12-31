#include "gunther/loader/pkg_parser.h"
#include "gunther/common/endian.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace gunther {

namespace {
std::string toLowerAsciiPkg(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool isBootEntryName(const std::string& relPath) {
    std::string low = toLowerAsciiPkg(relPath);
    return low == "eboot.bin" || low == "eboot.elf" || low == "eboot.self" ||
           low == "app/eboot.bin" || low == "app/eboot.elf" || low == "app/eboot.self";
}
} // namespace

std::string pkgEntryNameById(u32 id) {
    switch (id) {
        case 0x0001: return "digests";
        case 0x0010: return "entry_keys";
        case 0x0020: return "image_key";
        case 0x0080: return "general_digests";
        case 0x0100: return "metas";
        case 0x0200: return "entry_names";
        case 0x0400: return "license.dat";
        case 0x0401: return "license.info";
        case 0x1000: return "param.sfo";
        case 0x1001: return "playgo-chunk.dat";
        case 0x1002: return "playgo-chunk.sha";
        case 0x1003: return "playgo-manifest.xml";
        case 0x1004: return "pronunciation.xml";
        case 0x1005: return "pronunciation.sig";
        case 0x1006: return "pic1.png";
        case 0x1007: return "pubtoolinfo.dat";
        case 0x1008: return "app/playgo-chunk.dat";
        case 0x1200: return "icon0.png";
        case 0x1220: return "pic0.png";
        case 0x1240: return "snd0.at9";
        case 0x1260: return "changeinfo/changeinfo.xml";
        case 0x1280: return "icon0.dds";
        case 0x12A0: return "pic0.dds";
        case 0x12C0: return "pic1.dds";
        case 0x1400: return "trophy/trophy00.trp";
        default: return "entry_" + toHex(id, 4);
    }
}

Result<PkgInfo> parsePkgHeader(const u8* data, std::size_t size, u64 fullFileSize) {
    if (!data || size < 0x100) {
        return Result<PkgInfo>::failure("PKG header too small (need >= 256 bytes)");
    }
    u32 magic = readBE32(data);
    if (magic != 0x7F434E54u) { // "\x7FCNT"
        return Result<PkgInfo>::failure("Invalid PS4 PKG magic (expected 0x7F434E54 / \\x7FCNT)");
    }

    PkgInfo info;
    info.totalFileSize = fullFileSize > 0 ? fullFileSize : size;
    info.flags = readBE32(data + 0x04);
    // Standard PS4 CNT header offsets
    info.entryCount = readBE32(data + 0x10);
    info.scEntryCount = readBE16(data + 0x14);
    info.entryTableOffset = readBE32(data + 0x18);
    info.drmType = readBE32(data + 0x28);
    info.contentType = readBE32(data + 0x2C);
    info.isFakePkg = (info.flags & 0x80000000u) == 0;

    // Content ID: 36-byte ASCII at 0x40
    std::string cid;
    for (int i = 0; i < 36 && (0x40 + i) < static_cast<int>(size); ++i) {
        char c = static_cast<char>(data[0x40 + i]);
        if (c == 0) break;
        cid.push_back(c);
    }
    info.contentId = cid;

    if (size >= 0x420) {
        info.bodyOffset = readBE64(data + 0x408);
        info.bodySize = readBE64(data + 0x410);
    }

    u32 maxEntries = std::min<u32>(info.entryCount, 4096u);
    if (info.entryTableOffset > 0 && info.entryTableOffset < size) {
        // Parse 32-byte entry table records
        u32 namesOffset = 0;
        u32 namesSize = 0;
        for (u32 i = 0; i < maxEntries; ++i) {
            std::size_t off = static_cast<std::size_t>(info.entryTableOffset) + static_cast<std::size_t>(i) * 32u;
            if (off + 32 > size) break;
            PkgEntry e;
            e.id = readBE32(data + off + 0);
            e.filenameOffset = readBE32(data + off + 4);
            e.flags1 = readBE32(data + off + 8);
            e.flags2 = readBE32(data + off + 12);
            e.offset = readBE32(data + off + 16);
            e.size = readBE32(data + off + 20);
            e.encrypted = (e.flags1 & 0x80000000u) != 0;
            if (e.encrypted) info.encryptedEntryCount++;
            e.name = pkgEntryNameById(e.id);
            if (e.id == 0x0200) {
                namesOffset = e.offset;
                namesSize = e.size;
            }
            info.entries.push_back(std::move(e));
        }

        // Resolve real filenames from entry_names table if present inside buffer
        if (namesOffset > 0 && namesOffset < size) {
            std::size_t namesEnd = (namesSize > 0 && static_cast<std::size_t>(namesOffset) + namesSize <= size)
                                       ? (static_cast<std::size_t>(namesOffset) + namesSize)
                                       : size;
            for (auto& e : info.entries) {
                if (e.filenameOffset > 0) {
                    std::size_t strOff = static_cast<std::size_t>(namesOffset) + e.filenameOffset;
                    if (strOff < namesEnd) {
                        std::string name;
                        while (strOff < namesEnd && data[strOff] != 0 && name.size() < 240) {
                            name.push_back(static_cast<char>(data[strOff++]));
                        }
                        if (!name.empty()) e.name = name;
                    }
                }
                if (!e.encrypted && isBootEntryName(e.name)) {
                    info.hasBootBinary = true;
                }
            }
        }

        // Attempt to parse unencrypted embedded PARAM.SFO (id == 0x1000)
        for (const auto& e : info.entries) {
            if (e.id == 0x1000 && !e.encrypted && e.size >= 20 &&
                static_cast<std::size_t>(e.offset) + e.size <= size) {
                auto sfoRes = parseSfo(data + e.offset, e.size);
                if (sfoRes) {
                    info.hasSfo = true;
                    info.sfo = std::move(sfoRes.value);
                }
            }
        }
    }

    return Result<PkgInfo>::success(std::move(info));
}

Result<PkgInfo> parsePkgFile(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return Result<PkgInfo>::failure("Failed to open PKG file: " + path);
    auto sz = ifs.tellg();
    if (sz < 0x100) return Result<PkgInfo>::failure("PKG file too small");
    const u64 fullSz = static_cast<u64>(sz);
    // Read up to first 4 MiB initially (header + entry table + inline metadata).
    std::size_t readLen = static_cast<std::size_t>(std::min<u64>(fullSz, 4ULL * 1024 * 1024));
    std::vector<u8> buf(readLen);
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(readLen));
    auto res = parsePkgHeader(buf.data(), buf.size(), fullSz);
    if (!res) return res;

    // Targeted follow-up reads if entry table, entry_names (0x0200), or param.sfo (0x1000)
    // live past the initial 4 MiB window in larger homebrew/fake PKGs.
    auto& info = res.value;
    const u32 cappedEntries = std::min<u32>(info.entryCount, 4096u);
    const u64 tableEnd = static_cast<u64>(info.entryTableOffset) + static_cast<u64>(cappedEntries) * 32ULL;
    if (info.entryTableOffset > 0 && tableEnd <= fullSz && tableEnd > readLen && cappedEntries > info.entries.size()) {
        std::size_t tableBytes = static_cast<std::size_t>(cappedEntries) * 32u;
        std::vector<u8> tableBuf(tableBytes);
        ifs.seekg(static_cast<std::streamoff>(info.entryTableOffset));
        if (ifs.read(reinterpret_cast<char*>(tableBuf.data()), static_cast<std::streamsize>(tableBytes))) {
            info.entries.clear();
            info.encryptedEntryCount = 0;
            for (u32 i = 0; i < cappedEntries; ++i) {
                const std::size_t off = static_cast<std::size_t>(i) * 32u;
                PkgEntry e;
                e.id = readBE32(tableBuf.data() + off + 0);
                e.filenameOffset = readBE32(tableBuf.data() + off + 4);
                e.flags1 = readBE32(tableBuf.data() + off + 8);
                e.flags2 = readBE32(tableBuf.data() + off + 12);
                e.offset = readBE32(tableBuf.data() + off + 16);
                e.size = readBE32(tableBuf.data() + off + 20);
                e.encrypted = (e.flags1 & 0x80000000u) != 0;
                if (e.encrypted) info.encryptedEntryCount++;
                e.name = pkgEntryNameById(e.id);
                info.entries.push_back(std::move(e));
            }
        }
    }

    u64 namesOff = 0, namesSz = 0;
    for (const auto& e : info.entries) {
        if (e.id == 0x0200 && e.size > 0 && e.size <= 4u * 1024u * 1024u &&
            static_cast<u64>(e.offset) + e.size <= fullSz) {
            namesOff = e.offset;
            namesSz = e.size;
            break;
        }
    }
    if (namesOff > 0 && namesOff + namesSz > readLen) {
        std::vector<u8> namesBuf(static_cast<std::size_t>(namesSz));
        ifs.seekg(static_cast<std::streamoff>(namesOff));
        if (ifs.read(reinterpret_cast<char*>(namesBuf.data()), static_cast<std::streamsize>(namesSz))) {
            for (auto& e : info.entries) {
                if (e.filenameOffset > 0 && e.filenameOffset < namesBuf.size()) {
                    std::size_t pos = e.filenameOffset;
                    std::string name;
                    while (pos < namesBuf.size() && namesBuf[pos] != 0 && name.size() < 240) {
                        name.push_back(static_cast<char>(namesBuf[pos++]));
                    }
                    if (!name.empty()) e.name = name;
                }
            }
        }
    }

    info.hasBootBinary = false;
    for (const auto& e : info.entries) {
        if (!e.encrypted && isBootEntryName(e.name)) {
            info.hasBootBinary = true;
        }
        if (!info.hasSfo && e.id == 0x1000 && !e.encrypted && e.size >= 20 && e.size <= 1024u * 1024u &&
            static_cast<u64>(e.offset) + e.size <= fullSz) {
            std::vector<u8> sfoBuf(e.size);
            ifs.seekg(static_cast<std::streamoff>(e.offset));
            if (ifs.read(reinterpret_cast<char*>(sfoBuf.data()), static_cast<std::streamsize>(e.size))) {
                auto sfoRes = parseSfo(sfoBuf.data(), sfoBuf.size());
                if (sfoRes) {
                    info.hasSfo = true;
                    info.sfo = std::move(sfoRes.value);
                }
            }
        }
    }

    return res;
}

namespace {
std::string sanitizePkgRelPath(const std::string& raw) {
    std::string s = raw;
    std::replace(s.begin(), s.end(), '\\', '/');
    std::vector<std::string> parts;
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, '/')) {
        if (tok.empty() || tok == "." || tok == "..") continue;
        parts.push_back(tok);
    }
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return out;
}
} // namespace

Result<u32> extractFakePkgToDir(const std::string& pkgPath, const std::string& outDir) {
    auto infoRes = parsePkgFile(pkgPath);
    if (!infoRes) return Result<u32>::failure(infoRes.error);
    const auto& info = infoRes.value;
    if (!info.isFakePkg) {
        return Result<u32>::failure(
            "Retail encrypted PKG detected. Gunther extracts unencrypted homebrew/fake PKGs only.");
    }
    std::ifstream ifs(pkgPath, std::ios::binary);
    if (!ifs) return Result<u32>::failure("Could not reopen PKG file: " + pkgPath);
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec) return Result<u32>::failure("Could not create extraction directory: " + ec.message());

    u32 extracted = 0;
    std::vector<u8> chunk(65536);
    for (const auto& e : info.entries) {
        if (e.encrypted || e.size == 0) continue;
        // Skip internal metadata tables
        if (e.id == 0x0001 || e.id == 0x0010 || e.id == 0x0020 || e.id == 0x0080 || e.id == 0x0100 || e.id == 0x0200) {
            continue;
        }
        if (static_cast<u64>(e.offset) + e.size > info.totalFileSize) {
            continue;
        }
        std::string rel = sanitizePkgRelPath(e.name);
        if (rel.empty()) continue;
        // Normalize common fake-PKG "app/" root wrapper so eboot.bin & sce_sys/ live at /app0 root.
        if (toLowerAsciiPkg(rel).rfind("app/", 0) == 0 && rel.size() > 4) {
            rel = rel.substr(4);
        }
        if (e.id == 0x1000) rel = "sce_sys/param.sfo";
        else if ((e.id == 0x1200 || e.id == 0x1006 || e.id == 0x1220 || e.id == 0x1240 ||
                  e.id == 0x1280 || e.id == 0x12A0 || e.id == 0x12C0) &&
                 rel.find('/') == std::string::npos) {
            rel = "sce_sys/" + rel;
        } else if (isBootEntryName(rel)) {
            rel = "eboot.bin";
        }

        std::filesystem::path dstPath = std::filesystem::path(outDir) / rel;
        std::filesystem::create_directories(dstPath.parent_path(), ec);
        std::ofstream ofs(dstPath, std::ios::binary | std::ios::trunc);
        if (!ofs) continue;
        ifs.seekg(static_cast<std::streamoff>(e.offset));
        u64 rem = e.size;
        while (rem > 0) {
            std::size_t n = static_cast<std::size_t>(std::min<u64>(rem, chunk.size()));
            ifs.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(n));
            std::streamsize got = ifs.gcount();
            if (got <= 0) break;
            ofs.write(reinterpret_cast<const char*>(chunk.data()), got);
            rem -= static_cast<u64>(got);
        }
        ofs.close();
        extracted++;
    }
    if (extracted == 0) {
        return Result<u32>::failure("No unencrypted extractable entries found in PKG");
    }
    return Result<u32>::success(extracted);
}

} // namespace gunther
