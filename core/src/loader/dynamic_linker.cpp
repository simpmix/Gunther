#include "gunther/loader/dynamic_linker.h"
#include "gunther/common/file_stream.h"
#include "gunther/common/logger.h"
#include "gunther/hle/hle_registry.h"
#include "gunther/loader/nid.h"
#include "gunther/memory/memory_manager.h"
#include "gunther/vfs/vfs.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace gunther {

namespace {

constexpr u32 kPtSceRelro = 0x61000010u;

constexpr u32 R_X86_64_NONE     = 0;
constexpr u32 R_X86_64_64       = 1;
constexpr u32 R_X86_64_PC32     = 2;
constexpr u32 R_X86_64_GLOB_DAT = 6;
constexpr u32 R_X86_64_JUMP_SLOT= 7;
constexpr u32 R_X86_64_RELATIVE = 8;
constexpr u32 R_X86_64_DTPMOD64 = 16;
constexpr u32 R_X86_64_DTPOFF64 = 17;
constexpr u32 R_X86_64_TPOFF64  = 18;
constexpr u32 R_X86_64_IRELATIVE= 37;

bool endsWithInsensitive(const std::string& s, const char* suffix) {
    std::size_t slen = std::strlen(suffix);
    if (s.size() < slen) return false;
    std::size_t off = s.size() - slen;
    for (std::size_t i = 0; i < slen; ++i) {
        if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

std::string stripLibSuffix(const std::string& raw) {
    std::string s = raw;
    for (const char* ext : {".sprx", ".prx", ".so"}) {
        if (endsWithInsensitive(s, ext)) {
            s.resize(s.size() - std::strlen(ext));
            break;
        }
    }
    return s;
}

bool isWeakSym(u8 info) {
    return ((info >> 4) & 0xFu) == 2u; // STB_WEAK
}

} // namespace

DynamicLinker::DynamicLinker(MemoryManager& mem, HleRegistry& hle)
    : mem_(mem), hle_(hle) {}

void DynamicLinker::reset() {
    modules_.clear();
    nextModuleBase_ = kDefaultModuleBase;
    nextHandle_ = 1;
    nextTlsModId_ = 1;
}

void DynamicLinker::collectExports(DynModuleRecord& mod) {
    const VAddr bias = mod.image.loadBias;
    std::string defaultLib = stripLibSuffix(mod.name);
    for (const auto& sym : mod.image.symbols) {
        if (sym.shndx == 0 || sym.value == 0 || sym.name.empty()) continue;
        u8 bind = (sym.info >> 4) & 0xFu;
        if (bind == 0u) continue; // Skip STB_LOCAL
        VAddr addr = bias + sym.value;
        bool weak = isWeakSym(sym.info);
        std::string nid = (sym.name.size() == 11) ? sym.name : computeOrbisNid(sym.name);
        GuestExportSymbol ex{sym.name, nid, defaultLib, addr, weak};

        auto it = mod.exportsByName.find(sym.name);
        if (it == mod.exportsByName.end() || (it->second.weak && !weak)) {
            mod.exportsByName[sym.name] = ex;
        }
        auto nit = mod.exportsByNid.find(nid);
        if (nit == mod.exportsByNid.end() || (nit->second.weak && !weak)) {
            mod.exportsByNid[nid] = ex;
        }
    }
}

void DynamicLinker::applyRelro(const DynModuleRecord& mod) {
    for (const auto& ph : mod.image.programHeaders) {
        if (ph.type == kPtSceRelro && ph.memsz > 0) {
            VAddr start = alignDown(mod.image.loadBias + ph.vaddr, kPageSize);
            u64 len = alignUp(ph.memsz, kPageSize);
            mem_.protect(start, len, MemProt::Read);
        }
    }
}

Result<i32> DynamicLinker::loadModuleFromMemory(const u8* data, std::size_t size,
                                                const std::string& moduleName,
                                                const std::string& path,
                                                bool isMainExecutable) {
    VAddr base = isMainExecutable ? kDefaultExeBase : alignUp(nextModuleBase_, 0x100000ULL);
    auto loaded = loadElfIntoMemory(data, size, mem_, moduleName, base);
    if (!loaded) {
        return Result<i32>::failure(loaded.error);
    }
    DynModuleRecord rec;
    rec.handle = nextHandle_++;
    rec.name = moduleName;
    rec.path = path;
    rec.image = std::move(loaded.value);
    rec.image.path = path;
    if (rec.image.tlsMemSize > 0 || isMainExecutable) {
        rec.tlsModuleId = nextTlsModId_++;
    }
    if (!isMainExecutable) {
        VAddr end = rec.image.baseAddr + rec.image.imageSize;
        nextModuleBase_ = std::max(nextModuleBase_, alignUp(end + 0x100000ULL, 0x100000ULL));
    }
    collectExports(rec);
    i32 handle = rec.handle;
    modules_.push_back(std::move(rec));
    LOG_INFO("dynld", "Registered module [%d] %s base=%s exports=%zu tlsId=%u",
             handle, moduleName.c_str(), toHex(modules_.back().image.baseAddr).c_str(),
             modules_.back().exportsByName.size(), modules_.back().tlsModuleId);
    return Result<i32>::success(handle);
}

Result<i32> DynamicLinker::loadModuleFromFile(const std::string& hostPath,
                                              const std::string& moduleName,
                                              bool isMainExecutable) {
    auto streamRes = LocalFileStream::open(hostPath);
    if (!streamRes) return Result<i32>::failure(streamRes.error);
    auto& st = *streamRes.value;
    if (st.size() < 64 || st.size() > 1024ULL * 1024ULL * 1024ULL) {
        return Result<i32>::failure("Module size invalid or exceeds 1 GiB limit: " + hostPath);
    }
    std::vector<u8> buf(static_cast<std::size_t>(st.size()));
    if (!st.readExact(0, buf.data(), buf.size())) {
        return Result<i32>::failure("Failed reading module: " + hostPath);
    }
    return loadModuleFromMemory(buf.data(), buf.size(), moduleName, hostPath, isMainExecutable);
}

Result<i32> DynamicLinker::loadModuleFromVfs(VirtualFileSystem& vfs, const std::string& guestPath) {
    u64 fsize = 0;
    bool isDir = false;
    if (!vfs.stat(guestPath, fsize, isDir) || isDir || fsize < 64) {
        return Result<i32>::failure("VFS module not found: " + guestPath);
    }
    if (fsize > 512ULL * 1024ULL * 1024ULL) {
        return Result<i32>::failure("VFS module exceeds 512 MiB limit: " + guestPath);
    }
    i32 fd = vfs.open(guestPath, 0, 0);
    if (fd < 0) return Result<i32>::failure("Failed opening VFS module: " + guestPath);
    std::vector<u8> buf(static_cast<std::size_t>(fsize));
    i64 got = vfs.read(fd, buf.data(), fsize);
    vfs.close(fd);
    if (got <= 0) return Result<i32>::failure("Empty read on VFS module: " + guestPath);
    buf.resize(static_cast<std::size_t>(got));

    std::string fname = guestPath;
    auto slash = fname.find_last_of("/\\");
    if (slash != std::string::npos) fname = fname.substr(slash + 1);
    return loadModuleFromMemory(buf.data(), buf.size(), fname, guestPath, false);
}

VAddr DynamicLinker::findExport(i32 handle, const std::string& nameOrNid) const {
    const auto* mod = getModule(handle);
    if (!mod) return 0;
    auto it = mod->exportsByName.find(nameOrNid);
    if (it != mod->exportsByName.end()) return it->second.addr;
    it = mod->exportsByNid.find(nameOrNid);
    if (it != mod->exportsByNid.end()) return it->second.addr;
    return 0;
}

VAddr DynamicLinker::findAnyExport(const std::string& nameOrNid, const std::string& libHint) const {
    std::string cleanHint = stripLibSuffix(libHint);
    VAddr weakCandidate = 0;
    // Pass 1: exact library match
    if (!cleanHint.empty()) {
        for (const auto& mod : modules_) {
            if (stripLibSuffix(mod.name) != cleanHint) continue;
            auto it = mod.exportsByName.find(nameOrNid);
            if (it == mod.exportsByName.end()) it = mod.exportsByNid.find(nameOrNid);
            if (it != mod.exportsByName.end()) {
                if (!it->second.weak) return it->second.addr;
                weakCandidate = it->second.addr;
            }
        }
    }
    // Pass 2: cross-module search (strong overrides weak)
    for (const auto& mod : modules_) {
        auto it = mod.exportsByName.find(nameOrNid);
        if (it == mod.exportsByName.end()) it = mod.exportsByNid.find(nameOrNid);
        if (it != mod.exportsByName.end()) {
            if (!it->second.weak) return it->second.addr;
            if (weakCandidate == 0) weakCandidate = it->second.addr;
        }
    }
    return weakCandidate;
}

void DynamicLinker::linkModule(DynModuleRecord& mod) {
    const VAddr bias = mod.image.loadBias;
    mod.image.resolvedImports.clear();
    mod.image.unresolvedImports.clear();

    // Temporarily ensure image pages are writable during relocation patching (e.g., RELRO/data)
    for (const auto& rel : mod.image.relocations) {
        VAddr targetSlot = bias + rel.offset;
        switch (rel.type) {
            case R_X86_64_NONE:
                break;

            case R_X86_64_RELATIVE: {
                VAddr val = static_cast<VAddr>(static_cast<i64>(bias) + rel.addend);
                mem_.write(targetSlot, val);
                break;
            }

            case R_X86_64_DTPMOD64: {
                u64 modId = mod.tlsModuleId > 0 ? mod.tlsModuleId : 1ULL;
                mem_.write(targetSlot, modId);
                break;
            }

            case R_X86_64_DTPOFF64: {
                u64 symVal = 0;
                if (rel.symIdx < mod.image.symbols.size()) symVal = mod.image.symbols[rel.symIdx].value;
                i64 off = static_cast<i64>(symVal) + rel.addend;
                mem_.write(targetSlot, static_cast<u64>(off));
                break;
            }

            case R_X86_64_TPOFF64: {
                u64 symVal = 0;
                if (rel.symIdx < mod.image.symbols.size()) symVal = mod.image.symbols[rel.symIdx].value;
                // Static TLS block placed at +0x100 from FS_BASE (matches Emulator runtime setup)
                i64 off = 0x100 + static_cast<i64>(symVal) + rel.addend;
                mem_.write(targetSlot, static_cast<u64>(off));
                break;
            }

            case R_X86_64_PC32: {
                if (rel.symIdx < mod.image.symbols.size()) {
                    const auto& sym = mod.image.symbols[rel.symIdx];
                    VAddr symAddr = 0;
                    if (sym.shndx != 0 && sym.value != 0) {
                        symAddr = bias + sym.value;
                    } else if (!sym.name.empty()) {
                        symAddr = findAnyExport(sym.name);
                        if (symAddr == 0) {
                            symAddr = hle_.resolve(sym.name, mod.image.neededLibs.empty() ? "" : mod.image.neededLibs[0]);
                        }
                    }
                    if (symAddr != 0) {
                        i64 disp = static_cast<i64>(symAddr) + rel.addend - static_cast<i64>(targetSlot);
                        mem_.write(targetSlot, static_cast<i32>(disp));
                    }
                }
                break;
            }

            case R_X86_64_IRELATIVE: {
                // Record resolver address directly; callers execute init hooks before main.
                VAddr resolver = static_cast<VAddr>(static_cast<i64>(bias) + rel.addend);
                mem_.write(targetSlot, resolver);
                break;
            }

            case R_X86_64_JUMP_SLOT:
            case R_X86_64_GLOB_DAT:
            case R_X86_64_64: {
                if (rel.symIdx >= mod.image.symbols.size()) break;
                const auto& sym = mod.image.symbols[rel.symIdx];
                if (sym.shndx != 0 && sym.value != 0) {
                    VAddr addr = bias + sym.value + static_cast<VAddr>(rel.addend);
                    mem_.write(targetSlot, addr);
                } else if (!sym.name.empty()) {
                    // Prefer real guest PRX export for game-bundled libraries (e.g. libc.prx / libSceFios2.prx),
                    // otherwise resolve module-scoped HLE symbol, otherwise emit tracked stub.
                    VAddr resolved = 0;
                    std::string hint;
                    for (const auto& lib : mod.image.neededLibs) {
                        resolved = hle_.resolve(sym.name, stripLibSuffix(lib));
                        if (resolved != 0) {
                            hint = lib;
                            break;
                        }
                    }
                    if (resolved == 0) {
                        resolved = findAnyExport(sym.name, mod.image.neededLibs.empty() ? "" : mod.image.neededLibs[0]);
                    }
                    if (resolved == 0) {
                        resolved = hle_.resolve(sym.name);
                    }
                    if (resolved != 0) {
                        mem_.write(targetSlot, static_cast<VAddr>(static_cast<i64>(resolved) + rel.addend));
                        mod.image.resolvedImports.push_back(sym.name);
                    } else {
                        std::string modHint = mod.image.neededLibs.empty() ? mod.name : mod.image.neededLibs[0];
                        VAddr stubAddr = hle_.getOrCreateStub(sym.name, modHint);
                        mem_.write(targetSlot, stubAddr);
                        mod.image.unresolvedImports.push_back(sym.name);
                    }
                }
                break;
            }

            default:
                LOG_WARN("dynld", "Unhandled relocation type %u in %s", rel.type, mod.name.c_str());
                break;
        }
    }

    applyRelro(mod);
}

void DynamicLinker::linkAllModules() {
    for (auto& mod : modules_) {
        linkModule(mod);
    }
}

VAddr DynamicLinker::allocateThreadDtv(VAddr mainTlsBase) {
    u64 maxMod = std::max<u64>(nextTlsModId_, 16u);
    u64 dtvBytes = (maxMod + 2u) * 8u;
    VAddr dtvAddr = mem_.heapAlloc(dtvBytes, 16);
    if (dtvAddr == 0) return 0;
    mem_.write(dtvAddr + 0, maxMod); // Generation / slot count
    for (const auto& mod : modules_) {
        if (mod.tlsModuleId == 0 || mod.image.tlsMemSize == 0) continue;
        VAddr block = (mod.tlsModuleId == 1 && mainTlsBase != 0)
                          ? (mainTlsBase + 0x100)
                          : mem_.heapAlloc(std::max<u64>(mod.image.tlsMemSize, 16),
                                           std::max<u64>(mod.image.tlsAlign, 16));
        if (block != 0 && mod.image.tlsAddr != 0 && mod.image.tlsFileSize > 0) {
            mem_.copyWithin(block, mod.image.tlsAddr, mod.image.tlsFileSize);
        }
        mem_.write(dtvAddr + static_cast<u64>(mod.tlsModuleId) * 8u, block);
    }
    return dtvAddr;
}

DynModuleRecord* DynamicLinker::getModule(i32 handle) {
    for (auto& m : modules_) {
        if (m.handle == handle) return &m;
    }
    return nullptr;
}

const DynModuleRecord* DynamicLinker::getModule(i32 handle) const {
    for (const auto& m : modules_) {
        if (m.handle == handle) return &m;
    }
    return nullptr;
}

DynModuleRecord* DynamicLinker::findByName(const std::string& moduleName) {
    std::string target = stripLibSuffix(moduleName);
    for (auto& m : modules_) {
        if (m.name == moduleName || stripLibSuffix(m.name) == target) return &m;
    }
    return nullptr;
}

std::vector<i32> DynamicLinker::moduleHandles() const {
    std::vector<i32> out;
    out.reserve(modules_.size());
    for (const auto& m : modules_) out.push_back(m.handle);
    return out;
}

bool DynamicLinker::findModuleContaining(VAddr addr, DynModuleRecord& out) const {
    for (const auto& m : modules_) {
        if (addr >= m.image.baseAddr && addr < m.image.baseAddr + m.image.imageSize) {
            out = m;
            return true;
        }
    }
    return false;
}

std::vector<std::string> DynamicLinker::autoLoadApp0Modules(VirtualFileSystem& vfs) {
    std::vector<std::string> loaded;
    auto entries = vfs.listDirectory("/app0/sce_module");
    if (entries.empty()) return loaded;

    // Sort so libc.prx and libSceFios2.prx load before game plugins.
    std::sort(entries.begin(), entries.end(), [](const VfsDirEntry& a, const VfsDirEntry& b) {
        auto prio = [](const std::string& n) {
            if (n.find("libc") != std::string::npos) return 0;
            if (n.find("Fios2") != std::string::npos || n.find("fios2") != std::string::npos) return 1;
            return 2;
        };
        int pa = prio(a.name), pb = prio(b.name);
        if (pa != pb) return pa < pb;
        return a.name < b.name;
    });

    for (const auto& e : entries) {
        if (e.isDir) continue;
        if (!endsWithInsensitive(e.name, ".prx") && !endsWithInsensitive(e.name, ".sprx")) continue;
        std::string gpath = "/app0/sce_module/" + e.name;
        auto res = loadModuleFromVfs(vfs, gpath);
        if (res) {
            loaded.push_back(e.name);
        } else {
            LOG_WARN("dynld", "Skipped /app0/sce_module/%s: %s", e.name.c_str(), res.error.c_str());
        }
    }
    return loaded;
}

} // namespace gunther
