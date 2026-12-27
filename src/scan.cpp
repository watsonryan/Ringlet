#include "scan.hpp"
#include "estimate.hpp"
#include "quick.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <utility>

#if defined(__APPLE__) && !defined(RINGLET_PORTABLE_SCAN)
#define RINGLET_BULK_SCAN
#include <sys/attr.h>
#include <sys/vnode.h>
#endif

namespace ringlet {
namespace {
using Clock = std::chrono::steady_clock;
constexpr int open_flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;

struct Descriptor {
    int fd;
    explicit Descriptor(int value) : fd(value) {}
    Descriptor(Descriptor&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~Descriptor() {
        if (fd >= 0) close(fd);
    }
};

struct Key {
    dev_t dev;
    uint64_t ino;
    bool operator==(const Key&) const = default;
};
// Directory identities are checked once and never erased. Open addressing
// avoids a heap allocation and pointer chase per directory. Keep the full
// inode, including zero, and use a separate table per device.
class Inodes {
    std::vector<uint64_t> slots;
    size_t used = 0;
    bool zero_seen = false;
    unsigned shift = 64;

    bool place(uint64_t inode) {
        size_t index = (inode * 0x9e3779b97f4a7c15ULL) >> shift;
        while (slots[index]) {
            if (slots[index] == inode) return false;
            index = (index + 1) & (slots.size() - 1);
        }
        slots[index] = inode;
        return true;
    }

  public:
    bool insert(uint64_t inode) {
        if (!inode) return !std::exchange(zero_seen, true);
        if (used * 4 >= slots.size() * 3) {
            auto old = std::move(slots);
            shift = old.empty() ? 58 : shift - 1;
            slots.assign(size_t{1} << (64 - shift), 0);
            for (auto value : old)
                if (value) place(value);
        }
        if (!place(inode)) return false;
        ++used;
        return true;
    }
};

struct Identities {
    Inodes directories, hardlinks;
};

// Grow the name buffer by 50% and keep offsets within 32 bits.
void ensure(std::vector<char>& arena, size_t extra) {
    if (arena.size() + extra <= arena.capacity()) return;
    if (extra > UINT32_MAX - arena.size())
        throw std::runtime_error("Scan exceeds the index or filename storage limit");
    auto capacity = std::max<size_t>(4096, arena.capacity() + arena.capacity() / 2);
    arena.reserve(std::min<size_t>(UINT32_MAX, std::max(capacity, arena.size() + extra)));
}

void append(std::string& path, std::string_view name) {
    if (!path.ends_with('/')) path += '/';
    path += name;
}

// A directory is read into worker-local buffers. All of its children are
// committed together so that concurrent scans preserve contiguous ID ranges.
struct Entry {
    Key key;
    uint64_t size, logical_size;
    int64_t modified;
    uint32_t name;
    uint32_t modified_ns : 30;
    bool directory : 1, linked : 1;
};

struct Frame {
    std::shared_ptr<Descriptor> handle;
    Id next, end;      // range of sibling IDs in Scanner::directories
    Id branch, second; // node IDs of the first two ancestors, zero at the root
};

class Scanner {
    const ScanOptions& options;
    Tree tree;
    dev_t root_device = 0, data_device = 0;
    Identities home;
    std::unordered_map<dev_t, Identities> other_devices;
    std::vector<Id> directories;
    // Only interactive scans maintain live totals in the first two levels.
    uint64_t root_metadata = 0, nested_bytes = 0;
    using Top = std::array<std::pair<Id, uint64_t>, 5>;
    Top largest{}, nested{};
    std::unordered_map<Id, Top> second_level;
    Id preview = 0, priority = 0;
    bool shown_bytes = false;

    static void track(Top& top, Id id, uint64_t size) {
        if (top.back().first && size <= top.back().second) return;
        size_t i = 0;
        while (i + 1 < top.size() && top[i].first != id && top[i].first) ++i;
        top[i] = {id, size};
        while (i && top[i - 1].second < size) {
            std::swap(top[i - 1], top[i]);
            --i;
        }
    }

    bool unique(const Entry& e) {
        auto& ids = e.key.dev == root_device ? home : other_devices[e.key.dev];
        return (e.directory ? ids.directories : ids.hardlinks).insert(e.key.ino);
    }
    uint64_t items = 0, bytes = 0, closed = 0;
    ScanEstimate estimate;
    const Clock::time_point start_time = Clock::now();
    Clock::time_point next_update{};

    // The mutex protects the queue, tree, identity sets and progress. No
    // directory enumeration, metadata lookup or openat runs under this lock.
    std::mutex mutex;
    std::condition_variable ready;
    std::vector<Frame> pending, preferred;
    unsigned active = 0, waiting = 0, peak = 1;
    Id queued = 0;
    const unsigned capacity;
    unsigned target;
    Clock::time_point checkpoint{};
    uint64_t previous_items = 0, completed = 0;
    unsigned trial_from = 0, cooldown = 0;
    bool try_more = true;
    double baseline = 0;
    std::exception_ptr failure;
    std::atomic<bool> stopped{false};

    void check_cancel() const {
        if (stopped.load(std::memory_order_relaxed) ||
            (options.cancel && options.cancel->load(std::memory_order_relaxed)))
            throw std::runtime_error("Scan cancelled");
    }

    Top child_totals(Id id, uint64_t* total = nullptr) const {
        const auto& folder = tree.nodes[id];
        Top top{};
        if (total) *total = 0;
        for (Id i = folder.first; i < folder.first + folder.count; ++i) {
            if (!(i & 16383)) check_cancel();
            const auto& child = tree.nodes[i];
            if (total) *total += child.size;
            if (child.size || child.is_dir) track(top, i, child.size);
        }
        return top;
    }

    ScanProgress::Item item(Id child, uint64_t size) const {
        return {std::string(tree.name(child)), size, tree.nodes[child].is_dir, child};
    }

    void publish(ScanProgress update, bool final = false) {
        const auto now = Clock::now();
        update.pending_dirs = directories.size() + 1 - closed;
        update.percent_done =
            final ? 100.
                  : estimate.update(std::chrono::duration<double>(now - start_time).count(), items,
                                    closed, update.pending_dirs);
        update.workers = target;
        update.peak_workers = peak;
        const bool first_bytes = update.folder_bytes && !shown_bytes;
        if (first_bytes) shown_bytes = true;
        options.progress(std::move(update));
        next_update = now + std::chrono::milliseconds(first_bytes ? 22 : 90);
        check_cancel();
    }

    void report(Id id, bool final = false) {
        check_cancel();
        if (!options.progress) return;
        bool force = final || (!id && tree.nodes[0].first);
        if (options.preview_dir) {
            auto requested = options.preview_dir->load(std::memory_order_relaxed);
            if (requested >= tree.nodes.size() || !tree.nodes[requested].is_dir) requested = 0;
            if (requested != preview || (requested == id && tree.nodes[id].first) || final) {
                if (preview != requested) shown_bytes = false;
                preview = requested;
                force = true;
                if (preview) nested = child_totals(preview, &nested_bytes);
            }
        }
        auto observed = preview ? nested_bytes : bytes - root_metadata;
        if (!force && (shown_bytes || !observed) && Clock::now() < next_update) return;
        ScanProgress update{items, bytes, tree.path(id), {}, preview};
        update.folder_bytes = observed;
        update.recursive = final || !tree.nodes[preview].parent;
        for (auto [child, size] : preview ? nested : largest) {
            if (!child || (!size && !options.preview_dir)) break;
            auto row = item(child, size);
            if (!preview && row.is_dir) {
                // Small branches cost at most five visits per refresh. The
                // larger ones maintain an incremental top five as we scan.
                auto found = second_level.find(child);
                auto children = found == second_level.end() ? child_totals(child) : found->second;
                for (auto [nested_id, n] : children) {
                    if (!nested_id || (!n && !options.preview_dir)) break;
                    row.children.push_back(item(nested_id, n));
                }
            }
            update.largest.push_back(std::move(row));
        }
        publish(std::move(update), final);
    }

    struct Worker {
        Scanner& scanner;
        const ScanOptions& options;
        Id id = 0, branch = 0, second = 0;
        int parent_fd = -1;
        std::string quick_path;
        bool discovery = false;
        uint64_t pruned = 0;
        Key expected{};
        const char* basename = nullptr;
        std::shared_ptr<Descriptor> parent;
        std::vector<Entry> entries;
        std::vector<char> names;
        std::vector<std::string> errors;
        uint64_t read = 0, skipped = 0, links = 0, mounts = 0, excluded = 0, special = 0;

        explicit Worker(Scanner& s) : scanner(s), options(s.options) {}

        void reset() {
            read = skipped = links = mounts = excluded = special = pruned = 0;
            discovery = false;
            entries.clear();
            names.clear();
            errors.clear();
        }

        std::string path() const {
            std::lock_guard lock(scanner.mutex);
            return scanner.tree.path(id);
        }

        void error(int code, const char* name = nullptr) {
            if (++skipped > 16) return;
            std::string message = path();
            if (name) append(message, name);
            errors.push_back(message + ": " + std::generic_category().message(code));
        }

        void directory_error(int code) {
            if (id == 0) throw std::system_error(code, std::generic_category(), scanner.tree.root);
            error(code);
        }

        // The root can itself contain millions of files. Until the IDs
        // become stable at commit, preview only guaranteed-unique sizes.
        Top partial{};
        size_t sampled = 0;
        uint64_t partial_bytes = 0;

        void early_root() {
            bool throttled = sampled && Clock::now() < scanner.next_update;
            if (throttled && scanner.shown_bytes) return;
            while (sampled < entries.size()) {
                const auto& entry = entries[sampled++];
                if (entry.linked) continue;
                uint64_t size = entry.directory ? 0 : entry.size;
                partial_bytes += size;
                if (size || (entry.directory && options.preview_dir))
                    track(partial, static_cast<Id>(sampled), size);
            }
            if (!partial.front().first || (throttled && !partial_bytes)) return;
            ScanProgress update{scanner.items, scanner.bytes + partial_bytes, scanner.tree.root, {}};
            update.folder_bytes = partial_bytes;
            for (auto [index, size] : partial) {
                if (!index) break;
                const auto& e = entries[index - 1];
                update.largest.push_back({names.data() + e.name, size, e.directory, UINT32_MAX});
            }
            scanner.publish(std::move(update));
        }

        bool wanted(const char* name) {
            if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) return false;
            ++read;
            if ((read & 255) == 0 || (!id && !sampled && read == 32)) {
                scanner.check_cancel();
                if (options.progress) {
                    if (!id) {
                        scanner.items += read;
                        read = 0;
                        early_root();
                    } else {
                        std::lock_guard lock(scanner.mutex);
                        scanner.items += read;
                        read = 0;
                        scanner.report(id);
                    }
                }
            }
            for (const auto& pattern : options.exclude) {
                if (fnmatch(pattern.c_str(), name, 0) == 0) {
                    ++excluded;
                    return false;
                }
            }
#ifdef __APPLE__
            // The startup volume already exposes Data through firmlinks.
            if (scanner.tree.root == "/" && !std::strcmp(name, "Data") && path() == "/System/Volumes") {
                ++mounts;
                return false;
            }
#endif
            return true;
        }

        void insert(const char* name, bool dir, Key key, uint64_t allocated, uint64_t logical,
                    timespec modified, bool linked) {
            if (!options.cross_mounts && key.dev != scanner.root_device &&
                key.dev != scanner.data_device) {
                ++mounts;
                return;
            }
            if ((options.quick && dir && quick_private(name)) ||
                (discovery && !quick_include(scanner.tree.root, quick_path, name, dir, parent_fd))) {
                ++pruned;
                return;
            }
            auto length = std::strlen(name) + 1;
            ensure(names, length);
            if (dir) logical = 0;
            entries.push_back({key, options.apparent ? logical : allocated, logical, modified.tv_sec,
                               static_cast<uint32_t>(names.size()),
                               dir ? 0u : static_cast<uint32_t>(modified.tv_nsec), dir, linked});
            names.insert(names.end(), name, name + length);
        }

        void read_one(int fd, const char* name) {
            struct stat s{};
            if (fstatat(fd, name, &s, AT_SYMLINK_NOFOLLOW) != 0) return error(errno, name);
            if (S_ISLNK(s.st_mode)) {
                ++links;
                return;
            }
            bool dir = S_ISDIR(s.st_mode);
            if (!dir && !S_ISREG(s.st_mode)) {
                ++special;
                return;
            }
#ifdef __APPLE__
            auto modified = s.st_mtimespec;
#else
            auto modified = s.st_mtim;
#endif
            insert(name, dir, {s.st_dev, s.st_ino}, uint64_t(s.st_blocks) * 512, s.st_size, modified,
                   !dir && s.st_nlink > 1);
        }

#ifdef RINGLET_BULK_SCAN
        // Darwin packs fields on 4-byte boundaries. With FSOPT_PACK_INVAL_ATTRS,
        // VDIR and VREG share this prefix. VREG has one extra off_t for length.
#pragma pack(push, 4)
        struct Record {
            uint32_t length;
            attribute_set_t returned;
            uint32_t error;
            attrreference_t name;
            dev_t dev;
            fsobj_type_t type;
            timespec modified;
            uint32_t flags;
            uint64_t ino;
            uint32_t mount_or_links;
            off_t size;
        };
#pragma pack(pop)
        alignas(8) char buffer[65536];

        bool bulk(int fd) {
            attrlist attrs{};
            attrs.bitmapcount = ATTR_BIT_MAP_COUNT;
            attrs.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_ERROR | ATTR_CMN_NAME |
                               ATTR_CMN_DEVID | ATTR_CMN_OBJTYPE | ATTR_CMN_MODTIME | ATTR_CMN_FLAGS |
                               ATTR_CMN_FILEID;
            attrs.dirattr = ATTR_DIR_MOUNTSTATUS | ATTR_DIR_ALLOCSIZE;
            attrs.fileattr = ATTR_FILE_LINKCOUNT | ATTR_FILE_ALLOCSIZE | ATTR_FILE_DATALENGTH;
            bool first = true;
            for (;;) {
                int count = getattrlistbulk(fd, &attrs, buffer, sizeof(buffer), FSOPT_PACK_INVAL_ATTRS);
                if (!count) return true;
                if (count < 0) {
                    if (errno == EINTR) continue;
                    if (first) return false;
                    directory_error(errno);
                    return true;
                }
                first = false;
                size_t cursor = 0;
                while (count--) {
                    Record r;
                    if (cursor + sizeof(r) > sizeof(buffer)) {
                        directory_error(EIO);
                        return true;
                    }
                    const char* start = buffer + cursor;
                    std::memcpy(&r, start, sizeof(r));
                    if (r.length < sizeof(r) || r.length > sizeof(buffer) - cursor) {
                        directory_error(EIO);
                        return true;
                    }
                    cursor += r.length;
                    const auto offset = offsetof(Record, name) + size_t(r.name.attr_dataoffset);
                    if (!(r.returned.commonattr & ATTR_CMN_NAME) || offset < sizeof(r) ||
                        offset >= r.length || !r.name.attr_length ||
                        r.name.attr_length > r.length - offset ||
                        start[offset + r.name.attr_length - 1] != 0) {
                        error(r.error ? r.error : EIO);
                        continue;
                    }
                    const char* name = start + offset;
                    if (!wanted(name)) continue;
                    bool dir = r.type == VDIR;
                    // Bulk metadata refers to the underlying mount point or
                    // firmlink, whereas fstatat returns the visible directory.
                    if (r.error || r.returned.commonattr != attrs.commonattr ||
                        (dir && (r.returned.dirattr != attrs.dirattr || (r.flags & SF_FIRMLINK) ||
                                 r.mount_or_links)) ||
                        (!dir && (r.returned.fileattr != attrs.fileattr ||
                                  offset < sizeof(r) + sizeof(off_t)))) {
                        read_one(fd, name);
                    } else if (r.type == VLNK) {
                        ++links;
                    } else if (!dir && r.type != VREG) {
                        ++special;
                    } else {
                        off_t logical = 0;
                        if (!dir) std::memcpy(&logical, start + sizeof(r), sizeof(logical));
                        insert(name, dir, {r.dev, r.ino}, r.size, logical, r.modified,
                               !dir && r.mount_or_links > 1);
                    }
                }
            }
        }
#endif

        void enumerate(int fd) {
            if (options.quick) {
                parent_fd = fd;
                quick_path = path();
                discovery = !quick_whole(scanner.tree.root, quick_path);
            }
#ifdef RINGLET_BULK_SCAN
            if (bulk(fd)) return;
            // Do not mix readdir and getattrlistbulk on the same open file.
            Descriptor copy(openat(fd, ".", open_flags));
#else
            Descriptor copy(fcntl(fd, F_DUPFD_CLOEXEC, 0));
#endif
            if (copy.fd < 0) return directory_error(errno);
            auto close_dir = [](DIR* stream) { closedir(stream); };
            std::unique_ptr<DIR, decltype(close_dir)> dir(fdopendir(copy.fd));
            if (!dir) return directory_error(errno);
            copy.fd = -1; // owned by DIR
            for (;;) {
                errno = 0;
                auto* entry = readdir(dir.get());
                if (!entry) {
                    if (errno == EINTR) continue;
                    if (errno) directory_error(errno);
                    return;
                }
                if (wanted(entry->d_name)) read_one(fd, entry->d_name);
            }
        }
    };

    // Changing the visit order of siblings leaves every parent before its
    // children in the final reduction. History affects order only, never size.
    void schedule(const Worker& w, Id first, Id end) {
        if (end - first < 2 || (!options.progress && !options.previous) || (w.second && !w.discovery))
            return;
        std::unordered_map<std::string_view, double> previous;
        if (!w.id && options.previous && options.previous->root == tree.root &&
            !options.previous->nodes.empty()) {
            const auto& old = *options.previous;
            const auto& root = old.nodes.front();
            for (Id i = root.first; i < root.first + root.count; ++i) {
                const auto& n = old.nodes[i];
                if (n.is_dir)
                    previous.emplace(old.name(i), n.size + 65536.0 * n.files + 262144.0 * n.dirs);
            }
        }
        std::vector<std::pair<double, Id>> ranked;
        bool any = false;
        ranked.reserve(end - first);
        for (Id i = first; i < end; ++i) {
            if (!(i & 16383)) check_cancel();
            Id child = directories[i];
            auto name = tree.name(child);
            double score = scan_priority(name);
            auto old = previous.find(name);
            if (old != previous.end()) score += old->second;
            any |= score > 0;
            ranked.emplace_back(score, child);
        }
        if (!any) return;
        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });
        for (auto [score, id] : ranked) directories[first++] = id;
    }

    bool in_focus(Id id) const {
        if (!priority) return false;
        while (id && id != priority) id = tree.nodes[id].parent;
        return id != 0;
    }

    // Partition on a focus change, then send new work to its matching
    // queue at commit. This also handles a directory already being read.
    void prioritize() {
        if (!options.priority_dir) return;
        Id requested = options.priority_dir->load(std::memory_order_relaxed);
        if (requested >= tree.nodes.size() || !tree.nodes[requested].is_dir) requested = 0;
        if (requested == priority) return;
        priority = requested;
        for (auto& frame : preferred) pending.push_back(std::move(frame));
        preferred.clear();
        if (!priority) return;
        auto promote = [&](Frame& frame) {
            Id parent = tree.nodes[directories[frame.next]].parent;
            if (in_focus(parent)) {
                preferred.push_back(std::move(frame));
                return true;
            }
            if (parent != tree.nodes[priority].parent) return false;
            auto first = directories.begin() + frame.next, end = directories.begin() + frame.end;
            auto selected = std::find(first, end, priority);
            if (selected == end) return false;
            // Split off the selected child, retaining its siblings for later.
            std::iter_swap(first, selected);
            preferred.push_back({frame.handle, frame.next, frame.next + 1, frame.branch, frame.second});
            return ++frame.next == frame.end;
        };
        size_t kept = 0;
        for (size_t i = 0; i < pending.size(); ++i) {
            if (promote(pending[i])) continue;
            if (i != kept) pending[kept] = std::move(pending[i]);
            ++kept;
        }
        pending.resize(kept);
    }

    // When work is backlogged, compare two short throughput windows. A
    // directory costs several syscalls even when it has no entries. Prefer
    // fewer workers for comparable throughput. Explicit --jobs never adapts.
    void adapt() {
        if (options.jobs || capacity < 3 || (++completed & 15)) return;
        auto now = Clock::now();
        double seconds = std::chrono::duration<double>(now - checkpoint).count();
        if (seconds < .15) return;
        double rate = (items - previous_items + 8.0 * completed) / seconds;
        previous_items = items;
        completed = 0;
        checkpoint = now;
        if (active < target || !queued) return;
        if (trial_from) {
            double threshold = trial_from < target ? 1.04 : .97;
            if (rate < baseline * threshold) target = trial_from;
            trial_from = 0;
            cooldown = 2;
            return;
        }
        if (cooldown) {
            --cooldown;
            return;
        }
        baseline = rate;
        trial_from = target;
        if (target == capacity) try_more = false;
        if (target <= 2) try_more = true;
        target = try_more ? std::min(capacity, target + 2) : std::max(2u, target - 2);
        try_more = !try_more;
    }

    // Pop one child of the most recently discovered group of siblings. A
    // descriptor stays open only until its final child has opened its own.
    bool take(Worker& w, std::unique_lock<std::mutex>& lock) {
        auto available = [&] { return failure || (queued && active < target) || !active; };
        if (!available()) {
            ++waiting;
            ready.wait(lock, available);
            --waiting;
        }
        if (failure || !queued) return false;
        check_cancel();
        prioritize();
        auto& stack = preferred.empty() ? pending : preferred;
        Frame& frame = stack.back();
        w.id = directories[frame.next++];
        w.branch = frame.branch ? frame.branch : w.id;
        w.second = frame.second ? frame.second : (frame.branch ? w.id : 0);
        const auto& node = tree.nodes[w.id];
        w.expected = {node.dev, node.ino};
        w.parent = frame.handle;
        // The name pages never reallocate and all names are NUL terminated.
        w.basename = tree.name(w.id).data();
        if (frame.next == frame.end) stack.pop_back();
        --queued;
        peak = std::max(peak, ++active);
        return true;
    }

    uint32_t save_name(const Worker& w, size_t i) {
        auto begin = w.entries[i].name;
        auto end = i + 1 == w.entries.size() ? w.names.size() : w.entries[i + 1].name;
        if (tree.names.size() + (end - begin) > Tree::page_size) {
            if (tree.full_pages.size() == UINT32_MAX / Tree::page_size)
                throw std::runtime_error("Scan exceeds the filename storage limit");
            tree.full_pages.push_back(std::move(tree.names));
            tree.names = {};
            tree.names.reserve(Tree::page_size);
        }
        auto offset = tree.full_pages.size() * Tree::page_size + tree.names.size();
        tree.names.insert(tree.names.end(), w.names.data() + begin, w.names.data() + end);
        return static_cast<uint32_t>(offset);
    }

    void commit(Worker& w, Descriptor& fd) {
        check_cancel();
        items += w.read;
        tree.skipped += w.skipped;
        tree.links += w.links;
        tree.excluded += w.excluded;
        tree.special += w.special;
        tree.mounts += w.mounts;
        tree.pruned += w.pruned;
        for (auto& msg : w.errors) {
            if (tree.errors.size() >= 16) break;
            tree.errors.push_back(std::move(msg));
        }
        auto& dir = tree.nodes[w.id];
        dir.incomplete = w.skipped || w.links || w.excluded || w.special || w.mounts;
        dir.first = static_cast<Id>(tree.nodes.size());
        auto first_directory = static_cast<Id>(directories.size());
        auto before = bytes;
        const auto direct_before = dir.size;
        const bool preview_root = !w.id && options.progress;
        const bool live = options.progress && (!w.id || w.id == w.branch || w.id == w.second);
        const size_t count = w.entries.size();
        // The usual small directory fits within the current page. In that
        // case copy its names once, regardless of how many files it has.
        auto offset = tree.full_pages.size() * Tree::page_size + tree.names.size();
        bool fits = tree.names.size() + w.names.size() <= Tree::page_size;
        if (fits) tree.names.insert(tree.names.end(), w.names.begin(), w.names.end());
        for (size_t i = 0; i < count; ++i) {
            if ((i & 16383) == 16383) check_cancel();
            const auto& entry = w.entries[i];
            // Reject cycles through same-device bind mounts as well.
            if ((entry.directory || entry.linked) && !unique(entry)) {
                if (entry.directory)
                    ++tree.mounts;
                else
                    ++tree.duplicates;
                dir.incomplete = true;
                continue;
            }
            if (tree.nodes.size() == UINT32_MAX) throw std::runtime_error("Too many entries to index");
            Node node;
            node.parent = w.id;
            node.name = fits ? static_cast<uint32_t>(offset + entry.name) : save_name(w, i);
            node.is_dir = entry.directory;
            node.dev = entry.key.dev;
            node.ino = entry.key.ino;
            node.files = !node.is_dir;
            node.size = entry.size;
            node.modified = entry.modified;
            node.modified_ns = entry.modified_ns;
            node.logical_size = entry.logical_size;
            bytes += node.size;
            if (preview_root) {
                if (node.size || (entry.directory && options.preview_dir))
                    track(largest, static_cast<Id>(tree.nodes.size()), node.size);
            }
            if (entry.directory && options.quick && !std::strcmp(w.names.data() + entry.name, ".git")) {
                // The project detector needs the marker but not Git's object store.
                ++tree.pruned;
                ++dir.dirs;
                dir.modified = std::max(dir.modified, node.modified);
                if (!live) dir.size += node.size;
            } else if (entry.directory) {
                directories.push_back(static_cast<Id>(tree.nodes.size()));
            } else {
                if (!live) dir.size += node.size;
                ++dir.files;
                dir.modified = std::max(dir.modified, node.modified);
            }
            tree.nodes.push_back(node);
        }
        dir.count = static_cast<Id>(tree.nodes.size()) - dir.first;
        if (options.progress) {
            auto delta = bytes - before;
            tree.nodes[0].size = bytes;
            if (w.id) {
                auto& branch = tree.nodes[w.branch];
                branch.size += delta;
                track(largest, w.branch, branch.size);
                if (w.second) {
                    auto& second = tree.nodes[w.second];
                    second.size += delta;
                    if (branch.count > largest.size())
                        track(second_level[w.branch], w.second, second.size);
                    if (preview == w.branch) {
                        nested_bytes += delta;
                        track(nested, w.second, second.size);
                    }
                } else if (branch.count > largest.size()) {
                    second_level[w.branch] = child_totals(w.branch);
                }
                if (preview && preview != w.branch && dir.parent == preview) {
                    nested_bytes += dir.size - direct_before;
                    track(nested, w.id, dir.size);
                }
            }
        }
        auto end = static_cast<Id>(directories.size());
        ++closed;
        report(w.id);
        if (first_directory != end) {
            schedule(w, first_directory, end);
            auto& stack = in_focus(w.id) ? preferred : pending;
            stack.push_back(
                {std::make_shared<Descriptor>(std::move(fd)), first_directory, end, w.branch, w.second});
            queued += end - first_directory;
        }
        if (w.id) adapt();
        --active;
        if (!waiting) return;
        if (!active && !queued) {
            ready.notify_all();
        } else if (queued > 1 && active + 1 < target) {
            // The current worker claims the next task before releasing the
            // lock. Only wake peers for surplus work with free capacity.
            auto count = std::min({waiting, queued - 1, target - active - 1});
            for (unsigned i = 0; i < count; ++i) ready.notify_one();
        }
    }

    void fail() {
        std::lock_guard lock(mutex);
        if (!failure) failure = std::current_exception();
        stopped.store(true, std::memory_order_relaxed);
        ready.notify_all();
    }

    void work() noexcept {
        try {
            Worker w(*this);
            // Commit the previous directory and take its successor in one
            // critical section. Open and close descriptors outside it.
            Descriptor child(-1);
            std::unique_lock lock(mutex);
            while (take(w, lock)) {
                lock.unlock();
                w.reset();
                if (child.fd >= 0) close(child.fd);
                child.fd = openat(w.parent->fd, w.basename, open_flags);
                int code = errno;
                w.parent.reset();
                struct stat s{};
                if (child.fd < 0)
                    w.directory_error(code);
                else if (fstat(child.fd, &s) < 0)
                    w.directory_error(errno);
                else if (s.st_dev != w.expected.dev || s.st_ino != w.expected.ino)
                    w.directory_error(ESTALE);
                else
                    w.enumerate(child.fd);
                lock.lock();
                commit(w, child);
            }
        } catch (...) {
            fail();
        }
    }

    void start(const std::string& root) {
        tree.scanned_at = std::time(nullptr);
        Descriptor fd(open(root.c_str(), open_flags));
        struct stat s{};
        if (fd.fd < 0 || fstat(fd.fd, &s)) throw std::system_error(errno, std::generic_category(), root);
        tree.root = root;
        tree.quick = options.quick;
        if (options.previous && options.previous->root == root && options.previous->quick == tree.quick)
            estimate.previous_work = ScanEstimate::work(
                options.previous->entries_seen,
                options.previous->nodes.empty() ? 0 : 1ULL + options.previous->nodes[0].dirs);
        const auto base = root == "/" ? "/" : root.substr(root.rfind('/') + 1);
        tree.names.reserve(Tree::page_size);
        tree.names.assign(base.c_str(), base.c_str() + base.size() + 1);
        Node node;
        node.is_dir = true;
        node.dev = root_device = data_device = s.st_dev;
        node.ino = s.st_ino;
        node.size = bytes = root_metadata = options.apparent ? 0 : uint64_t(s.st_blocks) * 512;
        node.modified = s.st_mtime;
        tree.nodes.push_back(node);
        home.directories.insert(node.ino);
#ifdef __APPLE__
        // Firmlinks (such as /Users) may report the startup volume's Data
        // device instead of the sealed system device on some installations.
        struct stat data{};
        if (root == "/" && stat("/System/Volumes/Data", &data) == 0) data_device = data.st_dev;
#endif
        Worker w(*this);
        report(0);
        active = 1;
        w.enumerate(fd.fd);
        commit(w, fd);
    }

  public:
    explicit Scanner(const ScanOptions& opts)
        : options(opts), capacity(opts.jobs ? std::min(32u, opts.jobs)
                                            : std::clamp(std::thread::hardware_concurrency(), 1u, 12u)),
          target(capacity) {}

    Tree run(const std::string& root) {
        check_cancel();
        start(root);
        if (queued) {
            checkpoint = Clock::now();
            previous_items = items;
            unsigned jobs = capacity;
            std::vector<std::thread> pool;
            pool.reserve(jobs - 1);
            try {
                for (unsigned i = 1; i < jobs; ++i) pool.emplace_back(&Scanner::work, this);
                work();
            } catch (...) {
                fail();
            }
            for (auto& thread : pool) thread.join();
            if (failure) std::rethrow_exception(failure);
        }
        // File totals were accumulated at insertion. Parents precede their
        // children, so only directories need a second pass.
        for (size_t i = directories.size(); i; --i) {
            if ((i & 65535) == 0) check_cancel();
            const auto& child = tree.nodes[directories[i - 1]];
            auto& parent = tree.nodes[child.parent];
            // Interactive scans have already accumulated the first two
            // levels in order to show recursive totals during traversal.
            if (!options.progress || tree.nodes[parent.parent].parent) parent.size += child.size;
            parent.files += child.files;
            parent.dirs += child.dirs + 1;
            parent.modified = std::max(parent.modified, child.modified);
            parent.incomplete |= child.incomplete;
        }
        tree.entries_seen = items;
        report(0, true);
        return std::move(tree);
    }
};
} // namespace

Tree scan(const std::string& root, const ScanOptions& options) { return Scanner(options).run(root); }

std::string Tree::path(Id id) const {
    std::vector<Id> chain;
    for (; id; id = nodes.at(id).parent) chain.push_back(id);
    auto result = root;
    while (!chain.empty()) {
        append(result, name(chain.back()));
        chain.pop_back();
    }
    return result;
}
} // namespace ringlet
