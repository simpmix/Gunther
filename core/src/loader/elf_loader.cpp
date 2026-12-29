#include "gunther/loader/elf_loader.h"
#include "gunther/common/endian.h"
#include "gunther/common/logger.h"
#include "gunther/memory/memory_manager.h"

#include <algorithm>
#include <cstring>

namespace gunther {

namespace {

constexpr u32 kSelfMagic = 0x1D3D154Fu;
constexpr u32 kElfMagic  = 0x464C457Fu; // "\x7FELF"
constexpr u16 kEmX86_64  = 62;

// Standard ELF program header types
constexpr u32 kPtLoad    = 1;
constexpr u32 kPtDynamic = 2;
constexpr u32 kPtTls     = 7;
constexpr u32 kPtSceDynlibData = 0x61000000u;
constexpr u32 kPtSceProcParam  = 0x61000001u;

// Standard ELF dynamic tags
constexpr u64 kDtNull     = 0;
constexpr u64 kDtNeeded   = 1;
constexpr u64 kDtPltRelSz = 2;
constexpr u64 kDtStrTab   = 5;
constexpr u64 kDtSymTab   = 6;
constexpr u64 kDtRela     = 7;
constexpr u64 kDtRelaSz   = 8;
constexpr u64 kDtStrSz    = 10;
constexpr u64 kDtInit        = 12;
constexpr u64 kDtFini        = 13;
constexpr u64 kDtJmpRel      = 23;
constexpr u64 kDtInitArray   = 25;
constexpr u64 kDtInitArraySz = 27;

// Orbis-specific dynamic tags
constexpr u64 kDtSceImportLib    = 0x61000013ULL;
constexpr u64 kDtSceNeededModule = 0x6100000FULL;
constexpr u64 kDtSceStrTab       = 0x61000035ULL;
constexpr u64 kDtSceStrSz        = 0x61000037ULL;
constexpr u64 kDtSceSymTab       = 0x61000039ULL;
constexpr u64 kDtSceJmpRel       = 0x61000029ULL;
constexpr u64 kDtScePltRelSz     = 0x6100002DULL;
constexpr u64 kDtSceRela         = 0x6100002FULL;
constexpr u64 kDtSceRelaSz       = 0x61000031ULL;

constexpr u32 kPfX = 1;
constexpr u32 kPfW = 2;

std::string readStrFromTable(const u8* data, std::size_t fileSize, std::size_t tableOff, std::size_t tableSize, u32 strOff) {
    if (tableOff >= fileSize || strOff >= tableSize || tableOff + strOff >= fileSize) return {};
    std::size_t cur = tableOff + strOff;
    std::size_t limit = std::min(fileSize, tableOff + tableSize);
    std::string s;
    while (cur < limit && data[cur] != 0 && s.size() < 256) {
        s.push_back(static_cast<char>(data[cur++]));
    }
    return s;
}

// Convert virtual address inside ELF to file offset using PT_LOAD headers
std::size_t vaddrToFileOff(const std::vector<ElfProgramHeader>& phs, u64 vaddr, bool& ok) {
    for (const auto& ph : phs) {
        if (ph.type == kPtLoad && vaddr >= ph.vaddr && vaddr < ph.vaddr + ph.filesz) {
            ok = true;
            return static_cast<std::size_t>(ph.offset + (vaddr - ph.vaddr));
        }
    }
    ok = false;
    return 0;
}

struct ParsedDynamic {
    bool isOrbis = false;
    u64 symTab = 0;
    u64 strTab = 0;
    u64 strSz = 0;
    u64 jmpRel = 0;
    u64 pltRelSz = 0;
    u64 rela = 0;
    u64 relaSz = 0;
    u64 initAddr = 0;
    u64 finiAddr = 0;
    u64 initArrayAddr = 0;
    u64 initArraySz = 0;
    std::vector<u32> neededOffsets;
};

ParsedDynamic parseDynamicTable(const u8* elf, std::size_t size, const ElfProgramHeader& dynPh) {
    ParsedDynamic pd;
    if (dynPh.offset + 16 > size) return pd;
    std::size_t count = static_cast<std::size_t>(std::min<u64>(dynPh.filesz, size - dynPh.offset) / 16u);
    for (std::size_t i = 0; i < count; ++i) {
        const u8* entry = elf + dynPh.offset + i * 16;
        u64 tag = readLE64(entry);
        u64 val = readLE64(entry + 8);
        if (tag == kDtNull) break;
        switch (tag) {
            case kDtNeeded: pd.neededOffsets.push_back(static_cast<u32>(val)); break;
            case kDtSceNeededModule:
            case kDtSceImportLib:
                pd.isOrbis = true;
                pd.neededOffsets.push_back(static_cast<u32>(val & 0xFFFFFFFFULL));
                break;
            case kDtStrTab: if (!pd.isOrbis && pd.strTab == 0) pd.strTab = val; break;
            case kDtSceStrTab: pd.isOrbis = true; pd.strTab = val; break;
            case kDtStrSz: if (pd.strSz == 0) pd.strSz = val; break;
            case kDtSceStrSz: pd.isOrbis = true; pd.strSz = val; break;
            case kDtSymTab: if (pd.symTab == 0) pd.symTab = val; break;
            case kDtSceSymTab: pd.isOrbis = true; pd.symTab = val; break;
            case kDtJmpRel: if (pd.jmpRel == 0) pd.jmpRel = val; break;
            case kDtSceJmpRel: pd.isOrbis = true; pd.jmpRel = val; break;
            case kDtPltRelSz: if (pd.pltRelSz == 0) pd.pltRelSz = val; break;
            case kDtScePltRelSz: pd.isOrbis = true; pd.pltRelSz = val; break;
            case kDtRela: if (pd.rela == 0) pd.rela = val; break;
            case kDtSceRela: pd.isOrbis = true; pd.rela = val; break;
            case kDtRelaSz: if (pd.relaSz == 0) pd.relaSz = val; break;
            case kDtSceRelaSz: pd.isOrbis = true; pd.relaSz = val; break;
            case kDtInit: pd.initAddr = val; break;
            case kDtFini: pd.finiAddr = val; break;
            case kDtInitArray: pd.initArrayAddr = val; break;
            case kDtInitArraySz: pd.initArraySz = val; break;
            default: break;
        }
    }
    return pd;
}

std::string stripOrbisSymbolSuffix(const std::string& raw) {
    // Orbis dynlib symbols may carry "#lib#mod" suffixes; extract the NID/name before '#'
    auto hashPos = raw.find('#');
    if (hashPos != std::string::npos) return raw.substr(0, hashPos);
    return raw;
}

} // namespace

Result<std::vector<u8>> unwrapSelfIfNeeded(const u8* data, std::size_t size, bool* outWasSelf) {
    if (outWasSelf) *outWasSelf = false;
    if (!data || size < 64) {
        return Result<std::vector<u8>>::failure("Binary file too small (< 64 bytes)");
    }

    u32 magic = readLE32(data);
    if (magic == kElfMagic) {
        return Result<std::vector<u8>>::success(std::vector<u8>(data, data + size));
    }
    if (magic != kSelfMagic) {
        return Result<std::vector<u8>>::failure("Unrecognized binary format (expected ELF64 or PS4 SELF 0x1D3D154F)");
    }

    if (outWasSelf) *outWasSelf = true;
    // PS4 Orbis SELF header layout:
    // +0x00: magic (u32) = 0x1D3D154F
    // +0x04: version (u8), mode (u8), endian (u8), attr (u8)
    // +0x08: key_type (u8), hdr_size (u16), meta_size (u16)
    // +0x10: file_size (u64)
    // +0x18: num_entries (u16), flags (u16)
    // +0x20: SelfEntry[num_entries] (32 bytes each: props u64, offs u64, file_sz u64, mem_sz u64)
    // Followed immediately by the embedded ELF64 header + program headers.
    u16 numEntries = readLE16(data + 0x18);
    if (numEntries > 64) {
        return Result<std::vector<u8>>::failure("Invalid SELF entry count");
    }

    std::size_t elfHeaderOff = 0x20 + static_cast<std::size_t>(numEntries) * 32u;
    if (elfHeaderOff + 64 > size) {
        return Result<std::vector<u8>>::failure("Truncated SELF header");
    }
    if (readLE32(data + elfHeaderOff) != kElfMagic) {
        return Result<std::vector<u8>>::failure("SELF does not contain a readable embedded ELF header");
    }

    // Check if any entry is marked encrypted (props bit 1 = 0x2)
    for (u16 i = 0; i < numEntries; ++i) {
        const u8* e = data + 0x20 + i * 32;
        u64 props = readLE64(e);
        if ((props & 0x2ULL) != 0) {
            return Result<std::vector<u8>>::failure(
                "This PS4 SELF is encrypted. Gunther executes unencrypted Orbis ELF/fSELF homebrew binaries only.");
        }
    }

    u64 phOff = readLE64(data + elfHeaderOff + 32);
    u16 phEntSize = readLE16(data + elfHeaderOff + 54);
    u16 phNum = readLE16(data + elfHeaderOff + 56);
    constexpr u64 kMaxSelfImageBytes = 1024ULL * 1024ULL * 1024ULL; // 1 GiB
    if (phEntSize < 56 || phNum > 256 || phOff > size - elfHeaderOff ||
        static_cast<u64>(phNum) * phEntSize > (size - elfHeaderOff - phOff)) {
        return Result<std::vector<u8>>::failure("SELF embedded ELF program headers out of bounds");
    }

    // Reconstruct flat ELF64 image placing each non-empty segment at its p_offset
    std::size_t maxEnd = phOff + static_cast<std::size_t>(phNum) * phEntSize;
    std::vector<ElfProgramHeader> phs(phNum);
    for (u16 i = 0; i < phNum; ++i) {
        const u8* p = data + elfHeaderOff + phOff + i * phEntSize;
        phs[i].type = readLE32(p + 0);
        phs[i].flags = readLE32(p + 4);
        phs[i].offset = readLE64(p + 8);
        phs[i].vaddr = readLE64(p + 16);
        phs[i].paddr = readLE64(p + 24);
        phs[i].filesz = readLE64(p + 32);
        phs[i].memsz = readLE64(p + 40);
        phs[i].align = readLE64(p + 48);
        if (phs[i].filesz > 0) {
            if (phs[i].offset > kMaxSelfImageBytes || phs[i].filesz > kMaxSelfImageBytes) {
                return Result<std::vector<u8>>::failure("Unwrapped SELF segment exceeds 1 GiB limit");
            }
            maxEnd = std::max<std::size_t>(maxEnd, static_cast<std::size_t>(phs[i].offset + phs[i].filesz));
        }
    }
    if (maxEnd > kMaxSelfImageBytes) {
        return Result<std::vector<u8>>::failure("Unwrapped SELF exceeds 1 GiB limit");
    }

    std::vector<u8> elf(maxEnd, 0);
    std::size_t hdrCopy = std::min<std::size_t>(maxEnd, static_cast<std::size_t>(phOff) + static_cast<std::size_t>(phNum) * phEntSize);
    std::memcpy(elf.data(), data + elfHeaderOff, hdrCopy);

    // Map SELF blocked entries (bit 11 = 0x800 indicates segment data, bits [31:20] = ph index)
    for (u16 i = 0; i < numEntries; ++i) {
        const u8* e = data + 0x20 + i * 32;
        u64 props = readLE64(e);
        u64 fileOff = readLE64(e + 8);
        u64 fileSz = readLE64(e + 16);
        if ((props & 0x800ULL) != 0) {
            u32 phIdx = static_cast<u32>((props >> 20) & 0xFFF);
            if (phIdx < phNum && fileOff <= size && fileSz <= size - fileOff) {
                std::size_t dstOff = static_cast<std::size_t>(phs[phIdx].offset);
                std::size_t copyLen = static_cast<std::size_t>(std::min<u64>(fileSz, phs[phIdx].filesz));
                if (dstOff <= elf.size() && copyLen <= elf.size() - dstOff) {
                    std::memcpy(elf.data() + dstOff, data + fileOff, copyLen);
                }
            }
        }
    }

    return Result<std::vector<u8>>::success(std::move(elf));
}

ElfInspection inspectElfOrSelf(const u8* data, std::size_t size) {
    ElfInspection insp;
    insp.fileSize = size;
    if (!data || size < 64) {
        insp.error = "File too small";
        return insp;
    }
    bool wasSelf = false;
    if (readLE32(data) == kSelfMagic) {
        insp.isSelf = true;
    }
    auto unwrap = unwrapSelfIfNeeded(data, size, &wasSelf);
    if (!unwrap) {
        insp.error = unwrap.error;
        if (unwrap.error.find("encrypted") != std::string::npos) {
            insp.isEncryptedSelf = true;
        }
        return insp;
    }

    const auto& elf = unwrap.value;
    if (elf.size() < 64 || readLE32(elf.data()) != kElfMagic) {
        insp.error = "Invalid ELF64 header";
        return insp;
    }
    if (elf[4] != 2 || elf[5] != 1) {
        insp.error = "Only 64-bit little-endian ELF is supported";
        return insp;
    }

    insp.valid = true;
    insp.elfType = readLE16(elf.data() + 16);
    insp.machine = readLE16(elf.data() + 18);
    insp.entry = readLE64(elf.data() + 24);
    u64 phOff = readLE64(elf.data() + 32);
    u16 phEntSize = readLE16(elf.data() + 54);
    u16 phNum = readLE16(elf.data() + 56);
    if (phEntSize < 56 || phNum > 256 || phOff > elf.size() ||
        static_cast<u64>(phNum) * phEntSize > (elf.size() - phOff)) {
        insp.error = "Invalid ELF64 program header table";
        return insp;
    }
    u16 shNum = readLE16(elf.data() + 60);
    insp.phCount = phNum;
    insp.shCount = shNum;

    std::size_t dynlibOff = 0;
    std::size_t dynlibSz = 0;
    const ElfProgramHeader* dynPh = nullptr;

    for (u16 i = 0; i < phNum; ++i) {
        std::size_t off = static_cast<std::size_t>(phOff) + i * phEntSize;
        if (off + 56 > elf.size()) break;
        ElfProgramHeader ph;
        ph.type = readLE32(elf.data() + off + 0);
        ph.flags = readLE32(elf.data() + off + 4);
        ph.offset = readLE64(elf.data() + off + 8);
        ph.vaddr = readLE64(elf.data() + off + 16);
        ph.paddr = readLE64(elf.data() + off + 24);
        ph.filesz = readLE64(elf.data() + off + 32);
        ph.memsz = readLE64(elf.data() + off + 40);
        ph.align = readLE64(elf.data() + off + 48);
        insp.segments.push_back(ph);
        if (ph.type == kPtSceDynlibData) {
            dynlibOff = static_cast<std::size_t>(ph.offset);
            dynlibSz = static_cast<std::size_t>(ph.filesz);
        }
    }
    for (const auto& ph : insp.segments) {
        if (ph.type == kPtDynamic) {
            dynPh = &ph;
            break;
        }
    }

    if (dynPh) {
        auto pd = parseDynamicTable(elf.data(), elf.size(), *dynPh);
        bool okStr = false, okSym = false, okJmp = false;
        std::size_t strOff = 0, strSz = static_cast<std::size_t>(pd.strSz);
        std::size_t symOff = 0;
        std::size_t jmpOff = 0;

        if (pd.isOrbis && dynlibSz > 0) {
            strOff = dynlibOff + static_cast<std::size_t>(pd.strTab);
            symOff = dynlibOff + static_cast<std::size_t>(pd.symTab);
            jmpOff = dynlibOff + static_cast<std::size_t>(pd.jmpRel);
            okStr = (strOff < elf.size());
            okSym = (symOff < elf.size());
            okJmp = (jmpOff < elf.size());
        } else {
            strOff = vaddrToFileOff(insp.segments, pd.strTab, okStr);
            symOff = vaddrToFileOff(insp.segments, pd.symTab, okSym);
            jmpOff = vaddrToFileOff(insp.segments, pd.jmpRel, okJmp);
        }

        if (okStr) {
            for (u32 noff : pd.neededOffsets) {
                std::string lib = readStrFromTable(elf.data(), elf.size(), strOff, strSz > 0 ? strSz : elf.size() - strOff, noff);
                if (!lib.empty()) insp.neededLibs.push_back(lib);
            }
        }
        if (okStr && okSym && okJmp && pd.pltRelSz > 0) {
            std::size_t nrel = static_cast<std::size_t>(pd.pltRelSz / 24u);
            for (std::size_t i = 0; i < nrel && i < 65536; ++i) {
                std::size_t roff = jmpOff + i * 24;
                if (roff + 24 > elf.size()) break;
                u64 info = readLE64(elf.data() + roff + 8);
                u32 symIdx = static_cast<u32>(info >> 32);
                std::size_t soff = symOff + static_cast<std::size_t>(symIdx) * 24u;
                if (soff + 24 > elf.size()) continue;
                u32 stName = readLE32(elf.data() + soff);
                std::string sname = stripOrbisSymbolSuffix(
                    readStrFromTable(elf.data(), elf.size(), strOff, strSz > 0 ? strSz : elf.size() - strOff, stName));
                if (!sname.empty()) insp.imports.push_back(sname);
            }
        }
    }

    return insp;
}

Result<LoadedModule> loadElfIntoMemory(const u8* data, std::size_t size,
                                       MemoryManager& mem,
                                       const std::string& name,
                                       VAddr defaultBase) {
    bool wasSelf = false;
    auto unwrap = unwrapSelfIfNeeded(data, size, &wasSelf);
    if (!unwrap) {
        return Result<LoadedModule>::failure(unwrap.error);
    }
    const auto& elf = unwrap.value;
    if (elf.size() < 64 || readLE32(elf.data()) != kElfMagic) {
        return Result<LoadedModule>::failure("Invalid ELF64 header");
    }
    if (elf[4] != 2 || elf[5] != 1) {
        return Result<LoadedModule>::failure("Unsupported ELF class/endianness (need ELF64 LE)");
    }
    u16 machine = readLE16(elf.data() + 18);
    if (machine != kEmX86_64) {
        return Result<LoadedModule>::failure("Unsupported ELF machine (expected EM_X86_64 = 62)");
    }

    u16 elfType = readLE16(elf.data() + 16);
    u64 entryOff = readLE64(elf.data() + 24);
    u64 phOff = readLE64(elf.data() + 32);
    u16 phEntSize = readLE16(elf.data() + 54);
    u16 phNum = readLE16(elf.data() + 56);
    if (phEntSize < 56 || phNum > 256 || phOff > elf.size() ||
        static_cast<u64>(phNum) * phEntSize > (elf.size() - phOff)) {
        return Result<LoadedModule>::failure("ELF program header table invalid or out of bounds");
    }

    LoadedModule mod;
    mod.name = name;
    mod.wasSelf = wasSelf;

    std::size_t dynlibOff = 0;
    std::size_t dynlibSz = 0;
    const ElfProgramHeader* dynPh = nullptr;

    u64 minVaddr = ~0ULL;
    u64 maxVaddr = 0;
    for (u16 i = 0; i < phNum; ++i) {
        std::size_t off = static_cast<std::size_t>(phOff) + i * phEntSize;
        if (off + 56 > elf.size()) {
            return Result<LoadedModule>::failure("ELF program header table truncated");
        }
        ElfProgramHeader ph;
        ph.type = readLE32(elf.data() + off + 0);
        ph.flags = readLE32(elf.data() + off + 4);
        ph.offset = readLE64(elf.data() + off + 8);
        ph.vaddr = readLE64(elf.data() + off + 16);
        ph.paddr = readLE64(elf.data() + off + 24);
        ph.filesz = readLE64(elf.data() + off + 32);
        ph.memsz = readLE64(elf.data() + off + 40);
        ph.align = readLE64(elf.data() + off + 48);
        mod.programHeaders.push_back(ph);

        if (ph.type == kPtLoad && ph.memsz > 0) {
            if (ph.vaddr + ph.memsz < ph.vaddr || ph.memsz > 2048ULL * 1024ULL * 1024ULL) {
                return Result<LoadedModule>::failure("ELF PT_LOAD segment size overflow or exceeds 2 GiB");
            }
            if (ph.filesz > ph.memsz) {
                return Result<LoadedModule>::failure("ELF PT_LOAD filesz exceeds memsz");
            }
            if (ph.filesz > 0 && (ph.offset > elf.size() || ph.filesz > elf.size() - ph.offset)) {
                return Result<LoadedModule>::failure("ELF PT_LOAD segment file range out of bounds");
            }
            minVaddr = std::min(minVaddr, ph.vaddr);
            maxVaddr = std::max(maxVaddr, ph.vaddr + ph.memsz);
        } else if (ph.type == kPtSceDynlibData) {
            if (ph.offset <= elf.size() && ph.filesz <= elf.size() - ph.offset) {
                dynlibOff = static_cast<std::size_t>(ph.offset);
                dynlibSz = static_cast<std::size_t>(ph.filesz);
            }
        }
    }

    if (minVaddr == ~0ULL || maxVaddr <= minVaddr) {
        return Result<LoadedModule>::failure("ELF contains no loadable PT_LOAD segments");
    }
    if (maxVaddr - minVaddr > 2048ULL * 1024ULL * 1024ULL) {
        return Result<LoadedModule>::failure("ELF virtual image span exceeds 2 GiB limit");
    }

    // ET_DYN (PIE / Orbis eboot.bin) gets biased by defaultBase; ET_EXEC uses absolute vaddrs (biased only if 0)
    VAddr loadBias = (elfType == 3 /*ET_DYN*/ || minVaddr < 0x10000ULL) ? defaultBase : 0;
    if (loadBias + maxVaddr < maxVaddr) {
        return Result<LoadedModule>::failure("ELF biased address range overflow");
    }
    mod.loadBias = loadBias;
    mod.baseAddr = loadBias + alignDown(minVaddr, kPageSize);
    mod.imageSize = alignUp(loadBias + maxVaddr, kPageSize) - mod.baseAddr;
    mod.entryAddr = loadBias + entryOff;

    // Reserve & map segments
    auto mapRes = mem.mapRegion(mod.baseAddr, mod.imageSize, MemProt::RWX, name);
    if (!mapRes) {
        return Result<LoadedModule>::failure("Failed to map ELF image: " + mapRes.error);
    }

    for (const auto& ph : mod.programHeaders) {
        if (ph.type == kPtLoad && ph.memsz > 0) {
            VAddr dst = loadBias + ph.vaddr;
            if (ph.filesz > 0 && ph.offset + ph.filesz <= elf.size()) {
                mem.writeBytes(dst, elf.data() + ph.offset, static_cast<std::size_t>(ph.filesz));
            }
            u32 prot = MemProt::Read;
            if (ph.flags & kPfW) prot |= MemProt::Write;
            if (ph.flags & kPfX) prot |= MemProt::Exec;
            mem.protect(alignDown(dst, kPageSize), alignUp(ph.memsz, kPageSize), prot);
        } else if (ph.type == kPtTls) {
            mod.tlsAddr = loadBias + ph.vaddr;
            mod.tlsFileSize = ph.filesz;
            mod.tlsMemSize = ph.memsz;
            mod.tlsAlign = ph.align > 0 ? ph.align : 16;
        } else if (ph.type == kPtSceProcParam) {
            mod.procParamAddr = loadBias + ph.vaddr;
        } else if (ph.type == kPtDynamic) {
            dynPh = &ph;
        }
    }

    if (dynPh) {
        auto pd = parseDynamicTable(elf.data(), elf.size(), *dynPh);
        mod.initAddr = pd.initAddr ? (loadBias + pd.initAddr) : 0;
        mod.finiAddr = pd.finiAddr ? (loadBias + pd.finiAddr) : 0;
        mod.initArrayAddr = pd.initArrayAddr ? (loadBias + pd.initArrayAddr) : 0;
        mod.initArraySize = pd.initArraySz;

        bool okStr = false, okSym = false, okJmp = false, okRela = false;
        std::size_t strOff = 0, strSz = static_cast<std::size_t>(pd.strSz);
        std::size_t symOff = 0, jmpOff = 0, relaOff = 0;

        if (pd.isOrbis && dynlibSz > 0) {
            strOff = dynlibOff + static_cast<std::size_t>(pd.strTab);
            symOff = dynlibOff + static_cast<std::size_t>(pd.symTab);
            jmpOff = dynlibOff + static_cast<std::size_t>(pd.jmpRel);
            relaOff = dynlibOff + static_cast<std::size_t>(pd.rela);
            okStr = (pd.strTab < dynlibSz && strOff < elf.size());
            okSym = (pd.symTab < dynlibSz && symOff < elf.size());
            okJmp = (pd.pltRelSz > 0 && pd.jmpRel < dynlibSz && jmpOff < elf.size());
            okRela = (pd.relaSz > 0 && pd.rela < dynlibSz && relaOff < elf.size());
        } else {
            strOff = vaddrToFileOff(mod.programHeaders, pd.strTab, okStr);
            symOff = vaddrToFileOff(mod.programHeaders, pd.symTab, okSym);
            jmpOff = pd.pltRelSz > 0 ? vaddrToFileOff(mod.programHeaders, pd.jmpRel, okJmp) : 0;
            relaOff = pd.relaSz > 0 ? vaddrToFileOff(mod.programHeaders, pd.rela, okRela) : 0;
        }

        if (okStr) {
            std::size_t effectiveStrSz = strSz > 0 ? strSz : (elf.size() - strOff);
            for (u32 noff : pd.neededOffsets) {
                std::string lib = readStrFromTable(elf.data(), elf.size(), strOff, effectiveStrSz, noff);
                if (!lib.empty()) mod.neededLibs.push_back(lib);
            }

            if (okSym) {
                // Determine upper bound on symbol index from relocations
                u32 maxSymIdx = 0;
                auto scanRel = [&](std::size_t relOff, u64 relSz, bool isPlt) {
                    std::size_t count = static_cast<std::size_t>(relSz / 24u);
                    for (std::size_t i = 0; i < count; ++i) {
                        std::size_t off = relOff + i * 24;
                        if (off + 24 > elf.size()) break;
                        ElfRelocInfo r;
                        r.offset = readLE64(elf.data() + off + 0);
                        u64 info = readLE64(elf.data() + off + 8);
                        r.symIdx = static_cast<u32>(info >> 32);
                        r.type = static_cast<u32>(info & 0xFFFFFFFFULL);
                        r.addend = static_cast<i64>(readLE64(elf.data() + off + 16));
                        r.isPlt = isPlt;
                        maxSymIdx = std::max(maxSymIdx, r.symIdx + 1);
                        mod.relocations.push_back(r);
                    }
                };
                if (okJmp) scanRel(jmpOff, pd.pltRelSz, true);
                if (okRela) scanRel(relaOff, pd.relaSz, false);

                mod.symbols.reserve(maxSymIdx);
                for (u32 i = 0; i < maxSymIdx; ++i) {
                    std::size_t soff = symOff + static_cast<std::size_t>(i) * 24u;
                    if (soff + 24 > elf.size()) {
                        mod.symbols.emplace_back();
                        continue;
                    }
                    ElfSymbolInfo s;
                    u32 stName = readLE32(elf.data() + soff + 0);
                    s.info = elf[soff + 4];
                    s.shndx = readLE16(elf.data() + soff + 6);
                    s.value = readLE64(elf.data() + soff + 8);
                    s.size = readLE64(elf.data() + soff + 16);
                    s.name = stripOrbisSymbolSuffix(readStrFromTable(elf.data(), elf.size(), strOff, effectiveStrSz, stName));
                    mod.symbols.push_back(std::move(s));
                }
            }
        }
    }

    LOG_INFO("loader", "Loaded %s (%s) base=%llx entry=%llx size=%llu KiB relocs=%zu libs=%zu",
             mod.name.c_str(),
             mod.wasSelf ? "SELF" : "ELF64",
             static_cast<unsigned long long>(mod.baseAddr),
             static_cast<unsigned long long>(mod.entryAddr),
             static_cast<unsigned long long>(mod.imageSize / 1024),
             mod.relocations.size(),
             mod.neededLibs.size());

    return Result<LoadedModule>::success(std::move(mod));
}

} // namespace gunther
