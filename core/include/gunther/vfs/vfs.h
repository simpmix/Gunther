#pragma once

#include "gunther/common/types.h"

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gunther {

struct VfsMount {
    std::string guestPrefix;
    std::string hostRoot;
    bool readOnly = false;
};

struct VfsOpenFile {
    std::string guestPath;
    std::string hostPath;
    std::vector<u8> memoryData;
    bool inMemory = false;
    bool writable = false;
    bool isNullDevice = false;
    u64 offset = 0;
    void* hostHandle = nullptr; // FILE*
};

struct VfsDirEntry {
    std::string name;
    bool isDir = false;
    u64 size = 0;
};

// Sandboxed Orbis Virtual File System (/app0, /data, /savedata0, /tmp, /dev/null)
class VirtualFileSystem {
public:
    VirtualFileSystem();
    ~VirtualFileSystem();

    void reset();
    void mount(const std::string& guestPrefix, const std::string& hostRoot, bool readOnly = false);
    void registerMemoryFile(const std::string& guestPath, std::vector<u8> data);
    void clearMemoryFiles();

    i32 open(const std::string& guestPath, i32 flags, i32 mode);
    i32 close(i32 fd);
    i64 read(i32 fd, u8* dst, u64 size);
    i64 write(i32 fd, const u8* src, u64 size);
    i64 lseek(i32 fd, i64 offset, i32 whence);
    bool stat(const std::string& guestPath, u64& outSize, bool& outIsDir) const;
    bool exists(const std::string& guestPath) const;
    std::vector<VfsDirEntry> listDirectory(const std::string& guestPath) const;
    i32 mkdir(const std::string& guestPath);
    i32 unlink(const std::string& guestPath);
    i32 rename(const std::string& oldGuestPath, const std::string& newGuestPath);
    std::string resolveHostPath(const std::string& guestPath, bool* outReadOnly = nullptr) const;

private:
    static std::string normalizeGuestPath(const std::string& path);

    mutable std::mutex mutex_;
    std::vector<VfsMount> mounts_;
    std::unordered_map<std::string, std::vector<u8>> memFiles_;
    std::unordered_map<i32, VfsOpenFile> openFiles_;
    i32 nextFd_ = 3; // 0=stdin, 1=stdout, 2=stderr
};

} // namespace gunther
