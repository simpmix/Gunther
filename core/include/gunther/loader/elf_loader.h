#pragma once

#include "gunther/common/types.h"

#include <string>
#include <vector>

namespace gunther {

class MemoryManager;

struct ElfProgramHeader {
    u32 type = 0;
    u32 flags = 0;
    u64 offset = 0;
    u64 vaddr = 0;
    u64 paddr = 0;
    u64 filesz = 0;
    u64 memsz = 0;
    u64 align = 0;
};

struct ElfSymbolInfo {
    std::string name;
    u8 info = 0;
    u16 shndx = 0;
    u64 value = 0;
    u64 size = 0;
};

struct ElfRelocInfo {
    u64 offset = 0;
    u32 symIdx = 0;
    u32 type = 0;
    i64 addend = 0;
    bool isPlt = false;
};

struct LoadedModule {
    std::string name;
    std::string path;
    bool wasSelf = false;
    VAddr loadBias = 0;
    VAddr baseAddr = 0;
    VAddr entryAddr = 0;
    u64 imageSize = 0;
    VAddr tlsAddr = 0;
    u64 tlsFileSize = 0;
    u64 tlsMemSize = 0;
    u64 tlsAlign = 16;
    VAddr procParamAddr = 0;
    VAddr initAddr = 0;
    VAddr finiAddr = 0;
    VAddr initArrayAddr = 0;
    u64 initArraySize = 0;
    std::vector<std::string> neededLibs;
    std::vector<ElfProgramHeader> programHeaders;
    std::vector<ElfSymbolInfo> symbols;
    std::vector<ElfRelocInfo> relocations;
    std::vector<std::string> resolvedImports;
    std::vector<std::string> unresolvedImports;
};

struct ElfInspection {
    bool valid = false;
    bool isSelf = false;
    bool isEncryptedSelf = false;
    u16 elfType = 0;
    u16 machine = 0;
    u64 entry = 0;
    u32 phCount = 0;
    u32 shCount = 0;
    u64 fileSize = 0;
    std::string error;
    std::vector<std::string> neededLibs;
    std::vector<std::string> imports;
    std::vector<ElfProgramHeader> segments;
};

// Detects ELF64 or PS4 SELF (0x1D3D154F). If unencrypted SELF, returns embedded ELF64 slice.
Result<std::vector<u8>> unwrapSelfIfNeeded(const u8* data, std::size_t size, bool* outWasSelf = nullptr);

ElfInspection inspectElfOrSelf(const u8* data, std::size_t size);
Result<LoadedModule> loadElfIntoMemory(const u8* data, std::size_t size,
                                       MemoryManager& mem,
                                       const std::string& name,
                                       VAddr defaultBase = kDefaultExeBase);

} // namespace gunther
