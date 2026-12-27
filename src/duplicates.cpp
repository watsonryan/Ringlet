#include "duplicates.hpp"
#include "checked_path.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace ringlet {
namespace {
using Clock = std::chrono::steady_clock;
constexpr size_t sample = 8192;
constexpr size_t block = 128 * 1024;

using detail::Handle;

bool matches(const struct stat& s, const Node& n) {
#ifdef __APPLE__
    if (s.st_flags & SF_DATALESS) return false; // avoid fetching cloud placeholders
#endif
    return detail::matches_file(s, n);
}

struct File {
    const Node& node;
    const char* name;
    Handle parent, file;

    File(const Tree& t, Id id)
        : node(t.nodes[id]), name(t.name(id).data()), parent(detail::checked_parent(t, node.parent)) {
        struct stat s{};
        if (parent.fd < 0) return;
        if (fstatat(parent.fd, name, &s, AT_SYMLINK_NOFOLLOW) || !matches(s, node)) return;
        // O_NONBLOCK also avoids waiting on a FIFO swapped in after fstatat.
        file.fd = openat(parent.fd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    }

    bool valid() const {
        struct stat s{};
        return file.fd >= 0 && !fstat(file.fd, &s) && matches(s, node) &&
               !fstatat(parent.fd, name, &s, AT_SYMLINK_NOFOLLOW) && matches(s, node);
    }
};

// A key starts as a logical length and is progressively refined by content.
// Zero is the root directory's ID and can never identify a candidate file.
struct Candidate {
    uint64_t key;
    Id id;
};
using Iter = std::vector<Candidate>::iterator;

template <class Visit> void runs(Iter first, Iter end, Visit visit) {
    while (first != end) {
        auto last = first + 1;
        while (last != end && last->key == first->key) ++last;
        if (last - first > 1) visit(first, last);
        first = last;
    }
}

class Search {
    const Tree& tree;
    const DuplicateOptions& options;
    DuplicateResult result;
    Clock::time_point next_update{};
    uint64_t candidates = 0;
    std::vector<char> left = std::vector<char>(block), right = std::vector<char>(block);

    void cancel() const {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("Duplicate search cancelled");
    }

    void report(Id id, bool force = false) {
        cancel();
        if (!options.progress) return;
        auto now = Clock::now();
        if (force || now >= next_update) {
            options.progress({result.checked, candidates, result.bytes_read, tree.path(id)});
            next_update = now + std::chrono::milliseconds(100);
            cancel();
        }
    }

    bool read_at(int fd, Id id, uint64_t offset, size_t count, char* data) {
        while (count) {
            report(id);
            ssize_t n = pread(fd, data, count, static_cast<off_t>(offset));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            result.bytes_read += n;
            count -= n;
            offset += n;
            data += n;
        }
        return true;
    }

    bool digest(Candidate& item, bool partial) {
        File f(tree, item.id);
        if (!f.valid()) return false;
        uint64_t size = f.node.logical_size;
        item.key = 0;
        // Stream fixed-sized blocks through the standard library hash. The
        // result only narrows the candidate set; equality requires every byte.
        for (uint64_t pos = 0; pos < size;) {
            size_t n = std::min<uint64_t>(partial ? sample : block, size - pos);
            if (!read_at(f.file.fd, item.id, pos, n, left.data())) return false;
            auto hash = std::hash<std::string_view>{}({left.data(), n});
            item.key ^= hash + 0x9e3779b97f4a7c15ULL + (item.key << 6) + (item.key >> 2);
            pos += n;
            if (partial && pos == sample) pos = size - sample;
        }
        return f.valid();
    }

    void skip(Candidate& item) {
        item.id = 0;
        ++result.skipped;
    }

    void order(Iter begin, Iter end) {
        size_t comparisons = 0;
        std::sort(begin, end, [&](const auto& a, const auto& b) {
            if ((++comparisons & 65535) == 0) cancel();
            return a.key > b.key;
        });
    }

    // Compare each bucket to an open representative. In a hash collision,
    // unmatched files remain for the next pass. If the representative goes
    // stale its matches are retried with a new representative.
    void verify(Iter begin, Iter end) {
        std::vector<Iter> same;
        for (auto a = begin; a + 1 != end; ++a) {
            if (!a->id) continue;
            report(a->id);
            File ref(tree, a->id);
            if (!ref.valid()) {
                skip(*a);
                continue;
            }
            same.clear();
            auto size = ref.node.logical_size;
            for (auto b = a + 1; b != end; ++b) {
                if (!b->id) continue;
                File other(tree, b->id);
                if (!other.valid()) {
                    skip(*b);
                    continue;
                }
                uint64_t pos = 0;
                while (pos < size) {
                    auto n = std::min<uint64_t>(block, size - pos);
                    if (!read_at(ref.file.fd, a->id, pos, n, left.data())) {
                        skip(*a);
                        break;
                    }
                    if (!read_at(other.file.fd, b->id, pos, n, right.data())) {
                        skip(*b);
                        break;
                    }
                    if (std::memcmp(left.data(), right.data(), n)) break;
                    pos += n;
                }
                if (!a->id) break;
                if (!b->id) continue;
                if (!other.valid())
                    skip(*b);
                else if (pos == size)
                    same.push_back(b);
            }
            if (!a->id) continue;
            if (!ref.valid()) {
                skip(*a);
                continue;
            }
            if (same.empty()) continue;
            auto& group = result.groups.emplace_back();
            group.size = size;
            group.files.push_back(a->id);
            for (auto b : same) group.files.push_back(std::exchange(b->id, 0));
            std::sort(group.files.begin(), group.files.end(),
                      [&](Id i, Id j) { return tree.path(i) < tree.path(j); });
        }
    }

    void refine(Iter begin, Iter end, bool first) {
        bool partial = first && begin->key > 2 * sample;
        for (auto it = begin; it != end; ++it) {
            report(it->id);
            if (!digest(*it, partial)) skip(*it);
            if (first) ++result.checked;
        }
        end = std::partition(begin, end, [](const auto& item) { return item.id; });
        order(begin, end);
        runs(begin, end, [&](Iter a, Iter b) {
            if (partial)
                refine(a, b, false);
            else
                verify(a, b);
        });
    }

  public:
    Search(const Tree& t, const DuplicateOptions& o) : tree(t), options(o) {}

    DuplicateResult run() {
        std::vector<Candidate> files;
        for (Id id = 1; id < tree.nodes.size(); ++id) {
            if ((id & 16383) == 0) cancel();
            const auto& node = tree.nodes[id];
            if (!node.is_dir && node.logical_size && node.logical_size >= options.min_size)
                files.push_back({node.logical_size, id});
        }
        order(files.begin(), files.end());
        runs(files.begin(), files.end(), [&](Iter a, Iter b) { candidates += b - a; });
        report(0);
        runs(files.begin(), files.end(), [&](Iter a, Iter b) { refine(a, b, true); });
        std::sort(result.groups.begin(), result.groups.end(), [&](const auto& a, const auto& b) {
            if (a.extra_bytes() != b.extra_bytes()) return a.extra_bytes() > b.extra_bytes();
            return tree.path(a.files.front()) < tree.path(b.files.front());
        });
        report(0, true);
        return std::move(result);
    }
};
} // namespace

DuplicateResult find_duplicates(const Tree& tree, const DuplicateOptions& options) {
    return Search(tree, options).run();
}
} // namespace ringlet
