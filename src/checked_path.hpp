#pragma once
#include "scan.hpp"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace ringlet::detail {
struct Handle {
    int fd;
    explicit Handle(int value = -1) : fd(value) {}
    Handle(Handle&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~Handle() {
        if (fd >= 0) close(fd);
    }
};

// O_NOFOLLOW protects only the final component. Also reject symlinks in
// ancestor paths, including directories renamed since the original scan.
inline Handle parent_directory(std::string path) {
    constexpr int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
#ifdef O_NOFOLLOW_ANY
    return Handle(open(path.c_str(), (flags & ~O_NOFOLLOW) | O_NOFOLLOW_ANY));
#else
    Handle parent(open("/", flags));
    for (size_t i = 1; i < path.size() && parent.fd >= 0;) {
        auto end = path.find('/', i);
        if (end != std::string::npos) path[end] = 0;
        int child = openat(parent.fd, path.c_str() + i, flags);
        close(parent.fd);
        parent.fd = child;
        if (end == std::string::npos) break;
        i = end + 1;
    }
    return parent;
#endif
}

inline Handle checked_parent(const Tree& t, Id id) {
    auto parent = parent_directory(t.path(id));
    struct stat s{};
    const auto& dir = t.nodes[id];
    if (parent.fd < 0 || fstat(parent.fd, &s) || !S_ISDIR(s.st_mode) || s.st_dev != dir.dev ||
        s.st_ino != dir.ino)
        return Handle{};
    return parent;
}

inline bool matches_file(const struct stat& s, const Node& n) {
#ifdef __APPLE__
    auto ns = s.st_mtimespec.tv_nsec;
#else
    auto ns = s.st_mtim.tv_nsec;
#endif
    return S_ISREG(s.st_mode) && s.st_dev == n.dev && s.st_ino == n.ino &&
           uint64_t(s.st_size) == n.logical_size && s.st_mtime == n.modified && ns == n.modified_ns;
}

} // namespace ringlet::detail
