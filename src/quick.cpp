#include "quick.hpp"
#include <algorithm>
#include <cstdlib>
#include <fcntl.h>
#include <initializer_list>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace ringlet {
namespace {
using View = std::string_view;

bool named(View name, std::initializer_list<View> names) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

View leaf(View path) { return path.substr(path.rfind('/') + 1); }

bool target(View parent, View name) {
    return named(name,
                 {"Downloads",     ".cache",      "build",       "node_modules",  ".venv",
                  "venv",          "target",      ".next",       ".build",        "__pycache__",
                  ".pytest_cache", ".mypy_cache", ".ruff_cache", ".parcel-cache", ".turbo",
                  "artifacts",     "runs",        "results",     "outputs",       "checkpoints"}) ||
           name.starts_with("build-") || name.starts_with("build_") ||
           name.starts_with("cmake-build-") || (name == "Caches" && leaf(parent) == "Library") ||
           (name == "DerivedData" && leaf(parent) == "Xcode") ||
           (name == "caches" && leaf(parent) == ".gradle") ||
           (name == "_cacache" && leaf(parent) == ".npm") ||
           (name == "cache" && (leaf(parent) == ".yarn" || parent.ends_with("/.cargo/registry")));
}

bool collection(View name) {
    return named(name, {"code", "Code", "dev", "Dev", "Developer", "Development", "projects", "Projects",
                        "repos", "Repos", "workspace", "Workspace", "GitHub", "work", "Work"});
}

bool private_root(View path) {
    while (!path.empty()) {
        if (leaf(path) == ".git" || quick_private(leaf(path))) return true;
        auto slash = path.rfind('/');
        if (slash == View::npos) break;
        path = path.substr(0, slash);
    }
    return false;
}

constexpr const char* markers[] = {".git",       "CMakeLists.txt", "package.json",  "pyproject.toml",
                                   "Cargo.toml", "pom.xml",        "Package.swift", "go.mod"};

bool present(int fd, const char* name) {
    struct stat st{};
    return fd >= 0 && fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
           (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode));
}

bool project(int fd) {
    for (auto marker : markers)
        if (present(fd, marker)) return true;
    return false;
}

// Probe only named entries. Never enumerate an arbitrary child to decide if it is a project.
bool project_child(int fd, View name) {
    if (fd < 0) return false;
    int child = openat(fd, std::string(name).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (child < 0) return false;
    struct stat parent{}, directory{};
    bool found = fstat(fd, &parent) == 0 && fstat(child, &directory) == 0 &&
                 parent.st_dev == directory.st_dev &&
                 (project(child) || present(child, "build") || present(child, "node_modules") ||
                  present(child, ".venv"));
    close(child);
    return found;
}
} // namespace

bool quick_private(View name) {
    return named(name, {".ssh", ".aws", ".gnupg", ".Trash", ".Trashes", "Keychains"}) ||
           name.starts_with(".Trash-");
}

bool quick_whole(View root, View directory) {
    if (root == directory && private_root(root)) return false;
    // Check ancestors from the scan root down, stopping at the first selected subtree.
    for (auto end = root.size();; end = directory.find('/', end + 1)) {
        auto path = directory.substr(0, end);
        if (target(path.substr(0, path.rfind('/')), leaf(path))) return true;
        if (path.size() == directory.size()) return false;
    }
}

bool quick_include(View root, View directory, View name, bool is_dir, int parent_fd) {
    const auto parent = leaf(directory);
    if (parent == ".git" || (root == directory && private_root(root))) return false;
    // A startup-volume quick scan follows the current user's home only.
    const char* env = std::getenv("HOME");
    View home = env ? env : "";
    if (directory == "/" || directory == "/Users" || directory == "/home" ||
        (root == "/" && home.size() > directory.size() && home.starts_with(directory))) {
        if (!is_dir || !home.starts_with(directory)) return false;
        auto next = home.substr(directory.size());
        if (directory != "/") {
            if (!next.starts_with('/')) return false;
            next.remove_prefix(1);
        }
        return name == next.substr(0, next.find('/'));
    }
    if (!is_dir) {
        for (auto marker : markers)
            if (name == marker) return true;
        return false;
    }
    if (parent == "Library") return name == "Caches" || name == "Developer";
    if (directory.ends_with("/Library/Developer")) return name == "Xcode";
    if (parent == "Xcode") return name == "DerivedData";
    if (parent == ".cargo") return name == "registry";
    if (named(parent, {".npm", ".gradle", ".yarn"}) || directory.ends_with("/.cargo/registry"))
        return target(directory, name);
    if (name == "target") return present(parent_fd, "Cargo.toml") || present(parent_fd, "pom.xml");
    if (name == ".build") return present(parent_fd, "Package.swift");
    if (name == ".next") return present(parent_fd, "package.json");
    if (named(name, {"artifacts", "runs", "results", "outputs", "checkpoints"}))
        return project(parent_fd);
    if (target(directory, name) || name == ".git") return true;

    // Limit discovery to five intermediate folders (Documents/code/repo/packages/module).
    auto relative = directory.substr(root.size());
    if (std::count(relative.begin(), relative.end(), '/') >= 5) return false;
    if (named(name, {"Library", ".npm", ".gradle", ".yarn", ".cargo", "Documents"}) ||
        collection(name) || (name == "src" && directory == home))
        return true;
    if (name.starts_with('.') || name.ends_with(".app") || name.ends_with(".photoslibrary") ||
        named(name, {"Desktop", "Pictures", "Movies", "Music", "Applications", "Public", "System",
                     "Volumes", "Keychains", "CloudStorage", "Application Support"}))
        return false;
    if (named(name, {"packages", "apps", "modules", "crates"})) return project(parent_fd);
    // At home, keep discovery to the named locations above. Within workspaces and
    // explicit roots, a single level of marker probes can find arbitrary project names.
    auto base = directory.substr(0, directory.rfind('/'));
    if (directory == home || base == "/Users" || base == "/home") return false;
    if (directory != root && !collection(parent) && parent != "src" &&
        !named(parent, {"packages", "apps", "modules", "crates"}))
        return false;
    return project_child(parent_fd, name);
}

unsigned scan_priority(View name) {
    if (name == "Downloads") return 4;
    if (named(name, {"Library", "Developer", "Xcode", "Caches", "DerivedData", ".cache"})) return 3;
    if (target({}, name)) return 2;
    if (collection(name) || name == "Documents") return 1;
    return 0;
}
} // namespace ringlet
