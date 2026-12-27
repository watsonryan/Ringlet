#include "cleanup.hpp"
#include "scan.hpp"

#include <algorithm>
#include <cassert>
#include <set>
#include <sstream>
#include <string_view>

using namespace ringlet;

constexpr int64_t day = 86400, now = 1800000000;
constexpr uint64_t MiB = 1024 * 1024;

int main() {
    Tree tree;
    tree.root = "/Users/demo";

    // Append siblings together, then roll up sizes and newest timestamps as the scanner does.
    auto append = [&](Id parent, std::string_view name, uint64_t size = 0,
                      int64_t modified = now - 90 * day) {
        const Id id = tree.nodes.size();
        Node& node = tree.nodes.emplace_back();
        node.parent = parent;
        node.name = tree.names.size();
        tree.names.insert(tree.names.end(), name.begin(), name.end());
        tree.names.push_back(0);
        node.is_dir = size == 0;
        node.files = !node.is_dir;
        node.size = size;
        node.modified = node.is_dir ? 0 : modified;
        if (id) {
            Node& p = tree.nodes[parent];
            if (!p.count) p.first = id;
            assert(p.first + p.count == id);
            ++p.count;
        }
        return id;
    };
    append(0, "demo");
    const auto library = append(0, "Library");
    const auto cache = append(0, ".cache");
    const auto downloads = append(0, "Downloads");
    const auto documents = append(0, "Documents");
    const auto project = append(0, "project");
    const auto keys = append(0, ".ssh");
    const auto app = append(0, "Editor.app");
    const auto trash = append(0, ".Trash");
    const auto other = append(0, "other");
    const auto java = append(0, "java");

    const auto caches = append(library, "Caches");
    const auto support = append(library, "Application Support");
    const auto recent = append(caches, "example.browser");
    const auto stale = append(caches, "example.player");
    append(recent, "first", 16 * MiB, now - 200 * day);
    append(recent, "second", 16 * MiB, now - 2 * day - day / 2);
    append(stale, "data", 32 * MiB, now - 180 * day);
    const auto tool = append(cache, "tool");
    append(tool, "index", 32 * MiB, 0);

    const auto installer = append(downloads, "installer.dmg", 64 * MiB);
    const auto archive = append(downloads, "archive.zip", 16 * MiB);
    const auto compressed = append(downloads, "backup.tar.ZST", 17 * MiB);
    append(downloads, "tiny.zip", MiB / 2);
    const auto personal = append(documents, "holiday.mov", 256 * MiB);
    append(documents, "small.mov", 16 * MiB);
    const auto modules = append(project, "node_modules");
    const auto build = append(project, "build");
    const auto git = append(project, ".git");
    const auto runs = append(project, "runs");
    const auto output = append(project, "results");
    const auto source = append(project, "src");
    const auto yarn = append(project, ".yarn");
    const auto yarn_cache = append(yarn, "cache");
    append(yarn_cache, "deps.zip", 4 * MiB);
    const auto python_cache = append(source, "__pycache__");
    append(python_cache, "module.pyc", 5 * MiB);
    append(runs, "log.jsonl", 500 * MiB);
    append(output, "analysis.bin", 300 * MiB);
    append(java, "pom.xml", 42);
    const auto target = append(java, "target");
    append(target, "release.jar", 10 * MiB);
    const auto configs = append(other, "build");
    const auto not_maven = append(other, "target");
    append(not_maven, "unrelated", 10 * MiB);
    const auto config = append(configs, "release");
    const auto debug = append(configs, "debug");
    append(config, "CMakeCache.txt", 64 * MiB);
    append(debug, "CMakeCache.txt", 32 * MiB);
    const auto nested = append(modules, "node_modules");
    append(nested, "large.bin", 512 * MiB);
    append(build, "CMakeCache.txt", 16 * MiB);
    append(build, "output.bin", 512 * MiB);

    // Normally eligible large files must stay hidden in sensitive or managed locations.
    const auto database = append(support, "Editor");
    append(database, "profiles.sqlite", 512 * MiB);
    for (auto dir : {git, keys, app, trash}) append(dir, "large.bin", 512 * MiB);

    for (Id id = tree.nodes.size() - 1; id > 0; --id) {
        const auto& node = tree.nodes[id];
        auto& p = tree.nodes[node.parent];
        p.size += node.size;
        p.files += node.files;
        p.dirs += node.dirs + node.is_dir;
        p.modified = std::max(p.modified, node.modified);
    }
    const auto results = suggestions(tree, now);
    auto find = [&](Id id) {
        return std::find_if(results.begin(), results.end(), [id](const auto& s) { return s.id == id; });
    };
    assert(find(compressed) != results.end() && find(compressed)->kind == "Archive");
    assert(find(target) != results.end() && find(target)->kind == "Build output");
    assert(find(not_maven) == results.end());
    assert(find(yarn_cache) != results.end() && find(yarn_cache)->kind == "Cache");
    assert(find(output) != results.end() && find(output)->inspect_only);
    std::set<Id> expected{recent,     stale,   tool,   installer,  archive,
                          personal,   modules, build,  runs,       configs,
                          compressed, target,  output, yarn_cache, python_cache};
    for (const auto& suggestion : results) {
        assert(expected.erase(suggestion.id) == 1); // exact matches, no duplicate or nested entries
        assert(!suggestion.kind.empty() && !suggestion.reason.empty());
    }
    assert(expected.empty());
    assert(find(recent)->days == 2);
    assert(find(stale)->days == 180);
    assert(find(tool)->days == -1);
    assert(find(stale)->priority > find(recent)->priority);
    assert(find(stale) < find(recent));
    assert(find(runs)->inspect_only && find(configs)->inspect_only);
    assert(!find(build)->inspect_only);

    // The flat list keeps its single build set. A drilldown lists each configuration once.
    const auto split = suggestions(tree, now, true);
    std::set<Id> ids;
    for (const auto& row : split) assert(ids.insert(row.id).second);
    assert(!ids.contains(configs) && ids.contains(config) && ids.contains(debug));
    assert(ids.size() == results.size() + 1);
    const auto categories = group_suggestions(tree, split);
    assert(categories.size() == 5 && categories.front().name == "Dev files");
    assert(categories.front().bytes == 1146 * MiB);
    assert((categories.front().ids == std::vector<Id>{build, modules, config, debug, target}));
    const auto projects = group_suggestions(tree, split, true);
    assert(projects.size() == 7 && projects.front().name == "/Users/demo/project");
    assert(projects.front().bytes == 1849 * MiB);
    assert(projects.front().ids.size() == 6);
    for (auto& group : projects)
        for (auto id : group.ids) assert(ids.erase(id) == 1);
    assert(ids.empty());
    for (const auto& row : split)
        if (row.id == config || row.id == debug)
            assert(ringlet::project(tree, row) == "/Users/demo/other");

    // Review totals cover only the listed rows; the match count is before the global limit.
    std::ostringstream json, one, old, plain;
    grouped_cleanup_report(tree, true, 0, 0, true, json);
    assert(json.str().find("\"count\":16,\"review_bytes\":2520776704") != std::string::npos);
    assert(json.str().find("\"name\":\"Dev files\",\"bytes\":1201668096") != std::string::npos);
    assert(json.str().find("\"projects\":[{\"name\":\"/Users/demo/project\"") != std::string::npos);
    assert(json.str().find("\"path\":\"/Users/demo/other/build/debug\"") != std::string::npos);
    grouped_cleanup_report(tree, false, 1, 0, true, one);
    assert(one.str().find("\"count\":16,\"review_bytes\":553648128") != std::string::npos);
    assert(one.str().find("\"name\":\"Downloads\"") == std::string::npos);
    grouped_cleanup_report(tree, false, 0, 100000, true, old);
    assert(old.str().find("\"count\":0,\"review_bytes\":0,\"categories\":[]") != std::string::npos);
    grouped_cleanup_report(tree, false, 0, 0, false, plain);
    assert(plain.str().find("Dev files") != std::string::npos);
    assert(plain.str().find("/Users/demo/other") != std::string::npos);
    assert(plain.str().find("build/debug") != std::string::npos);

    // Direct scans inside managed locations must honor the same exclusions.
    for (auto path : {"/usr/demo", "/System/demo", "/Library/demo", "/Users/demo/.ssh/demo",
                      "/home/demo/.local/share/Trash/files/demo", "/Users/demo/.Trash/demo"}) {
        tree.root = path;
        assert(suggestions(tree, now).empty());
    }
    tree.root = "/home/demo";
    assert(suggestions(tree, now).size() == results.size());
}
