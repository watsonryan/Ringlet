#include "snapshot.hpp"
#include "review.hpp"
#include <cassert>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ringlet;

namespace {
struct Fixture {
    fs::path root;
    Fixture() {
        auto path = (fs::temp_directory_path() / "ringlet-history-XXXXXX").string();
        if (!mkdtemp(path.data())) throw std::runtime_error("mkdtemp failed");
        root = fs::canonical(path);
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

std::string save(const Tree& tree, const ScanOptions& options) {
    std::ostringstream out;
    write_snapshot(tree, options, out);
    return out.str();
}

Tree load(const std::string& bytes, const std::string& root, const ScanOptions& options) {
    std::istringstream in(bytes);
    return read_snapshot(in, root, options);
}

template <class F> void rejected(F f) {
    try {
        f();
        assert(false);
    } catch (const std::runtime_error& e) {
        assert(*e.what());
    }
}

void compare_after_changes() {
    Fixture f;
    auto folder = f.root / "child";
    auto file = folder / "one\n' café.txt";
    fs::create_directories(folder / "empty");
    std::ofstream(file) << "hello";
    std::ofstream(folder / "gone") << "abc";
    std::ofstream(f.root / "ignore.tmp") << "ignored";
    fs::create_symlink(file, f.root / "link");
    ScanOptions options;
    options.apparent = true;
    options.exclude = {"*.tmp"};
    auto start = std::time(nullptr);
    auto tree = scan(f.root, options);
    assert(tree.scanned_at >= start && tree.scanned_at <= std::time(nullptr));
    auto history = save(tree, options);
    assert(history.find("hello") == std::string::npos);
    fs::remove(folder / "gone");
    std::ofstream(file, std::ios::app) << " world";
    std::ofstream(folder / "added") << "x";
    auto old = load(history, f.root, options);
    assert(old.scanned_at == tree.scanned_at && old.entries_seen == 6);
    assert(old.excluded == 1 && old.links == 1 && old.nodes[0].incomplete);
    assert(old.nodes[0].size == 8 && old.nodes[0].files == 2 && old.nodes[0].dirs == 2);
    assert(old.nodes.size() == 5 && old.nodes[1].count == 3);
    for (Id i = 0; i < old.nodes.size(); ++i) assert(old.path(i) == tree.path(i));
    options.previous = &old;
    auto current = scan(f.root, options);
    auto dirs = changes(old, current, 0, 0);
    assert(dirs.size() == 1 && !dirs[0].decrease && dirs[0].magnitude == 4);
    auto diff = changes(old, current, dirs[0].before, dirs[0].after);
    assert(diff.size() == 4);
    assert(diff[0].magnitude == 6 && !diff[0].decrease && old.path(diff[0].before) == file);
    assert(diff[1].magnitude == 3 && diff[1].after == missing && diff[1].decrease);
    assert(diff[2].magnitude == 1 && diff[2].before == missing);
    assert(diff[3].magnitude == 0 && old.name(diff[3].before) == "empty");
}

void require_compatible_settings() {
    Fixture f;
    fs::create_directories(f.root / "unrelated");
    ScanOptions o;
    o.quick = true;
    o.cross_mounts = true;
    o.exclude = {"foo", "*.tmp"};
    auto history = save(scan(f.root, o), o);
    auto old = load(history, f.root, o);
    assert(old.pruned == 1 && old.quick && old.nodes.size() == 1);
    rejected([&] { load(history, f.root / "other", o); });
    for (auto flag : {&ScanOptions::apparent, &ScanOptions::cross_mounts, &ScanOptions::quick}) {
        auto changed = o;
        changed.*flag = !(o.*flag);
        rejected([&] { load(history, f.root, changed); });
    }
    o.jobs = 2;
    o.exclude = {"*.tmp", "foo", "foo"};
    assert(load(history, f.root, o).nodes.size() == 1);
    o.exclude = {"bar", "*.tmp"};
    rejected([&] { load(history, f.root, o); });
    o.exclude.clear();
    rejected([&] { load(history, f.root, o); });
}

void malformed_streams() {
    Fixture f;
    std::ofstream(f.root / "item") << "payload";
    auto tree = scan(f.root);
    auto data = save(tree, {});
    for (size_t i = 0; i < data.size(); ++i) {
        rejected([&] { load(data.substr(0, i), f.root, {}); });
        auto corrupted = data;
        corrupted[i] ^= 1;
        rejected([&] { load(corrupted, f.root, {}); });
    }
    rejected([&] { load(data + "junk", f.root, {}); });
    rejected([&] { load(data.substr(0, 9) + std::string(20, '\xff'), f.root, {}); });
    std::ostringstream failed;
    failed.setstate(std::ios::badbit);
    rejected([&] { write_snapshot(tree, {}, failed); });
    tree.names[tree.nodes[1].name] = '/';
    rejected([&] { load(save(tree, {}), f.root, {}); });

    // Corrupt records before serialization so their checksum is still valid.
    std::ofstream(f.root / "second") << "abc";
    ScanOptions apparent;
    apparent.apparent = true;
    auto wrong = scan(f.root, apparent);
    ++wrong.nodes[0].size;
    rejected([&] { load(save(wrong, apparent), f.root, apparent); });
    --wrong.nodes[0].size;
    wrong.nodes[2].name = wrong.nodes[1].name;
    rejected([&] { load(save(wrong, apparent), f.root, apparent); });

    fs::create_directories(f.root / "directory");
    std::ofstream(f.root / "directory" / "leaf") << "leaf";
    auto bad_parent = scan(f.root);
    auto parent = bad_parent.nodes.back().parent;
    bad_parent.nodes[parent].is_dir = false;
    rejected([&] { load(save(bad_parent, {}), f.root, {}); });
}

void raw_names_and_large_sizes() {
    // Hand-built fixture includes a byte sequence APFS cannot create.
    Tree t;
    t.root = "/";
    t.entries_seen = 1400;
    t.names = {'/', 0};
    auto& root = t.nodes.emplace_back();
    root.is_dir = root.incomplete = true;
    root.size = UINT64_MAX;
    root.count = 1400;
    root.first = 1;
    t.skipped = 7;
    t.duplicates = 11;
    t.mounts = 3;
    t.special = 5;
    const std::string prefix = std::string(210, 'z') + "\xff\r";
    for (unsigned i = 0; i < root.count; ++i) {
        auto name = prefix + std::to_string(i);
        if (t.names.size() + name.size() + 1 > Tree::page_size) {
            t.full_pages.push_back(std::move(t.names));
            t.names.clear();
        }
        auto& n = t.nodes.emplace_back();
        n.name = t.full_pages.size() * Tree::page_size + t.names.size();
        t.names.insert(t.names.end(), name.begin(), name.end());
        t.names.push_back(0);
        n.size = i ? 0 : UINT64_MAX;
    }
    auto old = load(save(t, {}), "/", {});
    assert(old.nodes[0].files == 1400 && old.nodes[1].size == UINT64_MAX);
    assert(old.skipped == 7 && old.mounts == 3 && old.special == 5 && old.duplicates == 11);
    for (unsigned i = 0; i < 1400; ++i) assert(old.path(i + 1) == "/" + prefix + std::to_string(i));
}
} // namespace

int main() {
    compare_after_changes();
    require_compatible_settings();
    malformed_streams();
    raw_names_and_large_sizes();
}
