#pragma once

#include "gunther/common/types.h"
#include "gunther/loader/elf_loader.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

class HleRegistry;
class MemoryManager;
class VirtualFileSystem;

struct GuestExportSymbol {
    std::string name;
    std::string nid;
    std::string libName;
    VAddr addr = 0;
    bool weak = false;
};

struct DynModuleRecord {
    i32 handle = 0;
    std::string name;
    std::string path;
    u32 tlsModuleId = 0;
    bool started = false;
    LoadedModule image{};
    std::unordered_map<std::string, GuestExportSymbol> exportsByName;
    std::unordered_map<std::string, GuestExportSymbol> exportsByNid;
};

// Multi-module Orbis dynamic linker supporting eboot.bin + /app0/sce_module/*.prx/*.sprx,
// module-scoped symbol/NID resolution, weak symbol precedence, DT_INIT/DT_INIT_ARRAY,
// RELRO protection, and per-module TLS Dynamic Thread Vector (DTV) indexing.
class DynamicLinker {
public:
    DynamicLinker(MemoryManager& mem, HleRegistry& hle);

    void reset();

    Result<i32> loadModuleFromMemory(const u8* data, std::size_t size,
                                     const std::string& moduleName,
                                     const std::string& path = "",
                                     bool isMainExecutable = false);
    Result<i32> loadModuleFromFile(const std::string& hostPath,
                                   const std::string& moduleName,
                                   bool isMainExecutable = false);
    Result<i32> loadModuleFromVfs(VirtualFileSystem& vfs,
                                  const std::string& guestPath);

    // Resolve all relocations across currently loaded modules (guest exports -> HLE -> tracked stub).
    void linkAllModules();
    void linkModule(DynModuleRecord& mod);

    // Find exported symbol across guest modules (for sceKernelDlsym / cross-PRX imports).
    VAddr findExport(i32 handle, const std::string& nameOrNid) const;
    VAddr findAnyExport(const std::string& nameOrNid, const std::string& libHint = "") const;

    // Build TLS Dynamic Thread Vector (DTV) inside guest memory for a thread.
    VAddr allocateThreadDtv(VAddr mainTlsBase);

    DynModuleRecord* getModule(i32 handle);
    const DynModuleRecord* getModule(i32 handle) const;
    DynModuleRecord* findByName(const std::string& moduleName);
    const std::vector<DynModuleRecord>& modules() const { return modules_; }
    std::vector<i32> moduleHandles() const;
    bool findModuleContaining(VAddr addr, DynModuleRecord& out) const;

    // Automatically discover & load unencrypted PRX/SPRX files from /app0/sce_module.
    std::vector<std::string> autoLoadApp0Modules(VirtualFileSystem& vfs);

private:
    void collectExports(DynModuleRecord& mod);
    void applyRelro(const DynModuleRecord& mod);

    MemoryManager& mem_;
    HleRegistry& hle_;
    std::vector<DynModuleRecord> modules_;
    VAddr nextModuleBase_ = kDefaultModuleBase;
    i32 nextHandle_ = 1;
    u32 nextTlsModId_ = 1;
};

} // namespace gunther
