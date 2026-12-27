#include "cleanup.hpp"
#include "report.hpp"
#include "review.hpp"
#include "text.hpp"
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <ostream>
#include <unordered_map>

namespace ringlet {
using namespace std;

namespace {
constexpr uint64_t MiB = 1024 * 1024;
struct Rule {
    string_view kind, reason;
    double weight;
    bool inspect_only = false;
};
constexpr Rule results{
    "Project data", "Inspect individual runs. Preserve unique results, inputs and baselines.", 1, true};
constexpr Rule builds{"Build sets",
                      "Inspect each configuration. Keep active builds and any unique exports.", 3, true};
constexpr Rule cache{"Cache", "App cache. Close the app and check for offline content before clearing.",
                     4};
constexpr Rule build{"Build output",
                     "Generated build files. Confirm you can rebuild and keep any unique exports.", 4};
constexpr Rule deps{"Dependencies",
                    "Installed packages. Check the lockfile and any local edits before reinstalling.",
                    3};
constexpr Rule env{"Environment",
                   "Python environment. Check that dependencies are recorded before removing.", 3};
constexpr Rule installer{
    "Installer", "Downloaded package. Check the app is installed and the package is replaceable.", 3};
constexpr Rule image{"Disk image",
                     "Downloaded disk image. Inspect its contents and eject it before deciding.", 2};
constexpr Rule archive{"Archive", "Downloaded archive. Check for an extracted copy or backup first.", 2};
constexpr Rule download{"Download", "Large download. Check whether you still need the original.", 1.5};
constexpr Rule personal{
    "Large file", "Size alone flagged this file. Inspect it and verify a backup before deciding.", 1};

bool one_of(string_view name, initializer_list<string_view> values) {
    return find(values.begin(), values.end(), name) != values.end();
}

string lower(string_view s) {
    string result(s);
    for (auto& c : result)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return result;
}

bool has(const Tree& t, Id id, string_view marker) {
    const Node& n = t.nodes[id];
    for (Id i = n.first; i < n.first + n.count; ++i)
        if (t.name(i) == marker) return true;
    return false;
}

} // namespace

bool project_root(const Tree& t, Id id) {
    const auto& dir = t.nodes[id];
    for (Id i = dir.first; i < dir.first + dir.count; ++i)
        if (one_of(t.name(i), {".git", "CMakeLists.txt", "pyproject.toml", "Cargo.toml", "package.json",
                               "Package.swift", "go.mod", "pom.xml"}))
            return true;
    return false;
}

namespace {
bool has_builds(const Tree& t, Id id) {
    const auto& n = t.nodes[id];
    for (Id i = n.first; i < n.first + n.count; ++i)
        if (t.nodes[i].is_dir && has(t, i, "CMakeCache.txt")) return true;
    return false;
}

bool blocked(string_view name) {
    return one_of(name, {".git", ".hg", ".svn", ".trash", ".trashes", ".ssh", ".aws", ".gnupg",
                         "keychains", "backups.backupdb", "mobile backups", "application support",
                         "mobile documents", "cloudstorage", "mail", "messages", "containers",
                         "group containers", "lost+found"}) ||
           name.starts_with(".trash-") || name.ends_with(".app") || name.ends_with(".bundle") ||
           name.ends_with(".framework") || name.ends_with(".photoslibrary") ||
           name.ends_with(".sparsebundle") || name.ends_with(".vmwarevm") || name.ends_with(".pvm");
}

// Filter only the suggestions. The disk map and size reports still show these paths.
bool excluded_location(string_view path, string_view home) {
    const auto top = path.substr(0, path.find('/', 1));
    const auto parent = path.substr(0, path.rfind('/'));
    if (parent.empty() || one_of(parent, {"/users", "/home", "/volumes", "/mnt", "/media"})) return true;
    const bool temporary = path.starts_with("/private/tmp/") ||
                           path.starts_with("/private/var/folders/") || path.starts_with("/var/tmp/");
    if (!temporary && one_of(top, {"/bin", "/boot", "/cores", "/dev", "/etc", "/lib", "/lib32", "/lib64",
                                   "/library", "/opt", "/private", "/proc", "/root", "/run", "/sbin",
                                   "/sys", "/system", "/usr", "/var"}))
        return true;
    if (path.ends_with("/.local/share/trash") || path.find("/.local/share/trash/") != string_view::npos)
        return true;
    if (home == path ||
        (home.starts_with(path) && home.size() > path.size() && home[path.size()] == '/'))
        return true;
    return (parent == home || one_of(parent.substr(0, parent.rfind('/')), {"/users", "/home"})) &&
           one_of(path.substr(parent.size() + 1),
                  {"applications", "desktop", "documents", "downloads", "library", "movies", "music",
                   "pictures", "public", "videos", ".config", ".local"});
}

// A candidate represents a whole branch. Never also count its descendants.
struct Branch {
    Id id;
    bool downloads, caches, derived;
};
Branch context(Id id, string_view name, string_view parent, bool downloaded) {
    return {id, downloaded || name == "Downloads",
            name == ".cache" || (name == "Caches" && parent == "Library"),
            name == "DerivedData" && parent == "Xcode"};
}

const Rule* classify(const Tree& t, Id id, Branch b) {
    const Node& n = t.nodes[id];
    auto name = t.name(id);
    if (b.caches) return &cache;
    if (b.derived) return &build;
    if (n.is_dir) {
        auto parent = t.name(b.id);
        auto output = [](string_view s) {
            return one_of(s, {"artifacts", "runs", "outputs", "checkpoints", "results"});
        };
        if (n.size >= 256 * MiB &&
            ((output(name) && project_root(t, b.id)) || (!b.id && output(parent))))
            return &results;
        if (name == "node_modules") return &deps;
        if (name == "__pycache__" || name == ".pytest_cache" || name == ".mypy_cache" ||
            name == ".ruff_cache" || name == ".parcel-cache" || name == ".turbo" ||
            (name == "_cacache" && parent == ".npm") || (name == "caches" && parent == ".gradle") ||
            (name == "cache" && parent == ".yarn") ||
            (name == "cache" && parent == "registry" && t.name(t.nodes[b.id].parent) == ".cargo"))
            return &cache;
        if ((name == ".venv" || name == "venv") && has(t, id, "pyvenv.cfg")) return &env;
        if (((name.starts_with("build") || name.starts_with("cmake-build-")) &&
             (has(t, id, "CMakeCache.txt") || has(t, id, "CMakeFiles"))) ||
            (name == "target" && (has(t, b.id, "Cargo.toml") || has(t, b.id, "pom.xml"))) ||
            (name == ".build" && has(t, b.id, "Package.swift")) ||
            (name == ".next" && has(t, b.id, "package.json")))
            return &build;
        if (name == "build" && has_builds(t, id)) return &builds;
        if (parent == "build" && has(t, id, "CMakeCache.txt")) return &build;
        return nullptr;
    }
    if (name.starts_with('.')) return nullptr;
    if (b.downloads) {
        auto dot = name.rfind('.');
        string ext = dot == string_view::npos ? "" : lower(name.substr(dot));
        if (one_of(ext, {".pkg", ".mpkg", ".deb", ".rpm", ".msi"})) return &installer;
        if (one_of(ext, {".dmg", ".iso"})) return &image;
        if (one_of(ext, {".zip", ".7z", ".rar", ".tar", ".tgz", ".gz", ".xz", ".bz2", ".zst"}))
            return &archive;
        if (n.size >= 64 * MiB) return &download;
    }
    if (n.size >= 256 * MiB) return &personal;
    return nullptr;
}
} // namespace

vector<Suggestion> suggestions(const Tree& t, int64_t now, bool split_builds) {
    vector<Suggestion> list;
    if (t.nodes.empty()) return list;
    const char* env = getenv("HOME");
    const auto home = env ? lower(env) : string();
    // Respect the same exclusions when a scan starts inside a protected branch.
    string_view part = t.root;
    bool downloads = false;
    string_view previous, parent;
    while (!part.empty()) {
        auto slash = part.find('/');
        auto component = part.substr(0, slash);
        if (blocked(lower(component))) return list;
        downloads |= component == "Downloads";
        parent = previous;
        previous = component;
        if (slash == string_view::npos) break;
        part.remove_prefix(slash + 1);
    }
    vector<Branch> stack{context(0, t.name(0), parent, downloads)};
    while (!stack.empty()) {
        auto branch = stack.back();
        stack.pop_back();
        auto& n = t.nodes[branch.id];
        for (Id id = n.first; id < n.first + n.count; ++id) {
            auto& child = t.nodes[id];
            if (child.size < MiB) continue;
            auto name = t.name(id);
            if (child.is_dir && blocked(lower(name))) continue;
            if (t.name(branch.id) == "Library" && name != "Caches" && name != "Developer") continue;
            auto rule = classify(t, id, branch);
            if (rule && !(split_builds && rule == &builds)) {
                auto path = t.path(id);
                if (excluded_location(lower(path), home) || clean(path) != path) continue;
                auto days = child.modified > 0 ? max<int64_t>(0, (now - child.modified) / 86400) : -1;
                // This is an ordering heuristic, never a probability or an estimate of free space.
                double recency = days >= 90 ? 2.0 : days >= 30 ? 1.5 : days >= 0 && days < 7 ? 0.5 : 1;
                double priority = child.size * rule->weight * recency * (child.incomplete ? 0.5 : 1);
                list.push_back({id, rule->kind, rule->reason, days, priority, rule->inspect_only});
            } else if (child.is_dir) {
                stack.push_back(context(id, name, t.name(branch.id), branch.downloads));
            }
        }
    }
    sort(list.begin(), list.end(), [&](auto& a, auto& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        if (t.nodes[a.id].size != t.nodes[b.id].size) return t.nodes[a.id].size > t.nodes[b.id].size;
        if (t.name(a.id) != t.name(b.id)) return t.name(a.id) < t.name(b.id);
        return t.path(a.id) < t.path(b.id);
    });
    return list;
}

string_view category(const Suggestion& row) {
    if (row.kind == cache.kind) return "Caches";
    if (row.kind == personal.kind) return "Large files";
    if (row.kind == results.kind) return "Project data";
    if (one_of(row.kind, {build.kind, builds.kind, deps.kind, env.kind})) return "Dev files";
    return "Downloads";
}

namespace {
// Resolve project roots once per ancestor, even with many caches in one source tree.
struct Locations {
    static constexpr Id none = UINT32_MAX;
    unordered_map<Id, Id> memo;

    Id nearest(const Tree& t, Id dir) {
        if (auto it = memo.find(dir); it != memo.end()) return it->second;
        Id location = dir;
        if (t.name(dir) != "Downloads" && !project_root(t, dir))
            location = dir ? nearest(t, t.nodes[dir].parent) : none;
        memo.emplace(dir, location);
        return location;
    }

    string name(const Tree& t, const Suggestion& row) {
        Id parent = t.nodes[row.id].parent;
        if (auto root = nearest(t, parent); root != none) return t.path(root);
        if (parent && row.kind == build.kind && t.name(parent) == "build")
            parent = t.nodes[parent].parent;
        return t.path(parent);
    }
};
} // namespace

string project(const Tree& t, const Suggestion& row) { return Locations{}.name(t, row); }

vector<SuggestionGroup> group_suggestions(const Tree& t, const vector<Suggestion>& rows,
                                          bool by_project) {
    vector<SuggestionGroup> groups;
    unordered_map<string, size_t> indexes;
    Locations locations;
    for (const auto& row : rows) {
        auto name = by_project ? locations.name(t, row) : string(category(row));
        auto [it, added] = indexes.try_emplace(name, groups.size());
        if (added) groups.push_back({std::move(name), 0, {}});
        auto& group = groups[it->second];
        group.bytes += t.nodes[row.id].size;
        group.ids.push_back(row.id);
    }
    sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
        return a.bytes != b.bytes ? a.bytes > b.bytes : a.name < b.name;
    });
    return groups;
}

string age(int64_t days) {
    if (days < 0) return "unknown";
    if (!days) return "today";
    return to_string(days) + "d ago";
}

namespace {
vector<Suggestion> report_rows(const Tree& t, bool apparent, unsigned limit, unsigned min_age, bool json,
                               ostream& out, bool grouped, const vector<string>& ignored) {
    auto rows = suggestions(t, time(nullptr), grouped);
    if (!ignored.empty()) {
        auto hidden = dismissed_ids(t, ignored);
        erase_if(rows, [&](const auto& row) { return dismissed_path(t, row.id, hidden); });
    }
    if (min_age) erase_if(rows, [&](const auto& row) { return row.days < min_age; });
    if (json) out << '{';
    write_scope(t, json, out);
    if (json) {
        out << "\"root\":" << json_string(t.root) << ",\"mode\":\""
            << (apparent ? "apparent" : "allocated") << "\",\"bytes\":" << t.nodes[0].size
            << ",\"skipped\":" << t.skipped << ",\"count\":" << rows.size();
    } else {
        out << clean(t.root) << "  ·  " << bytes(t.nodes[0].size)
            << (apparent ? " apparent" : " on disk") << "  ·  " << rows.size() << " to review\n";
        if (min_age) out << "Last modified at least " << min_age << " days ago\n";
        if (t.skipped) out << t.skipped << " read errors. Results may be incomplete.\n";
        if (rows.empty()) out << "No cleanup matches. Try --largest to inspect individual files.\n";
    }
    if (limit && rows.size() > limit) rows.resize(limit);
    return rows;
}

void write_row(const Tree& t, const Suggestion& row, bool json, ostream& out, string_view base = {}) {
    const auto& n = t.nodes[row.id];
    auto path = t.path(row.id);
    if (json) {
        out << "{\"path\":" << json_string(path) << ",\"kind\":" << json_string(row.kind)
            << ",\"bytes\":" << n.size
            << ",\"modified_days_ago\":" << (row.days < 0 ? "null" : to_string(row.days))
            << ",\"incomplete\":" << (n.incomplete ? "true" : "false")
            << ",\"inspect_only\":" << (row.inspect_only || n.incomplete ? "true" : "false")
            << ",\"reason\":" << json_string(row.reason) << "}";
    } else {
        const char* indent = base.empty() ? "" : "    ";
        if (!base.empty()) path.erase(0, base.size() + (base != "/"));
        out << indent << pad(bytes(n.size), 10, true) << "  " << pad(row.kind, 13) << "  "
            << pad(age(row.days), 10, true) << "  " << clean(path) << (n.is_dir ? "/" : "") << "\n"
            << indent << "            " << (row.inspect_only ? "Inspect only. " : "") << row.reason
            << (n.incomplete ? " Contains omissions. Inspect inside." : "") << "\n";
    }
}
} // namespace

void cleanup_report(const Tree& t, bool apparent, unsigned limit, unsigned min_age, bool json,
                    ostream& out, const vector<string>& ignored) {
    auto rows = report_rows(t, apparent, limit, min_age, json, out, false, ignored);
    if (json) out << ",\"suggestions\":[";
    for (size_t i = 0; i < rows.size(); ++i) {
        if (json && i) out << ',';
        write_row(t, rows[i], json, out);
    }
    if (json) out << "]}\n";
}

void grouped_cleanup_report(const Tree& t, bool apparent, unsigned limit, unsigned min_age, bool json,
                            ostream& out, const vector<string>& ignored) {
    auto rows = report_rows(t, apparent, limit, min_age, json, out, true, ignored);
    unordered_map<Id, const Suggestion*> lookup;
    uint64_t total = 0;
    for (const auto& row : rows) {
        lookup.emplace(row.id, &row);
        total += t.nodes[row.id].size;
    }
    if (json)
        out << ",\"review_bytes\":" << total << ",\"categories\":[";
    else if (!rows.empty())
        out << "Showing " << rows.size() << (rows.size() == 1 ? " item" : " items") << "  ·  "
            << bytes(total) << " for review\n";

    auto heading = [&](const SuggestionGroup& group, bool top, bool first) {
        if (json) {
            if (!first) out << ',';
            out << "{\"name\":" << json_string(group.name) << ",\"bytes\":" << group.bytes
                << ",\"count\":" << group.ids.size() << (top ? ",\"projects\":[" : ",\"suggestions\":[");
        } else {
            out << (top ? "\n" : "  ") << clean(group.name) << "  ·  " << bytes(group.bytes) << "  ·  "
                << group.ids.size() << " to review\n";
        }
    };
    const auto categories = group_suggestions(t, rows);
    for (size_t i = 0; i < categories.size(); ++i) {
        const auto& group = categories[i];
        heading(group, true, i == 0);
        vector<Suggestion> members;
        members.reserve(group.ids.size());
        for (auto id : group.ids) members.push_back(*lookup.at(id));
        const auto projects = group_suggestions(t, members, true);
        for (size_t j = 0; j < projects.size(); ++j) {
            const auto& location = projects[j];
            heading(location, false, j == 0);
            for (size_t k = 0; k < location.ids.size(); ++k) {
                if (json && k) out << ',';
                write_row(t, *lookup.at(location.ids[k]), json, out, location.name);
            }
            if (json) out << "]}";
        }
        if (json) out << "]}";
    }
    if (json) out << "]}\n";
}
} // namespace ringlet
