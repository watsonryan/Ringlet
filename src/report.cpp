#include "report.hpp"
#include "text.hpp"
#include <algorithm>
#include <ostream>

namespace ringlet {
using namespace std;

vector<Id> contents(const Tree& t, Id dir, bool largest, unsigned limit) {
    auto bigger = [&](Id a, Id b) {
        if (t.nodes[a].size != t.nodes[b].size) return t.nodes[a].size > t.nodes[b].size;
        if (auto order = t.name(a).compare(t.name(b))) return order < 0;
        return a < b;
    };
    vector<Id> ids;
    if (largest) {
        // A bounded min-heap avoids sorting millions of files for a top-N query.
        vector<Id> stack{dir};
        while (!stack.empty()) {
            auto& node = t.nodes[stack.back()];
            stack.pop_back();
            // The smallest winner can only grow. An entire smaller subtree
            // cannot contribute a winner. Equal sizes still need name checks.
            if (limit && ids.size() == limit && node.size < t.nodes[ids.front()].size) continue;
            for (Id i = node.first; i < node.first + node.count; ++i) {
                if (t.nodes[i].is_dir) {
                    stack.push_back(i);
                    continue;
                }
                if (limit && ids.size() == limit) {
                    if (!bigger(i, ids.front())) continue;
                    pop_heap(ids.begin(), ids.end(), bigger);
                    ids.pop_back();
                }
                ids.push_back(i);
                if (limit) push_heap(ids.begin(), ids.end(), bigger);
            }
        }
    } else {
        auto& node = t.nodes[dir];
        ids.reserve(node.count);
        for (Id i = node.first; i < node.first + node.count; ++i) ids.push_back(i);
        if (limit && ids.size() > limit) {
            nth_element(ids.begin(), ids.begin() + limit, ids.end(), bigger);
            ids.resize(limit);
        }
    }
    sort(ids.begin(), ids.end(), bigger);
    return ids;
}

void write_scope(const Tree& t, bool json, ostream& out) {
    if (!t.quick) return;
    if (json)
        out << "\"scope\":\"quick\",\"pruned\":" << t.pruned << ',';
    else
        out << "Quick scan  ·  partial totals  ·  " << number(t.pruned)
            << " entries or branches outside scope\n";
}

void report(const Tree& t, const Options& o, ostream& out) {
    const auto& root = t.nodes.front();
    if (o.json) out << '{';
    write_scope(t, o.json, out);
    if (o.json) {
        out << "\"root\":" << json_string(t.root) << ",\"bytes\":" << root.size << ",\"mode\":\""
            << (o.scan.apparent ? "apparent" : "allocated") << "\",\"files\":" << root.files
            << ",\"directories\":" << root.dirs << ",\"skipped\":" << t.skipped
            << ",\"symlinks\":" << t.links << ",\"duplicates\":" << t.duplicates
            << ",\"mounts\":" << t.mounts << ",\"excluded\":" << t.excluded
            << ",\"special\":" << t.special << ",\"errors\":[";
        for (size_t i = 0; i < t.errors.size(); ++i) out << (i ? "," : "") << json_string(t.errors[i]);
        out << "],\"entries\":[";
    } else {
        out << clean(t.root) << "  " << bytes(root.size) << (o.scan.apparent ? " apparent" : " on disk")
            << "  ·  " << number(root.files) << " files  ·  " << number(root.dirs) << " folders\n";
    }
    bool first = true;
    auto visit = [&](auto&& self, Id parent, unsigned depth) -> void {
        if (depth > o.depth) return;
        auto rows = contents(t, parent, o.largest, o.limit);
        for (Id id : rows) {
            const auto& n = t.nodes[id];
            if (o.json) {
                if (!first) out << ',';
                first = false;
                out << "{\"path\":" << json_string(t.path(id)) << ",\"bytes\":" << n.size
                    << ",\"type\":\"" << (n.is_dir ? "directory" : "file") << "\",\"files\":" << n.files
                    << ",\"directories\":" << n.dirs << ",\"depth\":" << depth
                    << ",\"incomplete\":" << (n.incomplete ? "true" : "false") << "}";
            } else {
                string label = o.largest ? t.path(id).substr(t.root == "/" ? 1 : t.root.size() + 1)
                                         : string(t.name(id));
                out << pad(bytes(n.size), 10, true) << "  " << bar(n.size, root.size, 16)
                    << pad(percent(n.size, root.size), 7, true) << "  " << string((depth - 1) * 2, ' ')
                    << (o.nerd_font ? nerd_icon(t.name(id), n.is_dir) : string()) << clean(label)
                    << (n.is_dir ? "/" : "") << "\n";
            }
            if (n.is_dir) self(self, id, depth + 1);
        }
        auto count = o.largest ? t.nodes[parent].files : t.nodes[parent].count;
        if (!o.json && rows.size() < count)
            out << string(37 + (depth - 1) * 2, ' ') << "… " << number(count - rows.size()) << " more\n";
    };
    visit(visit, 0, 1);
    if (o.json)
        out << "]}\n";
    else if (t.skipped || t.links || t.duplicates || t.mounts || t.excluded || t.special) {
        out << "Omitted:";
        auto show = [&](uint64_t n, const char* label) {
            if (n) out << "  " << n << ' ' << label;
        };
        show(t.skipped, "errors");
        show(t.links, "symlinks");
        show(t.duplicates, "hard links");
        show(t.mounts, "mounts");
        show(t.excluded, "excluded");
        show(t.special, "special");
        out << '\n';
        for (auto& e : t.errors) out << "  " << clean(e) << '\n';
    }
}
} // namespace ringlet
