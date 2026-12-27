#include "review.hpp"
#include "checked_path.hpp"
#include "text.hpp"
#include <algorithm>
#include <charconv>
#include <sstream>
#include <unordered_map>

namespace ringlet {
using namespace std;
namespace {
bool contains(const Tree& t, Id ancestor, Id id) {
    while (id > ancestor) id = t.nodes[id].parent;
    return id == ancestor;
}
} // namespace

vector<Id> dismissed_ids(const Tree& t, const vector<string>& paths) {
    vector<Id> result;
    if (t.nodes.empty()) return result;
    for (const auto& path : paths) {
        if (path == t.root || path == "/" || t.root.starts_with(path + "/")) return {0};
        string_view tail(path);
        if (!tail.starts_with(t.root)) continue;
        tail.remove_prefix(t.root.size());
        if (t.root != "/") {
            if (!tail.starts_with('/')) continue;
            tail.remove_prefix(1);
        }
        Id id = 0;
        while (!tail.empty()) {
            auto slash = tail.find('/');
            auto part = tail.substr(0, slash);
            const Node& parent = t.nodes[id];
            id = missing;
            for (Id i = parent.first; i < parent.first + parent.count; ++i)
                if (t.name(i) == part) {
                    id = i;
                    break;
                }
            if (id == missing || slash == string_view::npos) break;
            tail.remove_prefix(slash + 1);
        }
        if (id != missing && find(result.begin(), result.end(), id) == result.end())
            result.push_back(id);
    }
    return result;
}

bool dismissed_path(const Tree& t, Id id, const vector<Id>& roots) {
    return id < t.nodes.size() &&
           any_of(roots.begin(), roots.end(), [&](Id root) { return contains(t, root, id); });
}

bool Basket::toggle(const Tree& t, Id id) {
    if (!id || id >= t.nodes.size()) return false;
    for (auto it = ids.begin(); it != ids.end(); ++it) {
        if (*it == id) {
            total -= t.nodes[id].size;
            ids.erase(it);
            return true;
        }
        if (contains(t, *it, id)) return false;
    }
    erase_if(ids, [&](Id other) {
        if (!contains(t, id, other)) return false;
        total -= t.nodes[other].size;
        return true;
    });
    ids.push_back(id);
    total += t.nodes[id].size;
    return true;
}

BasketCommand basket_command(const Tree& t, const Basket& basket) {
    if (basket.ids.empty()) return {{}, "Basket is empty"};
    BasketCommand result;
    string files, dirs;
    for (Id id : basket.ids) {
        if (!id || id >= t.nodes.size()) return {{}, "Invalid selection. Review the basket."};
        const auto& node = t.nodes[id];
        auto path = t.path(id);
        if (!path.starts_with('/') || path == "/" || path == t.root || clean(path) != path)
            return {{}, "Cannot export an unsafe or invalid path."};
        auto parent = detail::checked_parent(t, node.parent);
        struct stat st{};
        if (parent.fd < 0 || fstatat(parent.fd, t.name(id).data(), &st, AT_SYMLINK_NOFOLLOW) ||
            (node.is_dir ? !S_ISDIR(st.st_mode) || st.st_dev != node.dev || st.st_ino != node.ino
                         : !detail::matches_file(st, node)))
            return {{}, "Item changed or inaccessible. Rescan with r."};

        // Keep file operands out of the recursive invocation, even in a mixed basket.
        if (node.is_dir) {
            ++result.folders;
            result.partial |= t.quick || node.incomplete;
        }
        auto& args = node.is_dir ? dirs : files;
        args += " '";
        for (char c : path) {
            if (c == '\'')
                args += "'\\''";
            else
                args += c;
        }
        args += '\'';
    }
    // -I prompts once for recursion or more than three file operands.
    if (!files.empty())
        result.text =
            (basket.ids.size() - result.folders > 3 ? "/bin/rm -I --" : "/bin/rm -i --") + files;
    if (!dirs.empty()) {
        if (!files.empty()) result.text += " && ";
#ifdef __APPLE__
        result.text += "/bin/rm -rI -x --";
#else
        result.text += "/bin/rm -rI --one-file-system --";
#endif
        result.text += dirs;
    }
    return result;
}

Id relocate(const Tree& before, const Tree& after, Id id) {
    vector<Id> route;
    for (Id i = id; i; i = before.nodes[i].parent) route.push_back(i);
    Id found = 0;
    for (auto it = route.rbegin(); it != route.rend(); ++it) {
        auto& parent = after.nodes[found];
        Id i = parent.first;
        while (i < parent.first + parent.count && after.name(i) != before.name(*it)) ++i;
        if (i == parent.first + parent.count) return missing;
        found = i;
    }
    auto& a = before.nodes[id];
    auto& b = after.nodes[found];
    return a.dev == b.dev && a.ino == b.ino && a.is_dir == b.is_dir ? found : missing;
}

// Build only the open level. Unchanged directories can still contain offsetting changes.
vector<Change> changes(const Tree& a, const Tree& b, Id left, Id right, bool sort_rows) {
    unordered_map<string_view, Id> old;
    vector<Change> out;
    if (left != missing) {
        auto& p = a.nodes[left];
        old.reserve(p.count);
        for (Id i = p.first; i < p.first + p.count; ++i) old.emplace(a.name(i), i);
    }
    if (right != missing) {
        auto& p = b.nodes[right];
        for (Id i = p.first; i < p.first + p.count; ++i) {
            auto it = old.find(b.name(i));
            auto size = b.nodes[i].size;
            if (it == old.end()) {
                out.push_back({missing, i, size, false});
                continue;
            }
            Id prev = it->second;
            auto was = a.nodes[prev].size;
            if (size != was || b.nodes[i].is_dir || a.nodes[prev].is_dir)
                out.push_back({prev, i, size < was ? was - size : size - was, size < was});
            old.erase(it);
        }
    }
    for (auto [_, id] : old) out.push_back({id, missing, a.nodes[id].size, true});
    if (!sort_rows) return out;
    auto label = [&](const Change& c) {
        return c.after == missing ? a.name(c.before) : b.name(c.after);
    };
    sort(out.begin(), out.end(), [&](auto& x, auto& y) {
        return x.magnitude != y.magnitude ? x.magnitude > y.magnitude : label(x) < label(y);
    });
    return out;
}

namespace {
char lower_ascii(char c) { return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c; }
bool matches_text(string_view haystack, string_view needle) {
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                       [](char a, char b) { return lower_ascii(a) == b; }) != haystack.end();
}
struct Compare {
    bool age, greater, inclusive;
    uint64_t value;
    bool accepts(const Node& n, int64_t now) const {
        if (age && n.modified <= 0) return false;
        auto actual = age ? uint64_t(max<int64_t>(0, now - n.modified) / 86400) : n.size;
        return actual == value ? inclusive : greater ? actual > value : actual < value;
    }
};
bool parse_filter(string_view word, Compare& f) {
    f.age = word.starts_with("age");
    word.remove_prefix(f.age ? 3 : 4);
    f.greater = word.front() == '>';
    word.remove_prefix(1);
    f.inclusive = word.starts_with('=');
    if (f.inclusive) word.remove_prefix(1);
    auto [end, ec] = from_chars(word.data(), word.data() + word.size(), f.value);
    if (ec != errc{}) return false;
    const auto unit = word.substr(end - word.data());
    if (f.age) return unit.empty() || unit == "d";
    if (unit.empty() || unit == "b") return true;
    auto power = "kmgtpe"sv.find(unit.front());
    if (power == string_view::npos) return false;
    auto suffix = unit.substr(1);
    if (!suffix.empty() && suffix != "b" && suffix != "ib") return false;
    uint64_t factor = suffix == "ib" ? 1024 : 1000;
    for (size_t i = 0; i <= power; ++i) {
        if (f.value > UINT64_MAX / factor) return false;
        f.value *= factor;
    }
    return true;
}
} // namespace

Matches search(const Tree& t, string query, int64_t now, size_t limit, const atomic<bool>* cancel) {
    Matches result;
    transform(query.begin(), query.end(), query.begin(), lower_ascii);
    istringstream in(query);
    string word, extension;
    vector<string> terms;
    vector<Compare> filters;
    while (in >> word) {
        if (word.starts_with("ext:")) {
            extension = word.substr(4);
            if (extension.empty()) return {{}, 0, "Use ext:zip"};
            if (extension.front() != '.') extension = "." + extension;
        } else if (word.starts_with("age>") || word.starts_with("age<") || word.starts_with("size>") ||
                   word.starts_with("size<")) {
            if (!parse_filter(word, filters.emplace_back())) return {{}, 0, "Try size>1GB or age>180d"};
        } else
            terms.push_back(word);
    }
    auto bigger = [&](Id a, Id b) {
        if (t.nodes[a].size != t.nodes[b].size) return t.nodes[a].size > t.nodes[b].size;
        if (auto cmp = t.name(a).compare(t.name(b))) return cmp < 0;
        return a < b;
    };
    auto& ids = result.ids;
    for (Id id = 1; id < t.nodes.size(); ++id) {
        if ((id & 2047) == 1 && cancel && cancel->load(memory_order_relaxed)) return {};
        auto& n = t.nodes[id];
        if (any_of(filters.begin(), filters.end(), [&](auto& f) { return !f.accepts(n, now); }))
            continue;
        auto name = t.name(id);
        if (!extension.empty() &&
            (n.is_dir || name.size() < extension.size() ||
             !matches_text(name.substr(name.size() - extension.size()), extension)))
            continue;
        if (any_of(terms.begin(), terms.end(), [&](auto& term) {
                if (term.find('/') != string::npos) return !matches_text(t.path(id), term);
                return !matches_text(name, term);
            }))
            continue;
        ++result.matches;
        if (limit && ids.size() == limit) {
            if (!bigger(id, ids.front())) continue;
            pop_heap(ids.begin(), ids.end(), bigger);
            ids.pop_back();
        }
        ids.push_back(id);
        if (limit) push_heap(ids.begin(), ids.end(), bigger);
    }
    sort(ids.begin(), ids.end(), bigger);
    return result;
}
} // namespace ringlet
