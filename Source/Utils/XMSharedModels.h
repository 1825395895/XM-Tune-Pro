#pragma once
#if JUCE_MAC
#include <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace OpenTune::XMSharedModels {
inline constexpr char directory[] = "/Library/Application Support/XM Audio/XM Tune Pro/Models/1.0.1";
inline constexpr uid_t owner = 0;
inline constexpr gid_t group = 0;
inline constexpr char repair[] = "共享模型缺失、不可读或校验失败，请修复安装 XM Tune Pro。";

enum class Model { fcpe, hifigan };
inline std::string path(Model m) {
    return std::string(directory) + (m == Model::fcpe ? "/fcpe.onnx" : "/hifigan.onnx");
}

struct Descriptor final {
    int fd;
    explicit Descriptor(int f) : fd(f) {}
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    ~Descriptor() { if (fd >= 0) ::close(fd); }
};

inline bool secure(int fd, struct stat& info, bool folder) {
    return fd >= 0 && ::fstat(fd, &info) == 0
        && (folder ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode) && info.st_nlink == 1)
        && info.st_uid == owner && info.st_gid == group
        && (info.st_mode & 07777) == (folder ? 0755 : 0644);
}

inline bool same(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size
        && a.st_mtimespec.tv_sec == b.st_mtimespec.tv_sec && a.st_mtimespec.tv_nsec == b.st_mtimespec.tv_nsec
        && a.st_ctimespec.tv_sec == b.st_ctimespec.tv_sec && a.st_ctimespec.tv_nsec == b.st_ctimespec.tv_nsec;
}

inline bool directoriesOK() {
    std::string dir(directory);
    for (int i = 0; i < 4; ++i) {
        Descriptor folder(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW_ANY));
        struct stat info{};
        if (!secure(folder.fd, info, true)) return false;
        dir.resize(dir.find_last_of('/'));
    }
    return true;
}

// 仅缓存可用性查询，仍须重新打开并核对文件身份。建会话始终校验传给推理引擎的实际字节。
inline bool verify(Model m, const std::string& requested, std::vector<unsigned char>* output = nullptr) {
    if (output) output->clear();
    if (requested != path(m) || !directoriesOK()) return false;
    constexpr int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW_ANY | O_NONBLOCK;
    Descriptor file(::open(requested.c_str(), flags));
    const size_t length = m == Model::fcpe ? 43340548 : 56616643;
    struct stat before{};
    if (!secure(file.fd, before, false) || before.st_size != static_cast<off_t>(length)) return false;
    struct Cache { std::mutex lock; struct stat stamp{}; };
    static Cache entries[2];
    auto& cache = entries[m == Model::fcpe ? 0 : 1];
    {
        std::lock_guard<std::mutex> guard(cache.lock);
        if (!output && same(before, cache.stamp)) return true;
    }
    std::vector<unsigned char> bytes(length);
    size_t used = 0;
    while (used < length) {
        const auto n = ::read(file.fd, bytes.data() + used, length - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        used += static_cast<size_t>(n);
    }
    unsigned char digest[CC_SHA256_DIGEST_LENGTH]{};
    CC_SHA256(bytes.data(), static_cast<CC_LONG>(length), digest);
    const char* expected = m == Model::fcpe
        ? "013b507acd406de122b61ee497300ac6be082511101bc2136b886e48d9737e5d"
        : "b297c0c790dbcfe6b2123d87cc20bf8718969f91ffa3170a198c8fb53686155d";
    constexpr char hex[] = "0123456789abcdef";
    for (auto byte : digest) {
        if (*expected++ != hex[byte >> 4] || *expected++ != hex[byte & 15]) return false;
    }
    Descriptor current(::open(requested.c_str(), flags));
    struct stat after{};
    if (!secure(current.fd, after, false) || !same(before, after) || !directoriesOK()) return false;
    {
        std::lock_guard<std::mutex> guard(cache.lock);
        cache.stamp = after;
    }
    if (output) output->swap(bytes);
    return true;
}
}
#endif
