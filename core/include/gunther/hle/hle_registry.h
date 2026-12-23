#pragma once

#include "gunther/common/types.h"
#include "gunther/cpu/x86_64_state.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

class MemoryManager;
struct HleContext;

using HleFunc = std::function<void(HleContext& ctx, CpuState& cpu)>;

struct HleSymbolEntry {
    std::string moduleName;
    std::string symbolName;
    std::string nid;
    VAddr thunkAddr = 0;
    HleFunc fn;
    u64 callCount = 0;
};

struct HleCallTrace {
    u64 seq = 0;
    std::string moduleName;
    std::string symbolName;
    std::string nid;
    u64 arg0 = 0;
    u64 arg1 = 0;
    u64 returnValue = 0;
};

class HleRegistry {
public:
    explicit HleRegistry(MemoryManager& mem);

    void reset();
    void registerFunc(const std::string& moduleName, const std::string& symbolName, HleFunc fn);
    void registerNidAlias(const std::string& moduleName, const std::string& nid, const std::string& symbolName, HleFunc fn);

    // Resolve by exact symbol name or Orbis 11-char NID (returns thunk virtual address, or 0)
    VAddr resolve(const std::string& nameOrNid, const std::string& moduleHint = "");
    // Allocate a logging stub thunk for unresolved imports so execution can report clearly
    VAddr getOrCreateStub(const std::string& nameOrNid, const std::string& moduleHint = "");

    bool dispatch(VAddr thunkAddr, HleContext& ctx, CpuState& cpu);
    bool isHleAddress(VAddr addr) const;

    std::vector<HleCallTrace> recentCalls(std::size_t maxCount = 64) const;
    u64 totalCalls() const { return totalCalls_; }
    std::size_t registeredCount() const { return entries_.size(); }

    void registerAllOrbisModules();

private:
    VAddr allocateThunkLocked(std::size_t entryIdx);

    MemoryManager& mem_;
    std::vector<HleSymbolEntry> entries_;
    std::unordered_map<std::string, std::size_t> byName_;
    std::unordered_map<std::string, std::size_t> byNid_;
    std::unordered_map<VAddr, std::size_t> byThunk_;
    std::vector<HleCallTrace> callTrace_;
    std::size_t traceHead_ = 0;
    std::size_t traceCount_ = 0;
    static constexpr std::size_t kMaxTraceEntries = 256;
    u64 nextSeq_ = 1;
    u64 totalCalls_ = 0;
    VAddr nextThunkAddr_ = kHleTrampolineBase;
};

} // namespace gunther
