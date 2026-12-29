#pragma once

#include "gunther/common/types.h"

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace gunther {

// 64-bit random-access stream eliminating full-file buffering for multi-GB Orbis eboot.bin & fPKGs.
class IFileStream {
public:
    virtual ~IFileStream() = default;
    virtual u64 size() const = 0;
    virtual std::size_t readAt(u64 offset, void* dst, std::size_t bytes) const = 0;
    virtual std::string path() const = 0;

    bool readExact(u64 offset, void* dst, std::size_t bytes) const {
        return readAt(offset, dst, bytes) == bytes;
    }
};

class MemoryFileStream final : public IFileStream {
public:
    MemoryFileStream(const u8* data, std::size_t size, std::string virtualPath = "<memory>");
    MemoryFileStream(std::vector<u8> owned, std::string virtualPath = "<memory>");

    u64 size() const override { return size_; }
    std::size_t readAt(u64 offset, void* dst, std::size_t bytes) const override;
    std::string path() const override { return path_; }

private:
    std::vector<u8> owned_;
    const u8* data_ = nullptr;
    std::size_t size_ = 0;
    std::string path_;
};

class LocalFileStream final : public IFileStream {
public:
    static Result<std::unique_ptr<LocalFileStream>> open(const std::string& filePath);
    // Wraps an already-opened POSIX file descriptor (e.g. from Android SAF ContentResolver).
    static Result<std::unique_ptr<LocalFileStream>> fromOwnedFd(int fd, const std::string& virtualPath);
    ~LocalFileStream() override;

    LocalFileStream(const LocalFileStream&) = delete;
    LocalFileStream& operator=(const LocalFileStream&) = delete;

    u64 size() const override { return fileSize_; }
    std::size_t readAt(u64 offset, void* dst, std::size_t bytes) const override;
    std::string path() const override { return path_; }

private:
    LocalFileStream() = default;
    std::string path_;
    u64 fileSize_ = 0;
#if defined(_WIN32)
    void* fileHandle_ = nullptr;
    mutable std::mutex mutex_;
#else
    int fd_ = -1;
#endif
};

} // namespace gunther
