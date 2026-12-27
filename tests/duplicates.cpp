#include "duplicates.hpp"

#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ringlet;

namespace {
struct Fixture {
    fs::path root;

    Fixture() {
        auto name = (fs::temp_directory_path() / "ringlet-duplicates-XXXXXX").string();
        if (!mkdtemp(name.data())) throw std::runtime_error("mkdtemp failed");
        root = fs::canonical(name);
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    void write(const fs::path& path, const std::string& content) {
        fs::create_directories((root / path).parent_path());
        std::ofstream stream(root / path, std::ios::binary);
        stream << content;
        if (!stream) throw std::runtime_error("fixture write failed");
    }
};

std::set<std::string> names(const Tree& tree, const DuplicateGroup& group) {
    std::set<std::string> result;
    for (Id id : group.files) result.insert(tree.path(id).substr(tree.root.size() + 1));
    return result;
}

// Files with similar allocation sizes but different lengths are distinct.
// Multiple directory entries for one hard link do not count as extra copies.
void groups_by_content() {
    Fixture f;
    f.write("a", "abc");
    f.write("nested/b", "abc");
    f.write("nested/c", "abc");
    f.write("d", "abd");
    f.write("other", "abcd");
    f.write("empty", "");
    f.write("empty-2", "");
    f.write("x", "x");
    f.write("y", "x");
    f.write("linked", "linked");
    fs::create_hard_link(f.root / "linked", f.root / "alias");
    fs::create_symlink(f.root / "a", f.root / "symlink");
    for (bool apparent : {false, true}) {
        ScanOptions opts;
        opts.apparent = apparent;
        auto tree = scan(f.root, opts);
        auto result = find_duplicates(tree);
        assert(!result.skipped && result.groups.size() == 2);
        auto& group = result.groups[0];
        assert(group.size == 3 && group.extra_bytes() == 6);
        assert((names(tree, group) == std::set<std::string>{"a", "nested/b", "nested/c"}));
        assert((names(tree, result.groups[1]) == std::set<std::string>{"x", "y"}));
        assert(result.checked == 6);
        DuplicateOptions options;
        options.min_size = 3;
        assert(find_duplicates(tree, options).groups.size() == 1);
        options.min_size = 4;
        assert(find_duplicates(tree, options).bytes_read == 0);
    }
}

void samples_do_not_count_as_matches() {
    Fixture f;
    std::string content(500000, 'A');
    f.write("a", content);
    f.write("b", content);
    content[250000] = '\0';
    f.write("different-middle", content);
    auto tree = scan(f.root);
    DuplicateProgress latest;
    DuplicateOptions options;
    options.progress = [&](const DuplicateProgress& p) {
        assert(p.checked >= latest.checked && p.checked <= p.candidates);
        assert(p.bytes_read >= latest.bytes_read);
        latest = p;
    };
    auto result = find_duplicates(tree, options);
    assert(result.groups.size() == 1 && !result.skipped);
    assert((names(tree, result.groups.front()) == std::set<std::string>{"a", "b"}));
    assert(latest.checked == 3 && latest.candidates == 3 && latest.bytes_read == result.bytes_read);
    // All three passed sampling. Two must also be read for byte verification.
    assert(result.bytes_read >= 5 * content.size());
}

void different_suffix_avoids_full_reads() {
    Fixture f;
    std::string content(500000, 'A');
    f.write("a", content);
    content.back() = 'B';
    f.write("b", content);
    auto result = find_duplicates(scan(f.root));
    assert(result.checked == 2 && result.groups.empty() && !result.skipped);
    assert(result.bytes_read > 0 && result.bytes_read < content.size());
}

// All entries were ordinary files with matching contents at scan time.
// Stale or redirected paths must never be admitted as matching copies.
void rejects_changes_after_scan() {
    Fixture f;
    for (auto name :
         {"a", "b", "deleted", "replaced", "resized", "modified", "redirected", "pipe", "dir/sub/file"})
        f.write(name, "abc");
    auto tree = scan(f.root);
    fs::remove(f.root / "deleted");
    fs::rename(f.root / "replaced", f.root / "old");
    f.write("replaced", "abc");
    f.write("resized", "abcd");
    auto old = fs::last_write_time(f.root / "modified");
    fs::last_write_time(f.root / "modified", old + std::chrono::milliseconds(1));
    fs::rename(f.root / "redirected", f.root / "same-inode");
    fs::create_symlink(f.root / "same-inode", f.root / "redirected");
    fs::remove(f.root / "pipe");
    if (mkfifo((f.root / "pipe").c_str(), 0600)) throw std::runtime_error("mkfifo failed");
    fs::rename(f.root / "dir", f.root / "moved");
    fs::create_directory_symlink(f.root / "moved", f.root / "dir");
    auto result = find_duplicates(tree);
    assert(result.groups.size() == 1 && result.skipped == 7);
    assert((names(tree, result.groups.front()) == std::set<std::string>{"a", "b"}));
    assert(fs::is_fifo(f.root / "pipe") && fs::is_symlink(f.root / "dir"));
}

void cancellation() {
    Fixture f;
    f.write("a", "abc");
    f.write("b", "abc");
    auto tree = scan(f.root);
    DuplicateOptions options;
    std::atomic<bool> stop{false};
    options.cancel = &stop;
    options.progress = [&](const DuplicateProgress&) { stop = true; };
    try {
        find_duplicates(tree, options);
        assert(false);
    } catch (const std::runtime_error& e) {
        assert(stop && std::string(e.what()).find("cancel") != std::string::npos);
    }
}
} // namespace

int main() {
    groups_by_content();
    samples_do_not_count_as_matches();
    different_suffix_avoids_full_reads();
    rejects_changes_after_scan();
    cancellation();
    std::cout << "Duplicate checks passed\n";
}
