#include "growth.hpp"
#include "cleanup.hpp"
#include "report.hpp"
#include "text.hpp"
#include <algorithm>
#include <ctime>
#include <ostream>

namespace ringlet {
using namespace std;
namespace {
bool group_folder(const Tree& t, Id id) {
    auto parent = t.name(t.nodes[id].parent);
    auto name = t.name(id);
    return parent == "Caches" || parent == ".cache" || parent == "Application Support" ||
           parent == "Containers" || parent == "DerivedData" || name.ends_with(".app") ||
           name == "node_modules" || name == "build" || name == "target" || name == ".venv" ||
           project_root(t, id);
}

string signed_size(uint64_t old_size, uint64_t new_size) {
    return new_size < old_size ? "-" + bytes(old_size - new_size) : "+" + bytes(new_size - old_size);
}
} // namespace

Growth growth(const Tree& a, const Tree& b, size_t limit, bool increases_only,
              const atomic<bool>* cancel) {
    Growth result;
    auto& rows = result.rows;
    auto path = [&](const Change& c) { return c.after == missing ? a.path(c.before) : b.path(c.after); };
    auto bigger = [&](const Change& x, const Change& y) {
        if (x.magnitude != y.magnitude) return x.magnitude > y.magnitude;
        if (x.decrease != y.decrease) return !x.decrease;
        const auto& src = x.after == missing ? a : b;
        const auto& dst = y.after == missing ? a : b;
        auto left = src.name(x.after == missing ? x.before : x.after);
        auto right = dst.name(y.after == missing ? y.before : y.after);
        return left != right ? left < right : path(x) < path(y);
    };
    vector<pair<Id, Id>> pending{{0, 0}};
    while (!pending.empty()) {
        if (cancel && *cancel) return {};
        auto [old_id, new_id] = pending.back();
        pending.pop_back();
        for (const auto& c : changes(a, b, old_id, new_id, false)) {
            if (cancel && *cancel) return {};
            // Traverse even unchanged parents. One project's growth can be offset by
            // another shrinking. Each ranked folder accounts for its descendants once.
            bool show = c.magnitude && !(increases_only && c.decrease);
            if (c.before != missing && c.after != missing && a.nodes[c.before].is_dir &&
                b.nodes[c.after].is_dir && (!show || !group_folder(b, c.after))) {
                pending.emplace_back(c.before, c.after);
                continue;
            }
            if (!show) continue;
            ++result.total;
            if (limit && rows.size() == limit) {
                if (!bigger(c, rows.front())) continue;
                pop_heap(rows.begin(), rows.end(), bigger);
                rows.pop_back();
            }
            rows.push_back(c);
            if (limit) push_heap(rows.begin(), rows.end(), bigger);
        }
    }
    sort(rows.begin(), rows.end(), bigger);
    return result;
}

string scan_date(int64_t timestamp) {
    time_t when = timestamp;
    tm local{};
    char text[32];
    if (localtime_r(&when, &local) && strftime(text, sizeof text, "%Y-%m-%d %H:%M", &local)) return text;
    return "Unknown time";
}

void growth_report(const Tree& a, const Tree& b, unsigned limit, bool apparent, bool json,
                   ostream& out) {
    auto result = growth(a, b, limit, false);
    auto counts = [&](uint64_t was, uint64_t now) {
        out << "\"before_bytes\":" << was << ",\"after_bytes\":" << now << ",\"delta_bytes\":";
        if (now < was)
            out << '-' << was - now;
        else
            out << now - was;
    };
    auto was = a.nodes.front().size, now = b.nodes.front().size;
    if (json) out << '{';
    write_scope(b, json, out);
    if (json) {
        out << "\"root\":" << json_string(b.root) << ",\"mode\":\""
            << (apparent ? "apparent" : "allocated") << "\",\"before_time\":" << a.scanned_at
            << ",\"after_time\":" << b.scanned_at << ",\"before_skipped\":" << a.skipped
            << ",\"skipped\":" << b.skipped << ',';
        counts(was, now);
        out << ",\"count\":" << result.total << ",\"changes\":[";
    } else {
        out << clean(b.root) << "  ·  " << scan_date(a.scanned_at) << " → " << scan_date(b.scanned_at)
            << (apparent ? "  ·  apparent" : "  ·  on disk") << '\n'
            << bytes(was) << " → " << bytes(now) << "  ·  " << signed_size(was, now) << " net\n";
        if (a.skipped || b.skipped)
            out << "Read errors before/after " << a.skipped << "/" << b.skipped
                << ". Changes may reflect missing data.\n";
        if (result.rows.empty())
            out << "No file size changes found.\n";
        else
            out << "      Change        Before         After  Path\n";
    }
    bool first = true;
    for (auto& c : result.rows) {
        bool gone = c.after == missing;
        const auto& src = gone ? a : b;
        Id id = gone ? c.before : c.after;
        auto path = src.path(id);
        uint64_t before = c.before == missing ? 0 : a.nodes[c.before].size;
        uint64_t after = gone ? 0 : b.nodes[c.after].size;
        if (json) {
            if (!first) out << ',';
            out << "{\"path\":" << json_string(path) << ',';
            counts(before, after);
            out << ",\"status\":\""
                << (gone                  ? "removed"
                    : c.before == missing ? "new"
                                          : "changed")
                << "\"}";
        } else {
            out << pad(signed_size(before, after), 12, true) << "  "
                << pad(c.before == missing ? "new" : bytes(before), 12, true) << "  "
                << pad(gone ? "gone" : bytes(after), 12, true) << "  "
                << clean(path.substr(b.root.size() + (b.root != "/")))
                << (src.nodes[id].is_dir ? "/" : "") << '\n';
        }
        first = false;
    }
    if (json) out << "]}\n";
}
} // namespace ringlet
