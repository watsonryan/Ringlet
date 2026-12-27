#pragma once
#include "scan.hpp"

namespace ringlet {
struct DuplicateGroup {
    uint64_t size = 0; // logical length of one file
    std::vector<Id> files;
    uint64_t extra_bytes() const { return files.empty() ? 0 : size * (files.size() - 1); }
};
struct DuplicateProgress {
    uint64_t checked = 0, candidates = 0, bytes_read = 0;
    std::string path;
};
struct DuplicateOptions {
    uint64_t min_size = 1;
    std::atomic<bool>* cancel = nullptr;
    std::function<void(DuplicateProgress)> progress;
};
struct DuplicateResult {
    std::vector<DuplicateGroup> groups;
    uint64_t skipped = 0, checked = 0, bytes_read = 0;
};
// Only matching lengths are read. Every group is confirmed byte-for-byte.
DuplicateResult find_duplicates(const Tree& tree, const DuplicateOptions& options = {});
} // namespace ringlet
