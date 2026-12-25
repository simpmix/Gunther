#include "gunther/vfs/vfs.h"
#include "gunther/common/logger.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>

namespace gunther {

namespace {
constexpr i32 kO_ACCMODE = 0x0003;
constexpr i32 kO_WRONLY  = 0x0001;
constexpr i32 kO_RDWR    = 0x0002;
constexpr i32 kO_CREAT   = 0x0200; // FreeBSD/Orbis O_CREAT
constexpr i32 kO_TRUNC   = 0x0400; // FreeBSD/Orbis O_TRUNC
} // namespace

VirtualFileSystem::VirtualFileSystem() = default;

VirtualFileSystem::~VirtualFileSystem() {
    reset();
}

void VirtualFileSystem::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [fd, f] : openFiles_) {
        if (f.hostHandle) {
            std::fclose(static_cast<FILE*>(f.hostHandle));
            f.hostHandle = nullptr;
        }
    }
    openFiles_.clear();
    nextFd_ = 3;
}

void VirtualFileSystem::mount(const std::string& guestPrefix, const std::string& hostRoot, bool readOnly) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string prefix = normalizeGuestPath(guestPrefix);
    mounts_.erase(
        std::remove_if(mounts_.begin(), mounts_.end(),
                       [&prefix](const VfsMount& m) { return m.guestPrefix == prefix; }),
        mounts_.end());
    mounts_.push_back(VfsMount{prefix, hostRoot, readOnly});
    LOG_DEBUG("vfs", "Mounted %s -> %s (%s)", prefix.c_str(), hostRoot.c_str(), readOnly ? "RO" : "RW");
}

void VirtualFileSystem::registerMemoryFile(const std::string& guestPath, std::vector<u8> data) {
    std::lock_guard<std::mutex> lock(mutex_);
    memFiles_[normalizeGuestPath(guestPath)] = std::move(data);
}

void VirtualFileSystem::clearMemoryFiles() {
    std::lock_guard<std::mutex> lock(mutex_);
    memFiles_.clear();
}

std::string VirtualFileSystem::normalizeGuestPath(const std::string& path) {
    std::string replaced = path;
    std::replace(replaced.begin(), replaced.end(), '\\', '/');
    std::vector<std::string> parts;
    std::stringstream ss(replaced);
    std::string token;
    while (std::getline(ss, token, '/')) {
        if (token.empty() || token == ".") continue;
        if (token == "..") {
            if (!parts.empty()) parts.pop_back();
            continue;
        }
        parts.push_back(token);
    }
    std::string out = "/";
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return out;
}

std::string VirtualFileSystem::resolveHostPath(const std::string& guestPath, bool* outReadOnly) const {
    std::string norm = normalizeGuestPath(guestPath);
    const VfsMount* best = nullptr;
    for (const auto& m : mounts_) {
        if (norm == m.guestPrefix ||
            (norm.size() > m.guestPrefix.size() &&
             norm.compare(0, m.guestPrefix.size(), m.guestPrefix) == 0 &&
             norm[m.guestPrefix.size()] == '/')) {
            if (!best || m.guestPrefix.size() > best->guestPrefix.size()) {
                best = &m;
            }
        }
    }
    if (!best) return {};
    if (outReadOnly) *outReadOnly = best->readOnly;
    std::string rel = norm.substr(best->guestPrefix.size());
    if (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
    std::filesystem::path joined = std::filesystem::path(best->hostRoot) / rel;
    return joined.string();
}

i32 VirtualFileSystem::open(const std::string& guestPath, i32 flags, i32 /*mode*/) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string norm = normalizeGuestPath(guestPath);
    bool wantsWrite = ((flags & kO_ACCMODE) == kO_WRONLY) || ((flags & kO_ACCMODE) == kO_RDWR) || (flags & kO_CREAT);

    if (norm == "/dev/null" || norm == "/dev/zero") {
        i32 fd = nextFd_++;
        VfsOpenFile f;
        f.guestPath = norm;
        f.isNullDevice = true;
        f.writable = wantsWrite;
        openFiles_.emplace(fd, std::move(f));
        return fd;
    }

    auto memIt = memFiles_.find(norm);
    if (memIt != memFiles_.end()) {
        i32 fd = nextFd_++;
        VfsOpenFile f;
        f.guestPath = norm;
        f.inMemory = true;
        f.writable = false;
        f.memoryData = memIt->second;
        openFiles_.emplace(fd, std::move(f));
        return fd;
    }

    bool readOnly = true;
    std::string hostPath = resolveHostPath(norm, &readOnly);
    if (hostPath.empty()) return SCE_KERNEL_ERROR_ENOENT;
    if (wantsWrite && readOnly) return SCE_KERNEL_ERROR_EACCES;

    const char* fmode = "rb";
    if (wantsWrite) {
        if ((flags & kO_CREAT) || (flags & kO_TRUNC)) {
            fmode = "w+b";
        } else {
            fmode = "r+b";
        }
    }
    FILE* fp = std::fopen(hostPath.c_str(), fmode);
    if (!fp && wantsWrite && (flags & kO_CREAT)) {
        std::filesystem::create_directories(std::filesystem::path(hostPath).parent_path());
        fp = std::fopen(hostPath.c_str(), "w+b");
    }
    if (!fp) return SCE_KERNEL_ERROR_ENOENT;

    i32 fd = nextFd_++;
    VfsOpenFile f;
    f.guestPath = norm;
    f.hostPath = hostPath;
    f.writable = wantsWrite;
    f.hostHandle = fp;
    openFiles_.emplace(fd, std::move(f));
    return fd;
}

i32 VirtualFileSystem::close(i32 fd) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = openFiles_.find(fd);
    if (it == openFiles_.end()) return SCE_KERNEL_ERROR_EBADF;
    if (it->second.hostHandle) {
        std::fclose(static_cast<FILE*>(it->second.hostHandle));
    }
    openFiles_.erase(it);
    return SCE_OK;
}

i64 VirtualFileSystem::read(i32 fd, u8* dst, u64 size) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = openFiles_.find(fd);
    if (it == openFiles_.end()) return SCE_KERNEL_ERROR_EBADF;
    auto& f = it->second;
    if (f.isNullDevice) {
        if (f.guestPath == "/dev/zero") {
            std::memset(dst, 0, static_cast<std::size_t>(size));
            return static_cast<i64>(size);
        }
        return 0;
    }
    if (f.inMemory) {
        if (f.offset >= f.memoryData.size()) return 0;
        u64 avail = f.memoryData.size() - f.offset;
        u64 n = std::min(avail, size);
        std::memcpy(dst, f.memoryData.data() + f.offset, static_cast<std::size_t>(n));
        f.offset += n;
        return static_cast<i64>(n);
    }
    if (!f.hostHandle) return SCE_KERNEL_ERROR_EBADF;
    std::size_t n = std::fread(dst, 1, static_cast<std::size_t>(size), static_cast<FILE*>(f.hostHandle));
    f.offset += n;
    return static_cast<i64>(n);
}

i64 VirtualFileSystem::write(i32 fd, const u8* src, u64 size) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = openFiles_.find(fd);
    if (it == openFiles_.end()) return SCE_KERNEL_ERROR_EBADF;
    auto& f = it->second;
    if (f.isNullDevice) return static_cast<i64>(size);
    if (!f.writable || !f.hostHandle) return SCE_KERNEL_ERROR_EBADF;
    std::size_t n = std::fwrite(src, 1, static_cast<std::size_t>(size), static_cast<FILE*>(f.hostHandle));
    f.offset += n;
    return static_cast<i64>(n);
}

i64 VirtualFileSystem::lseek(i32 fd, i64 offset, i32 whence) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = openFiles_.find(fd);
    if (it == openFiles_.end()) return SCE_KERNEL_ERROR_EBADF;
    auto& f = it->second;
    if (f.inMemory) {
        i64 target = 0;
        if (whence == SEEK_SET) target = offset;
        else if (whence == SEEK_CUR) target = static_cast<i64>(f.offset) + offset;
        else if (whence == SEEK_END) target = static_cast<i64>(f.memoryData.size()) + offset;
        else return SCE_KERNEL_ERROR_EINVAL;
        if (target < 0) return SCE_KERNEL_ERROR_EINVAL;
        f.offset = static_cast<u64>(target);
        return target;
    }
    if (!f.hostHandle) return 0;
    FILE* fp = static_cast<FILE*>(f.hostHandle);
#if defined(_WIN32)
    if (_fseeki64(fp, offset, whence) != 0) return SCE_KERNEL_ERROR_EINVAL;
    i64 pos = _ftelli64(fp);
#else
    if (fseeko(fp, static_cast<off_t>(offset), whence) != 0) return SCE_KERNEL_ERROR_EINVAL;
    i64 pos = static_cast<i64>(ftello(fp));
#endif
    if (pos >= 0) f.offset = static_cast<u64>(pos);
    return pos;
}

bool VirtualFileSystem::stat(const std::string& guestPath, u64& outSize, bool& outIsDir) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string norm = normalizeGuestPath(guestPath);
    auto memIt = memFiles_.find(norm);
    if (memIt != memFiles_.end()) {
        outSize = memIt->second.size();
        outIsDir = false;
        return true;
    }
    std::string hostPath = resolveHostPath(norm, nullptr);
    if (hostPath.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(hostPath, ec)) return false;
    outIsDir = std::filesystem::is_directory(hostPath, ec);
    outSize = outIsDir ? 0 : static_cast<u64>(std::filesystem::file_size(hostPath, ec));
    return !ec;
}

bool VirtualFileSystem::exists(const std::string& guestPath) const {
    u64 sz = 0;
    bool isDir = false;
    return stat(guestPath, sz, isDir);
}

std::vector<VfsDirEntry> VirtualFileSystem::listDirectory(const std::string& guestPath) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<VfsDirEntry> out;
    std::string norm = normalizeGuestPath(guestPath);
    if (norm.back() != '/' && norm != "/") {
        // prefix match helper
    }
    std::string prefix = (norm == "/") ? "/" : (norm + "/");
    std::unordered_map<std::string, VfsDirEntry> seen;
    for (const auto& [path, bytes] : memFiles_) {
        if (path.rfind(prefix, 0) == 0 && path.size() > prefix.size()) {
            std::string rest = path.substr(prefix.size());
            auto slash = rest.find('/');
            if (slash == std::string::npos) {
                seen[rest] = VfsDirEntry{rest, false, bytes.size()};
            } else {
                std::string dirName = rest.substr(0, slash);
                if (!seen.count(dirName)) seen[dirName] = VfsDirEntry{dirName, true, 0};
            }
        }
    }
    std::string hostPath = resolveHostPath(norm, nullptr);
    if (!hostPath.empty()) {
        std::error_code ec;
        if (std::filesystem::is_directory(hostPath, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(hostPath, ec)) {
                if (ec) break;
                std::string name = entry.path().filename().string();
                bool isDir = entry.is_directory(ec);
                u64 sz = isDir ? 0 : static_cast<u64>(entry.file_size(ec));
                seen[name] = VfsDirEntry{name, isDir, sz};
            }
        }
    }
    out.reserve(seen.size());
    for (auto& [_, e] : seen) out.push_back(std::move(e));
    std::sort(out.begin(), out.end(), [](const VfsDirEntry& a, const VfsDirEntry& b) {
        return a.name < b.name;
    });
    return out;
}

i32 VirtualFileSystem::mkdir(const std::string& guestPath) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool ro = true;
    std::string hostPath = resolveHostPath(guestPath, &ro);
    if (hostPath.empty()) return SCE_KERNEL_ERROR_ENOENT;
    if (ro) return SCE_KERNEL_ERROR_EACCES;
    std::error_code ec;
    std::filesystem::create_directories(hostPath, ec);
    return ec ? SCE_KERNEL_ERROR_EINVAL : SCE_OK;
}

i32 VirtualFileSystem::unlink(const std::string& guestPath) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool ro = true;
    std::string hostPath = resolveHostPath(guestPath, &ro);
    if (hostPath.empty()) return SCE_KERNEL_ERROR_ENOENT;
    if (ro) return SCE_KERNEL_ERROR_EACCES;
    std::error_code ec;
    bool removed = std::filesystem::remove(hostPath, ec);
    return (removed && !ec) ? SCE_OK : SCE_KERNEL_ERROR_ENOENT;
}

i32 VirtualFileSystem::rename(const std::string& oldGuestPath, const std::string& newGuestPath) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool roOld = true, roNew = true;
    std::string hostOld = resolveHostPath(oldGuestPath, &roOld);
    std::string hostNew = resolveHostPath(newGuestPath, &roNew);
    if (hostOld.empty() || hostNew.empty()) return SCE_KERNEL_ERROR_ENOENT;
    if (roOld || roNew) return SCE_KERNEL_ERROR_EACCES;
    std::error_code ec;
    std::filesystem::rename(hostOld, hostNew, ec);
    return ec ? SCE_KERNEL_ERROR_EINVAL : SCE_OK;
}

} // namespace gunther
