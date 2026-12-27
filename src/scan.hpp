#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

namespace ringlet {
using Id = uint32_t;
struct Node {
    uint64_t size = 0, ino = 0;
    dev_t dev = 0;
    Id parent = 0, first = 0, count = 0;
    uint32_t name = 0;            // offset into names, trailing NUL
    uint32_t files = 0, dirs = 0; // recursive; files count themselves
    // A fractional second fits in 30 bits, sharing one word with two flags.
    uint32_t modified_ns : 30 = 0; // files only
    bool is_dir : 1 = false;
    bool incomplete : 1 = false; // any errors or omissions in subtree
    int64_t modified = 0;        // newest mtime in subtree, Unix seconds (0 unknown)
    uint64_t logical_size = 0;   // file length in either reporting mode
};
struct Tree {
    // Fixed-size blocks avoid copying the full index as a scan grows.
    std::deque<Node> nodes;
    // The active page also serves small trees. Full pages stay in place, so
    // extending the index never copies a previously scanned tree of names.
    static constexpr size_t page_size = 256 * 1024;
    std::vector<char> names;
    std::vector<std::vector<char>> full_pages;
    std::string root; // absolute canonical path
    uint64_t skipped = 0, links = 0, duplicates = 0, mounts = 0, excluded = 0, special = 0;
    std::vector<std::string> errors;
    bool quick = false;
    uint64_t pruned = 0;
    uint64_t entries_seen = 0; // Includes filtered entries, for rescan progress.
    int64_t scanned_at = 0;    // Scan start, in Unix seconds.
    std::string_view name(Id id) const {
        auto offset = nodes[id].name;
        auto page = offset / page_size;
        const auto& storage = page == full_pages.size() ? names : full_pages[page];
        return storage.data() + offset % page_size;
    }
    std::string path(Id id) const;
};
struct ScanProgress {
    struct Item {
        std::string name;
        uint64_t bytes;
        bool is_dir;
        Id id = 0;
        std::vector<Item> children{};
    };
    uint64_t items = 0, bytes = 0;
    std::string path;
    std::vector<Item> largest;
    Id folder = 0;
    unsigned workers = 1;
    uint64_t folder_bytes = 0;
    bool recursive = true;
    uint64_t pending_dirs = 0;
    double percent_done = 0;   // Estimated traversal progress. 100 only after reduction.
    unsigned peak_workers = 1; // high-water mark of concurrent directory reads
};
struct ScanOptions {
    unsigned jobs = 0; // 0 selects a bounded default
    bool apparent = false, cross_mounts = false;
    std::vector<std::string> exclude;
    std::atomic<bool>* cancel = nullptr;
    std::function<void(ScanProgress)> progress;
    const std::atomic<Id>* preview_dir = nullptr; // request by ID from a previous progress snapshot
    const Tree* previous = nullptr;
    const std::atomic<Id>* priority_dir = nullptr;
    bool quick = false;
};
// Caller passes canonical directory. Throw std::runtime_error on failure or cancellation.
Tree scan(const std::string& root, const ScanOptions& options = {});
} // namespace ringlet
