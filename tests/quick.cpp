#include "quick.hpp"
#include "cleanup.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ringlet;

static void paths() {
    constexpr auto home = "/Users/demo";
    assert(!::setenv("HOME", home, 1));
    assert(quick_include("/", "/", "Users", true));
    assert(quick_include("/", "/Users", "demo", true));
    assert(!quick_include("/", "/Users", "someone", true));
    assert(!quick_include("/", "/", "Library", true));
    assert(!quick_include("/", "/", "dev", true));
    assert(quick_include(home, home, "src", true));
    assert(quick_include(home, home, "Downloads", true));
    assert(!quick_include(home, home, "Downloads", false));
    assert(quick_whole(home, "/Users/demo/Downloads/disk images/subdir"));
    assert(quick_whole("/Users/demo/Library/Caches", "/Users/demo/Library/Caches"));
    assert(!quick_whole(home, "/Users/demo/Downloads-old"));
    assert(!quick_whole(home, "/Users/demo/Library"));
    assert(!quick_include(home, home, "Pictures", true));
    assert(!quick_include(home, home, ".ssh", true));
    assert(!quick_include(home, "/Users/demo/code/.git", "build", true));
    assert(!quick_whole("/Users/demo/.git/build", "/Users/demo/.git/build"));
    assert(!quick_include(home, "/Users/demo/Library", "Application Support", true));
    assert(!quick_include(home, "/Users/demo/Documents", "Letters", true));
    assert(!quick_include(home, "/Users/demo/Documents/code/project/src", "private", true));
    assert(quick_include(home, "/Users/demo/Documents/code/project", "CMakeLists.txt", false));
    assert(scan_priority("Downloads") > scan_priority("Pictures"));
    assert(scan_priority("build") > scan_priority("source"));
}

static void discovery() {
    auto path = (fs::temp_directory_path() / "ringlet-quick-XXXXXX").string();
    if (!mkdtemp(path.data())) throw std::runtime_error("mkdtemp failed");
    const auto root = fs::canonical(path);
    auto file = [&](const fs::path& relative, uint64_t bytes) {
        const auto p = root / relative;
        fs::create_directories(p.parent_path());
        std::ofstream(p).seekp(bytes - 1).put('x');
    };
    constexpr uint64_t MiB = 1024 * 1024;
    file("Downloads/deep/folder/installer.dmg", 2 * MiB);
    file("Library/Caches/browser/pages/cache", 3 * MiB);
    file("Library/Developer/Xcode/DerivedData/tool/objects", 4 * MiB);
    file(".cache/cli/data", 5 * MiB);
    file(".cargo/registry/cache/crate", 6 * MiB);
    file("Documents/code/repo/.git/objects/large", 100 * MiB);
    file("Documents/code/repo/build/debug/CMakeCache.txt", 7 * MiB);
    file("Documents/code/repo/packages/widget/package.json", 3);
    file("Documents/code/repo/packages/widget/node_modules/dep/data", 8 * MiB);
    file("Documents/code/repo/results/run", 300 * MiB);
    file("rust/Cargo.toml", 4);
    file("rust/target/release/bin", 9 * MiB);
    file("rust/source/lib.rs", 30 * MiB);
    file("unrelated/runs/clip", 290 * MiB);
    file("Library/Application Support/app/data", 110 * MiB);
    file("Pictures/build/photo", 310 * MiB);
    file(".aws/build/secret", 310 * MiB);
    file("Documents/code/repo/code/code/code/build/too-deep", 12 * MiB);
    file("Documents/letters/private.txt", 110 * MiB);
    file("secret", 256 * MiB);

    ScanOptions options;
    options.apparent = true;
    options.quick = true;
    for (unsigned jobs : {1, 4}) {
        options.jobs = jobs;
        auto t = scan(root, options);
        assert(t.quick && t.pruned > 0 && !t.skipped && !t.excluded);
        assert(!t.nodes.front().incomplete && t.nodes.front().size == 344 * MiB + 7);
        std::set<std::string> targets;
        for (const auto& row : suggestions(t, 1800000000)) {
            assert(!t.nodes[row.id].incomplete);
            targets.emplace(t.name(row.id));
        }
        assert((targets == std::set<std::string>{"installer.dmg", "browser", "tool", "cli", "cache",
                                                 "build", "node_modules", "results", "target"}));
    }
    const auto direct = scan(root / "Downloads", options);
    assert(!direct.pruned && direct.nodes[0].size == 2 * MiB);
    file("Downloads/repo/.git/private", 4 * MiB);
    file("Downloads/backup/.ssh/private", 4 * MiB);
    const auto protected_paths = scan(root / "Downloads", options);
    assert(protected_paths.pruned == 2 && protected_paths.nodes[0].size == 2 * MiB);
    fs::create_directory_symlink(root / "Pictures", root / "Downloads/link");
    const auto linked = scan(root / "Downloads", options);
    assert(linked.links == 1 && linked.nodes[0].size == 2 * MiB);
    options.exclude = {"*.dmg"};
    const auto filtered = scan(root / "Downloads", options);
    assert(filtered.excluded == 1 && filtered.nodes[0].size == 0);
    fs::remove_all(root);
}

int main() {
    paths();
    discovery();
}
