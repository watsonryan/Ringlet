#include "scan.hpp"
#include "estimate.hpp"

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
        auto path = (fs::temp_directory_path() / "ringlet-scan-XXXXXX").string();
        if (!mkdtemp(path.data())) throw std::runtime_error("mkdtemp failed");
        root = fs::canonical(path);
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

uint64_t allocation(const fs::path& path) {
    struct stat s{};
    if (lstat(path.c_str(), &s) != 0) throw std::runtime_error("lstat failed");
    return uint64_t(s.st_blocks) * 512;
}

using Identities = std::set<std::pair<uint64_t, uint64_t>>;
Identities check_tree(const Tree& t, bool apparent = true) {
    Identities identities;
    std::set<std::string> paths;
    assert(t.path(0) == t.root);
    assert(t.nodes.size() == 1 + t.nodes[0].files + t.nodes[0].dirs);
    for (Id id = 0; id < t.nodes.size(); ++id) {
        const Node& n = t.nodes[id];
        auto path = t.path(id);
        assert(paths.insert(path).second);
        assert(identities.emplace(n.dev, n.ino).second);
        struct stat s{};
        assert(lstat(path.c_str(), &s) == 0);
        assert(n.dev == s.st_dev && n.ino == s.st_ino);
        assert(n.is_dir == bool(S_ISDIR(s.st_mode)));
        if (id) {
            assert(n.parent < id);
            const Node& parent = t.nodes.at(n.parent);
            assert(parent.first <= id && parent.first + parent.count > id);
        }
        uint64_t size = apparent ? (n.is_dir ? 0 : s.st_size) : uint64_t(s.st_blocks) * 512;
        int64_t modified = s.st_mtime;
        uint32_t dirs = 0, files = !n.is_dir;
        assert(n.first + n.count <= t.nodes.size());
        for (Id i = n.first; i < n.first + n.count; ++i) {
            const auto& child = t.nodes[i];
            assert(child.parent == id);
            size += child.size;
            modified = std::max(modified, child.modified);
            dirs += child.dirs + child.is_dir;
            files += child.files;
            if (child.incomplete) assert(n.incomplete);
        }
        assert(n.size == size && n.files == files && n.dirs == dirs);
        assert(n.modified == modified);
    }
    return identities;
}

void totals() {
    Fixture f;
    const auto root = f.root;
    const auto folder = root / "café";
    const auto data = folder / "file";
    const auto hidden = root / ".hidden";
    const auto sparse = root / "sparse";
    fs::create_directories(folder / "empty");
    std::ofstream(data) << "12345";
    std::ofstream(hidden) << "ab";
    std::ofstream(sparse).seekp(16 * 1024 * 1024).put('.');
    auto allocated = scan(root);
    check_tree(allocated, false);
    assert(!allocated.nodes[0].incomplete);
    assert(allocated.nodes[0].size == allocation(root) + allocation(folder) +
                                          allocation(folder / "empty") + allocation(data) +
                                          allocation(hidden) + allocation(sparse));

    ScanOptions options;
    options.apparent = true;
    ScanProgress last;
    options.progress = [&](const ScanProgress& update) {
        assert(update.items >= last.items && update.bytes >= last.bytes);
        last = update;
    };
    auto apparent = scan(root, options);
    check_tree(apparent);
    auto& n = apparent.nodes[0];
    assert(n.size == 7 + fs::file_size(sparse));
    assert(n.files == 3 && n.dirs == 2 && n.count == 3);
    assert(last.items == 5 && last.bytes == n.size && last.path == root);
    assert(last.largest.size() == 3);
    assert(!last.largest[0].is_dir && last.largest[0].name == "sparse");
    assert(last.largest[1].is_dir && last.largest[1].bytes == 5);
    assert(last.largest[2].name == ".hidden" && last.largest[2].bytes == 2);
    for (Id i = n.first; i < n.first + n.count; ++i) {
        auto& child = apparent.nodes[i];
        if (child.is_dir) assert(child.size == 5 && child.files == 1 && child.dirs == 1);
    }
}

void browse_progress() {
    Fixture f;
    auto outer = f.root / "outer";
    auto inner = outer / "inner";
    fs::create_directories(inner);
    std::ofstream(outer / "sibling") << "abc";
    for (unsigned n = 1; n <= 8; ++n) std::ofstream(inner / std::to_string(n)) << std::string(n, 'x');
    ScanOptions options;
    options.jobs = 1;
    options.apparent = true;
    std::atomic<Id> focus{1}; // The only root entry is outer.
    options.preview_dir = &focus;
    ScanProgress last;
    bool drilled = false;
    options.progress = [&](ScanProgress p) {
        if (p.folder == 1 && !p.largest.empty() && !drilled) {
            // Before inner is scanned its total is still zero. It must
            // already be navigable, even in apparent-size mode.
            assert(p.items == 3 && p.largest.size() == 2);
            auto& row = p.largest[1];
            assert(row.name == "inner" && row.is_dir && row.bytes == 0);
            focus = row.id;
            drilled = true;
        }
        last = std::move(p);
    };
    auto tree = scan(f.root, options);
    check_tree(tree);
    assert(drilled && last.folder == focus && tree.path(last.folder) == inner);
    assert(last.items == 11 && last.bytes == 39 && last.largest.size() == 5);
    for (unsigned i = 0; i < 5; ++i) {
        const auto& row = last.largest[i];
        assert(row.bytes == 8 - i && row.name == std::to_string(8 - i));
        assert(tree.path(row.id) == inner / row.name);
    }
    focus = UINT32_MAX; // Unknown requests must fall back to the root preview.
    scan(f.root, options);
    assert(last.folder == 0 && last.largest.size() == 1 && last.largest[0].bytes == 39);
}

void omissions() {
    Fixture f;
    const auto folder = f.root / "nested";
    fs::create_directories(folder / ".git");
    std::ofstream(folder / ".git" / "ignored") << "ignored";
    std::ofstream(folder / "file.tmp") << "ignored";
    std::ofstream(folder / "keep.TMP") << "ok";
    fs::create_hard_link(folder / "keep.TMP", folder / "hard");
    fs::create_directory_symlink(f.root, folder / "cycle");
    fs::create_symlink(folder / "missing", folder / "dangling");
    fs::create_symlink(folder / "keep.TMP", folder / "link");
    int status = mkfifo((folder / "pipe").c_str(), 0600);
    assert(status == 0);
    ScanOptions options;
    options.apparent = true;
    options.exclude = {"*.tmp", ".git"};
    auto t = scan(f.root, options);
    check_tree(t);
    assert(t.nodes[0].size == 2 && t.nodes[0].files == 1);
    assert(t.nodes[0].incomplete && t.nodes[1].incomplete);
    assert(t.excluded == 2 && t.links == 3 && t.duplicates == 1 && t.special == 1);
    assert(t.skipped == 0 && t.errors.empty());
}

void errors_and_cancellation() {
    Fixture f;
    std::ofstream(f.root / "file") << "abc";
    fs::create_directory_symlink(f.root, f.root / "symlink");
    for (auto name : {"file", "missing", "symlink"}) {
        try {
            scan(f.root / name);
            assert(false);
        } catch (const std::runtime_error&) {
        }
    }
    std::atomic<bool> stop{false};
    ScanOptions options;
    options.cancel = &stop;
    options.progress = [&](const ScanProgress&) { stop = true; };
    try {
        scan(f.root, options);
        assert(false);
    } catch (const std::runtime_error& e) {
        assert(stop && std::string(e.what()).find("cancel") != std::string::npos);
    }
    if (geteuid() == 0) return;
    for (int i = 0; i < 20; ++i) {
        auto dir = f.root / ("blocked-" + std::to_string(i));
        fs::create_directory(dir);
        fs::permissions(dir, fs::perms::none);
    }
    auto t = scan(f.root);
    for (int i = 0; i < 20; ++i)
        fs::permissions(f.root / ("blocked-" + std::to_string(i)), fs::perms::owner_all);
    assert(t.skipped == 20 && t.nodes[0].incomplete);
    assert(!t.errors.empty() && t.errors.size() < t.skipped);
    assert(t.nodes[0].files == 1);
}

void multiple_batches_and_deep_paths() {
    Fixture f;
    auto path = f.root;
    for (int i = 0; i < 120; ++i) {
        path /= "x";
        fs::create_directory(path);
    }
    // A single large sibling group must straddle multiple name pages.
    const std::string prefix(224, 'n');
    for (int i = 0; i < 1200; ++i) std::ofstream(path / (prefix + std::to_string(i))) << 'x';
    ScanOptions options;
    options.apparent = true;
    auto t = scan(f.root, options);
    assert(!t.nodes[0].incomplete);
    assert(!t.full_pages.empty());
    assert(t.nodes[0].size == 1200 && t.nodes[0].dirs == 120 && t.nodes[0].files == 1200);
    check_tree(t);
}

void parallel_parity() {
    Fixture f;
    constexpr unsigned branches = 48;
    auto shared = f.root / "branch-0" / "nested" / "shared";
    for (unsigned i = 0; i < branches; ++i) {
        auto dir = f.root / ("branch-" + std::to_string(i)) / "nested";
        fs::create_directories(dir / "skip");
        std::ofstream(dir / "skip" / "ignored") << "ignored";
        std::ofstream(dir / "ignored.tmp") << "ignored";
        std::ofstream(dir / "payload") << std::string(i + 1, 'x');
        fs::create_directory_symlink(f.root, dir / "cycle");
        if (i == 0)
            std::ofstream(shared) << "abc";
        else
            fs::create_hard_link(shared, dir / "alias");
    }

    ScanOptions options;
    options.exclude = {"skip", "*.tmp"};
    for (bool apparent : {false, true}) {
        options.apparent = apparent;
        options.jobs = 1;
        auto serial = scan(f.root, options);
        auto expected = check_tree(serial, apparent);
        if (apparent) assert(serial.nodes[0].size == branches * (branches + 1) / 2 + 3);
        for (unsigned jobs : {2, 8, 0}) {
            ScanProgress latest;
            options.progress = [&](const ScanProgress& p) {
                assert(p.bytes >= latest.bytes);
                assert(p.percent_done >= latest.percent_done && p.percent_done <= 100);
                assert(latest.percent_done < 100);
                if (p.percent_done == 100) assert(p.bytes == serial.nodes.front().size);
                uint64_t total = 0, previous = UINT64_MAX;
                std::set<std::string> seen;
                for (const auto& row : p.largest) {
                    assert(seen.insert(row.name).second);
                    assert(row.bytes && previous >= row.bytes);
                    previous = row.bytes;
                    total += row.bytes;
                }
                assert(total <= p.bytes);
                latest = p;
            };
            options.jobs = jobs;
            auto t = scan(f.root, options);
            options.progress = {};
            // The first hard link encountered can live in any branch.
            assert(check_tree(t, apparent) == expected);
            const auto& root = t.nodes.front();
            assert(root.size == serial.nodes[0].size && root.incomplete);
            assert(root.files == branches + 1 && root.dirs == branches * 2);
            assert(t.excluded == branches * 2 && t.links == branches);
            assert(t.duplicates == branches - 1 && t.skipped == 0 && t.errors.empty());
            assert(latest.percent_done == 100);
            assert(latest.bytes == root.size && latest.largest.size() == 5);
            std::vector<uint64_t> sizes;
            for (Id i = root.first; i < root.first + root.count; ++i) sizes.push_back(t.nodes[i].size);
            std::sort(sizes.rbegin(), sizes.rend());
            for (size_t i = 0; i < latest.largest.size(); ++i) {
                const auto& row = latest.largest[i];
                assert(row.bytes == sizes[i] && row.is_dir);
                auto id = root.first;
                while (id < root.first + root.count && t.name(id) != row.name) ++id;
                assert(id < root.first + root.count && t.nodes[id].size == row.bytes);
            }
        }
    }

    options.jobs = 4;
    struct CallbackError {};
    options.progress = [](const ScanProgress& p) {
        if (p.items) throw CallbackError{};
    };
    try {
        scan(f.root, options);
        assert(false);
    } catch (const CallbackError&) {
    }
    std::atomic<bool> stop{false};
    options.cancel = &stop;
    options.progress = [&](const ScanProgress& p) {
        if (p.items) stop = true;
    };
    try {
        scan(f.root, options);
        assert(false);
    } catch (const std::runtime_error& e) {
        assert(stop && std::string(e.what()).find("cancel") != std::string::npos);
    }
}

void uneven_progress() {
    ScanEstimate estimate;
    // Finishing 50 tiny directories says little about a single huge sibling.
    double previous = estimate.update(0.01, 51, 51, 1);
    assert(previous >= 0 && previous < 3);
    for (int i = 1; i <= 150; ++i) {
        double now = estimate.update(i * .1, 51 + i * 20000, 51, 1);
        assert(now > previous && now - previous < 10 && now < 99);
        assert(estimate.update(i * .1 + .01, 51 + i * 20000, 51, 1) == now);
        previous = now;
    }
    assert(previous > 50);
    // The queue can grow sharply long after traversal starts, or drain
    // almost completely while new descendants are still being discovered.
    ScanEstimate uneven;
    previous = 0;
    for (int i = 1; i <= 150; ++i) {
        auto pending = i % 12 == 0 ? 8000 : i % 4 == 1 ? 2 : 750;
        double next = uneven.update(i * .1, i * 12000, i * 1000, pending);
        assert(next > previous && next - previous < 11 && next < 98);
        previous = next;
    }
    // A batch of siblings finishing one after another can drain the queue
    // several times before the real end of the scan.
    ScanEstimate branches;
    previous = 0;
    for (int i = 1; i < 180; ++i) {
        auto pending = 1200 - 100 * (i % 12);
        auto now = branches.update(i * .1, i * 15000, i * 2000, pending);
        assert(now > previous && now - previous < 10 && now < 99.9);
        if (i <= 20) assert(now < 50);
        previous = now;
    }
    // No files at all. Opening empty directories still advances the estimate.
    ScanEstimate empty;
    previous = empty.update(.1, 0, 100, 1400);
    assert(empty.update(.2, 0, 500, 1000) > previous);
    // A matching previous scan provides a work count. A much larger tree
    // must keep advancing even when the count is exceeded.
    ScanEstimate repeat;
    repeat.previous_work = 108000;
    auto halfway = repeat.update(.5, 50000, 500, 500);
    assert(halfway > 49 && halfway < 51);
    auto over = repeat.update(1., 120000, 1000, 50);
    assert(over > halfway && over < 99);
    assert(repeat.update(1.1, 140000, 1000, 1) > over);
}

void scheduling_and_live_totals() {
    Fixture f;
    for (auto name : {"Downloads", "history", "selected"}) {
        fs::create_directories(f.root / name / "nested");
        std::ofstream(f.root / name / "nested" / "file")
            << std::string(std::string_view(name) == "history" ? 200 : 10, 'x');
    }
    ScanOptions options;
    options.apparent = true;
    options.jobs = 1;
    std::atomic<Id> preview{0}, priority{0};
    options.preview_dir = &preview;
    options.priority_dir = &priority;
    auto first_branch = [](const Tree& t) {
        // IDs are assigned at commit, so one worker exposes the visit order.
        return t.name(t.nodes[4].parent);
    };
    bool percent_seen = false;
    bool choose = false, named_before_descent = false, bytes_before_finish = false;
    ScanProgress last;
    options.progress = [&](ScanProgress p) {
        assert(p.workers == 1);
        if (!p.items) {
            assert(!p.percent_done);
            last = {};
        }
        assert(p.percent_done >= last.percent_done && p.percent_done <= 100);
        if (p.items < 9) assert(p.percent_done < 100);
        if (p.percent_done > 0 && p.percent_done < 100) percent_seen = true;
        if (p.folder_bytes && p.items < 9) bytes_before_finish = true;
        if (p.items == 3 && !p.largest.empty()) {
            named_before_descent = true;
            for (const auto& child : p.largest)
                if (choose && child.name == "selected") priority = child.id;
        }
        last = std::move(p);
    };
    auto initial = scan(f.root, options);
    assert(percent_seen && last.percent_done == 100);
    assert(named_before_descent && bytes_before_finish && first_branch(initial) == "Downloads");
    assert(last.recursive && last.folder_bytes == 220 && last.largest.size() == 3);
    for (const auto& row : last.largest) {
        assert(row.children.size() == 1 && row.children.front().name == "nested");
        assert(row.children.front().bytes == row.bytes);
    }
    options.previous = &initial;
    percent_seen = false;
    auto second = scan(f.root, options);
    assert(percent_seen && last.percent_done == 100);
    assert(first_branch(second) == "history");
    choose = true;
    auto third = scan(f.root, options);
    assert(first_branch(third) == "selected");
    assert(check_tree(initial) == check_tree(second) && check_tree(second) == check_tree(third));
}

void select_open_branch() {
    Fixture f;
    for (auto folder : {"Downloads", "other"}) {
        for (auto child : {"one", "two", "three"}) {
            auto path = f.root / folder / child / "deep";
            fs::create_directories(path);
            std::ofstream(path / "file") << "abc";
        }
    }
    ScanOptions options;
    options.jobs = 1;
    options.apparent = true;
    std::atomic<Id> focus{0}, priority{0};
    options.preview_dir = &focus;
    options.priority_dir = &priority;
    options.progress = [&](const ScanProgress& snapshot) {
        if (!focus) {
            for (auto& item : snapshot.largest)
                if (item.name == "Downloads") focus = item.id;
        } else if (snapshot.folder == focus && !snapshot.largest.empty()) {
            // The directory is already open when the user picks it.
            priority = snapshot.folder;
        }
    };
    auto t = scan(f.root, options);
    assert(priority && t.name(priority) == "Downloads");
    auto other = priority == 1 ? 2u : 1u;
    auto first_unrelated = t.nodes[other].first;
    for (Id i = 3; i < first_unrelated; ++i) assert(t.path(i).starts_with(t.path(priority) + "/"));
    assert(first_unrelated == 12);
    check_tree(t);
}

void flat_root_preview() {
    Fixture f;
    for (int i = 0; i < 300; ++i) std::ofstream(f.root / std::to_string(i)) << "x";
    ScanOptions options;
    options.apparent = true;
    bool partial = false;
    options.progress = [&](ScanProgress p) {
        assert(p.workers >= 1 && p.workers <= 32);
        if (p.items >= 300 || p.largest.empty()) return;
        partial = true;
        assert(p.folder_bytes > 0 && p.bytes == p.folder_bytes);
        for (const auto& item : p.largest) assert(item.id == UINT32_MAX);
    };
    auto t = scan(f.root, options);
    assert(partial && t.nodes[0].size == 300);
}

void targeted_scan_reports_omissions_separately() {
    Fixture f;
    fs::create_directories(f.root / "Downloads" / ".git");
    std::ofstream(f.root / "Downloads" / ".git" / "objects") << "ignored";
    std::ofstream(f.root / "Downloads" / "payload") << "abc";
    std::ofstream(f.root / "unrelated") << "ignored";
    ScanOptions options;
    options.apparent = true;
    options.quick = true;
    options.progress = [](const ScanProgress&) {};
    auto t = scan(f.root, options);
    assert(t.quick && t.pruned == 2 && t.skipped == 0 && !t.nodes[0].incomplete);
    assert(t.nodes[0].size == 3 && t.nodes[0].dirs == 2 && t.nodes[0].files == 1);
    check_tree(t);
}
} // namespace

int main() {
    totals();
    browse_progress();
    omissions();
    errors_and_cancellation();
    multiple_batches_and_deep_paths();
    parallel_parity();
    uneven_progress();
    scheduling_and_live_totals();
    select_open_branch();
    flat_root_preview();
    targeted_scan_reports_omissions_separately();
    std::cout << "Scanner checks passed\n";
}
