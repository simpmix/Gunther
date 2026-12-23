#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>

namespace gunther {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using f32 = float;
using f64 = double;
using VAddr = std::uint64_t;
using PAddr = std::uint64_t;

constexpr u64 kPageSize = 0x1000ULL;
constexpr u64 kPageMask = kPageSize - 1ULL;
constexpr u64 kLargePageSize = 0x4000ULL; // Orbis 16KB logical page granularity

// Standard Orbis error codes (SCE_OK / POSIX errno conventions)
constexpr i32 SCE_OK = 0;
constexpr i32 SCE_KERNEL_ERROR_EINVAL = static_cast<i32>(0x80020016);
constexpr i32 SCE_KERNEL_ERROR_ENOENT = static_cast<i32>(0x80020002);
constexpr i32 SCE_KERNEL_ERROR_ENOMEM = static_cast<i32>(0x8002000C);
constexpr i32 SCE_KERNEL_ERROR_EACCES = static_cast<i32>(0x8002000D);
constexpr i32 SCE_KERNEL_ERROR_EBADF = static_cast<i32>(0x80020009);
constexpr i32 SCE_KERNEL_ERROR_EEXIST = static_cast<i32>(0x80020011);
constexpr i32 SCE_KERNEL_ERROR_EAGAIN = static_cast<i32>(0x80020023);
constexpr i32 SCE_KERNEL_ERROR_ESRCH = static_cast<i32>(0x80020003);
constexpr i32 SCE_KERNEL_ERROR_ENOSYS = static_cast<i32>(0x8002004E);

// Synthetic virtual memory layout used by Gunther's Orbis runtime
constexpr VAddr kDefaultExeBase = 0x0000000000400000ULL;
constexpr VAddr kDefaultModuleBase = 0x0000000020000000ULL;
constexpr VAddr kDefaultStackTop = 0x00000007F0000000ULL;
constexpr u64 kDefaultStackSize = 0x0000000000800000ULL; // 8 MiB
constexpr VAddr kDefaultTlsBase = 0x00000007FF000000ULL;
constexpr u64 kDefaultTlsSize = 0x0000000000040000ULL; // 256 KiB
constexpr VAddr kDirectMemBase = 0x0000000800000000ULL;
constexpr VAddr kFlexibleMemBase = 0x0000001000000000ULL;
constexpr VAddr kHeapBase = 0x0000002000000000ULL;
constexpr u64 kDefaultHeapSize = 0x0000000010000000ULL; // 256 MiB heap window
constexpr VAddr kHleTrampolineBase = 0x000000F000000000ULL;
constexpr u64 kHleTrampolineSize = 0x0000000000100000ULL; // 1 MiB for HLE thunks
constexpr VAddr kExitSentinelAddr = 0x000000F000FFFFF0ULL;

// Special pseudo-instruction emitted in HLE trampolines:
// 0x0F 0x0B = UD2 would fault; we use a dedicated 2-byte escape 0x0F 0x0B? Better:
// Use `0x0F 0xFF <imm32>`? No, keep trampolines valid-ish:
// 0xF1 (INT1/ICEBP) is never emitted by compilers; followed by imm32 thunk ID + 0xC3 (RET).
// Even better: when PC enters [kHleTrampolineBase, kHleTrampolineBase + kHleTrampolineSize)
// our CPU dispatches directly to the registered HLE handler and simulates RET cleanly.
constexpr u8 kHleTrapOpcode = 0xF1; // ICEBP sentinel
constexpr u8 kExitTrapOpcode = 0xF4; // HLT sentinel

constexpr u64 alignDown(u64 value, u64 alignment) {
    return value & ~(alignment - 1ULL);
}

constexpr u64 alignUp(u64 value, u64 alignment) {
    return (value + alignment - 1ULL) & ~(alignment - 1ULL);
}

inline std::string toHex(u64 value, int width = 16) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out(static_cast<std::size_t>(width), '0');
    for (int i = width - 1; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kHex[value & 0xFULL];
        value >>= 4;
    }
    return "0x" + out;
}

template <typename T>
struct Result {
    bool ok = false;
    T value{};
    std::string error;

    static Result success(T v) { return Result{true, std::move(v), {}}; }
    static Result failure(std::string msg) { return Result{false, {}, std::move(msg)}; }
    explicit operator bool() const { return ok; }
};

template <>
struct Result<void> {
    bool ok = false;
    std::string error;

    static Result success() { return Result{true, {}}; }
    static Result failure(std::string msg) { return Result{false, std::move(msg)}; }
    explicit operator bool() const { return ok; }
};

} // namespace gunther
