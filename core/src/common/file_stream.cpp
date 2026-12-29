#include "gunther/common/file_stream.h"

#include <algorithm>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gunther {

MemoryFileStream::MemoryFileStream(const u8* data, std::size_t size, std::string virtualPath)
    : data_(data), size_(size), path_(std::move(virtualPath)) {}

MemoryFileStream::MemoryFileStream(std::vector<u8> owned, std::string virtualPath)
    : owned_(std::move(owned)), data_(owned_.data()), size_(owned_.size()), path_(std::move(virtualPath)) {}

std::size_t MemoryFileStream::readAt(u64 offset, void* dst, std::size_t bytes) const {
    if (!dst || bytes == 0 || !data_ || offset >= size_) return 0;
    std::size_t avail = static_cast<std::size_t>(std::min<u64>(bytes, size_ - offset));
    std::memcpy(dst, data_ + offset, avail);
    return avail;
}

Result<std::unique_ptr<LocalFileStream>> LocalFileStream::open(const std::string& filePath) {
#if defined(_WIN32)
    int wlen = MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return Result<std::unique_ptr<LocalFileStream>>::failure("Invalid UTF-8 path: " + filePath);
    std::wstring wpath(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, filePath.c_str(), -1, wpath.data(), wlen);
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return Result<std::unique_ptr<LocalFileStream>>::failure("Failed to open file: " + filePath);
    }
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0) {
        CloseHandle(h);
        return Result<std::unique_ptr<LocalFileStream>>::failure("Failed to stat file size: " + filePath);
    }
    std::unique_ptr<LocalFileStream> s(new LocalFileStream());
    s->path_ = filePath;
    s->fileSize_ = static_cast<u64>(li.QuadPart);
    s->fileHandle_ = h;
    return Result<std::unique_ptr<LocalFileStream>>::success(std::move(s));
#else
    int fd = ::open(filePath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return Result<std::unique_ptr<LocalFileStream>>::failure("Failed to open file: " + filePath);
    }
    return fromOwnedFd(fd, filePath);
#endif
}

Result<std::unique_ptr<LocalFileStream>> LocalFileStream::fromOwnedFd(int fd, const std::string& virtualPath) {
#if defined(_WIN32)
    (void)fd;
    (void)virtualPath;
    return Result<std::unique_ptr<LocalFileStream>>::failure("fromOwnedFd unsupported on Windows");
#else
    if (fd < 0) return Result<std::unique_ptr<LocalFileStream>>::failure("Invalid file descriptor");
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < 0) {
        ::close(fd);
        return Result<std::unique_ptr<LocalFileStream>>::failure("Failed to fstat fd: " + virtualPath);
    }
    std::unique_ptr<LocalFileStream> s(new LocalFileStream());
    s->path_ = virtualPath;
    s->fileSize_ = static_cast<u64>(st.st_size);
    s->fd_ = fd;
    return Result<std::unique_ptr<LocalFileStream>>::success(std::move(s));
#endif
}

LocalFileStream::~LocalFileStream() {
#if defined(_WIN32)
    if (fileHandle_) {
        CloseHandle(static_cast<HANDLE>(fileHandle_));
        fileHandle_ = nullptr;
    }
#else
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
#endif
}

std::size_t LocalFileStream::readAt(u64 offset, void* dst, std::size_t bytes) const {
    if (!dst || bytes == 0 || offset >= fileSize_) return 0;
    std::size_t toRead = static_cast<std::size_t>(std::min<u64>(bytes, fileSize_ - offset));
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(mutex_);
    if (!fileHandle_) return 0;
    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(static_cast<HANDLE>(fileHandle_), pos, nullptr, FILE_BEGIN)) return 0;
    std::size_t total = 0;
    u8* out = static_cast<u8*>(dst);
    while (total < toRead) {
        DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(toRead - total, 16u * 1024u * 1024u));
        DWORD got = 0;
        if (!ReadFile(static_cast<HANDLE>(fileHandle_), out + total, chunk, &got, nullptr) || got == 0) break;
        total += got;
    }
    return total;
#else
    if (fd_ < 0) return 0;
    std::size_t total = 0;
    u8* out = static_cast<u8*>(dst);
    while (total < toRead) {
        ssize_t got = pread(fd_, out + total, toRead - total, static_cast<off_t>(offset + total));
        if (got <= 0) break;
        total += static_cast<std::size_t>(got);
    }
    return total;
#endif
}

} // namespace gunther
