#include "cleanup.hpp"
#include "inline_image.hpp"
#include "inspector.hpp"
#include "live.hpp"
#include "map.hpp"
#include "report.hpp"
#include "terminal.hpp"
#include "text.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <future>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <mutex>
#include <sys/statvfs.h>
#include <unordered_map>

namespace ringlet {
namespace {
using namespace std;
using Clock = chrono::steady_clock;
constexpr int ink = 255, quiet = 246, mint = 87, gold = 222, base = 234, panel = 236;

string at(int x, int y) { return "\033[" + to_string(y + 1) + ";" + to_string(x + 1) + "H"; }

struct Frame {
    Terminal& term;
    bool color;
    int w = 0, h = 0;
    vector<string> lines, last;
    struct Image {
        shared_ptr<const string> data;
        int x = 0, y = 0, rows = 0;
    };
    Image image, last_image;

    Frame(Terminal& terminal, bool colors) : term(terminal), color(colors) {}

    string style(int fg, int bg, bool bold) const {
        string s = bold ? "\033[0;1" : "\033[0";
        if (color)
            s += ";38;5;" + to_string(fg) + ";48;5;" + to_string(bg);
        else if (bg != base)
            s += ";7";
        return s + 'm';
    }
    void begin() {
        auto [cols, rows] = term.size();
        cols = min(cols, 600);
        rows = min(rows, 200);
        if (cols != w || rows != h) last.clear();
        w = cols;
        h = rows;
        image = {};
        lines.assign(h, style(ink, base, false) + "\033[2K");
    }
    void put(int x, int y, string_view s, int fg = ink, int bg = base, bool bold = false) {
        if (y < 0 || y >= h || x < 0 || x >= w) return;
        lines[y] += at(x, y) + style(fg, bg, bold) + fit(s, w - x);
    }
    void rule(int y) { put(1, y, repeat("─", w - 2), 239); }
    void flush() {
        string out;
        // Only line erasures intersecting the map invalidate its pixels.
        if (last_image.data && (!image.data || image.x != last_image.x || image.y != last_image.y ||
                                image.rows != last_image.rows))
            last.clear();
        bool paint = image.data != last_image.data;
        if (last.empty()) out = "\033[0m\033[2J";
        for (int y = 0; y < h; ++y) {
            if (!last.empty() && last[y] == lines[y]) continue;
            out += at(0, y) + lines[y];
            if (y >= image.y && y < image.y + image.rows) paint = true;
        }
        if (image.data && paint) out += at(image.x, image.y);
        if (!out.empty()) {
            out += "\033[0m";
            term.write(out);
        }
        // Write the immutable payload directly, without copying it into out.
        if (image.data && paint) term.write(*image.data);
        last_image = std::move(image);
        last = std::move(lines);
    }
};

string short_path(const string& path) {
    if (const char* home = getenv("HOME"); home && *home) {
        if (path == home) return "~";
        if (path.starts_with(string(home) + "/"))
            return "~" + clean(path.substr(string_view(home).size()));
    }
    return clean(path);
}

#include "progress.inc"

string fold(string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
bool printable(string_view key) {
    return !key.empty() && (key.size() == 1 || static_cast<unsigned char>(key[0]) >= 128);
}
void erase_char(string& s) {
    if (s.empty()) return;
    size_t i = s.size() - 1;
    while (i && (static_cast<unsigned char>(s[i]) & 0xc0) == 0x80) --i;
    s.resize(i);
}

enum class Page { list, help, stats, detail, command };
struct Browser {
    Frame f;
    Options o;
    ScanTimes& times;
    ProgressiveMap preview;
    Tree tree;
    Inspector tools;
    BasketCommand command;
    bool print_command = false;
    MapStyle style;
    Id hover = 0;
    uint64_t capacity = 0, available = 0;
    struct Crumb {
        int start, end;
        Id id;
    };
    vector<Crumb> crumbs;
    bool cleanup = false, size_order = false, oldest = false, older_only = false;
    vector<Suggestion> ranked;
    bool ranked_ready = false;
    unordered_map<Id, size_t> index;
    array<uint64_t, 5> buckets{};
    uint64_t review_bytes = 0, biggest = 0;
    Id jump = 0, return_to = 0;
    Id dir = 0;
    vector<Id> rows, visible;
    int pos = 0, offset = 0, split = 0, map_x = 0, map_y = 0;
    int scroll = 0, max_scroll = 0;
    bool largest = false, typing = false, rescan = true;
    Page page = Page::list;
    string query, notice, path;
    DiskMap map;
    bool expanded = false;
    int map_cols = 0, map_lines = 0;
    struct MapFrame {
        int rank;
        shared_ptr<const string> data;
    };
    vector<MapFrame> recent;
    Id largest_dir = 0;
    vector<Id> largest_rows;
    static constexpr int top = 4;

    Browser(Terminal& term, const Options& options, ScanTimes& metrics)
        : f(term, options.color), o(options), times(metrics), style(options.style),
          cleanup(!options.explore), expanded(options.expanded) {}
    int height() const {
        if (cleanup && page == Page::list) return f.h - rows_top() - (f.h >= 20 ? 6 : 4);
        return max(1, f.h - top - 3);
    }
    Id selected() const {
        if (tools.active()) return tools.selected() == missing ? 0 : tools.selected();
        return visible.empty() ? 0 : visible[pos];
    }

    void filter() {
        pos = offset = 0;
        if (!cleanup && query.empty()) {
            visible = rows;
            return;
        }
        visible.clear();
        auto needle = fold(query);
        buckets.fill(0);
        review_bytes = biggest = 0;
        for (Id id : rows) {
            if (cleanup) {
                const auto& s = ranked[index.at(id)];
                if (dismissed_path(tree, id, tools.dismissed)) continue;
                if (older_only && s.days < 90) continue;
                if (!needle.empty() &&
                    fold(tree.path(id) + " " + string(s.kind)).find(needle) == string::npos)
                    continue;
                auto amount = tree.nodes[id].size;
                review_bytes += amount;
                buckets[group(s)] += amount;
                biggest = max(biggest, amount);
            } else if (!needle.empty() && fold(string(tree.name(id))).find(needle) == string::npos)
                continue;
            visible.push_back(id);
        }
    }
    void visit(Id next, Id focus = 0) {
        hover = 0;
        dir = next;
        path = tree.path(dir);
        if (cleanup) {
            prepare_cleanup();
            rows.clear();
            for (auto& s : ranked) rows.push_back(s.id);
            if (size_order)
                stable_sort(rows.begin(), rows.end(),
                            [&](Id a, Id b) { return tree.nodes[a].size > tree.nodes[b].size; });
        } else {
            if (largest) {
                if (largest_rows.empty() || largest_dir != dir) {
                    largest_rows = contents(tree, dir, true, 200);
                    largest_dir = dir;
                }
                rows = largest_rows;
            } else {
                rows = contents(tree, dir);
            }
            if (oldest)
                stable_sort(rows.begin(), rows.end(), [&](Id a, Id b) {
                    auto left = tree.nodes[a].modified, right = tree.nodes[b].modified;
                    return left && (!right || left < right);
                });
        }
        query.clear();
        typing = false;
        filter();
        if (focus) {
            auto it = find(visible.begin(), visible.end(), focus);
            if (it != visible.end()) pos = int(it - visible.begin());
        }
        map = {};
        recent.clear();
    }
    bool refresh(const string& root) {
        vector<string> route;
        for (auto id = dir; id; id = tree.nodes[id].parent) route.emplace_back(tree.name(id));
        bool compare = tools.mode == Tool::changes;
        tools.before_scan(tree);
        ranked_ready = false;
        ranked.clear();
        index.clear();
        largest_rows.clear();
        Id focus = 0;
        const bool switching = !tools.previous.nodes.empty() && tools.previous.quick != o.scan.quick;
        if (!load(f, tree, tools.previous, root, o, style, times, focus, preview)) return false;
        tools.after_scan(tree);
        // Resolve initial paths in the live tree, even with a comparison snapshot.
        // Later scans relocate IDs, preserving any restorations made this session.
        if (!o.dismissed.empty()) {
            tools.dismissed = dismissed_ids(tree, o.dismissed);
            o.dismissed.clear();
        }
        if (switching) {
            // A partial folder could now include unreviewed files.
            tools.previous = {};
            tools.basket = {};
            compare = false;
            notice = "Full scan   ·   review basket and comparison reset";
        } else if (tree.quick)
            notice = "Quick scan   ·   partial totals   ·   F full scan";
        struct statvfs fs{};
        capacity = available = 0;
        if (!statvfs(root.c_str(), &fs)) {
            capacity = uint64_t(fs.f_blocks) * fs.f_frsize;
            available = uint64_t(fs.f_bavail) * fs.f_frsize;
        }
        Id id = 0;
        for (auto it = route.rbegin(); it != route.rend(); ++it) {
            const auto& n = tree.nodes[id];
            Id child = n.first;
            while (child < n.first + n.count && (!tree.nodes[child].is_dir || tree.name(child) != *it))
                ++child;
            if (child == n.first + n.count) break;
            id = child;
        }
        jump = return_to = 0;
        if (focus) {
            cleanup = largest = oldest = false;
            id = focus;
        }
        visit(id);
        if (compare && !focus) tools.open(Tool::changes, tree);
        if (!tools.previous.nodes.empty())
            notice = tree.quick ? "Quick scan   ·   5 Changes   ·   F full scan"
                                : "Rescanned   ·   5 Changes";
        rescan = false;
        return true;
    }
    string totals(Id id) const {
        auto& n = tree.nodes[id];
        return number(n.files) + " files  ·  " + number(n.dirs) + " folders";
    }
    int rows_top() const { return cleanup && f.h >= 20 ? 7 : 4; }
    int tab_width() const { return clamp((f.w - 24) / 7, 8, 12); }
    int tab_count() const {
        return f.w >= 64 && page == Page::list ? min(7, (f.w - 24) / tab_width()) : 0;
    }
    void header() {
        int count = tab_count();
        string brand = o.nerd_font ? "\uf0a0 " : "◉ ";
        f.put(2, 0, brand + (tree.quick ? "Quick" : "Ringlet"), tree.quick ? gold : mint, base, true);
        const char* labels[] = {"1 Cleanup", "2 Folders", "3 Largest", "4 Groups",
                                "5 Changes", "6 Basket",  "7 Dupes"};
        const char* compact[] = {"1 Clean", "2 Files",  "3 Large", "4 Group",
                                 "5 Delta", "6 Basket", " 7 Dupes"};
        int active = cleanup ? 1 : largest ? 3 : 2;
        if (tools.active()) {
            switch (tools.mode) {
            case Tool::dismissed:
                active = 1;
                break;
            case Tool::categories:
            case Tool::projects:
            case Tool::targets:
                active = 4;
                break;
            case Tool::changes:
                active = 5;
                break;
            case Tool::basket:
                active = 6;
                break;
            case Tool::duplicates:
            case Tool::copies:
                active = 7;
                break;
            default:
                active = 0;
            }
        }
        for (int i = 0; i < count; ++i) {
            bool on = active == i + 1;
            int step = tab_width();
            string label = step < 10 ? compact[i] : labels[i];
            if (step >= 11) label = " " + label;
            f.put(12 + step * i, 0, pad(label, step), on ? base : quiet, on ? mint : base, on);
        }
        string info = "Read only";
        if (tools.detecting())
            info = "Checking…";
        else if (tree.skipped)
            info = "e " + number(tree.skipped) + " errors";
        info = fit(info, f.w - 14 - tab_width() * count, true);
        f.put(f.w - width(info) - 2, 0, info, tree.skipped ? gold : quiet);
        string disk = capacity ? bytes(available) + " free / " + bytes(capacity) : "";
        string summary = bytes(tree.nodes[dir].size) + (o.scan.apparent ? " apparent" : " scanned");
        if (!tools.basket.ids.empty()) summary = bytes(tools.basket.total) + " in basket";
        if (tree.quick)
            summary += " · partial";
        else if (f.w >= 74 && !dir && tools.basket.ids.empty())
            summary = "100%   " + summary;
        if (f.w >= 106) summary += "   " + ScanTimes::display(times.scan);
        if (!disk.empty()) {
            if (f.w >= width(disk) + width(summary) + 22)
                summary += "   " + disk;
            else if (!tree.quick)
                summary = disk;
        }
        // Keep the size and the partial label together on narrow terminals.
        summary = fit(summary, f.w - (tree.quick ? 10 : 13), true);
        int room = f.w - width(summary) - 6;
        crumbs.clear();
        int x = 2;
        vector<Id> route;
        for (Id id = dir; id; id = tree.nodes[id].parent) route.push_back(id);
        route.push_back(0);
        vector<string> parts;
        int used = 0;
        for (auto id : route) {
            auto label = id ? clean(tree.name(id)) : short_path(tree.root);
            if (used && used + 3 + width(label) > room) break;
            parts.push_back(fit(label, room, true));
            used += width(parts.back()) + (used ? 3 : 0);
        }
        for (int i = int(parts.size()) - 1; i >= 0; --i) {
            if (x > 2) {
                f.put(x, 1, " › ", quiet);
                x += 3;
            }
            f.put(x, 1, parts[i], i ? mint : ink, base, true);
            crumbs.push_back({x, x + width(parts[i]), route[i]});
            x += width(parts[i]);
        }
        f.put(f.w - width(summary) - 2, 1, summary, quiet);
        f.rule(2);
    }

    static int group(const Suggestion& s) {
        if (s.kind == "Cache") return 0;
        if (s.kind == "Build output" || s.kind == "Build sets" || s.kind == "Dependencies" ||
            s.kind == "Environment")
            return 1;
        if (s.kind == "Large file") return 3;
        if (s.kind == "Project data") return 4;
        return 2;
    }
    void prepare_cleanup() {
        if (ranked_ready) return;
        ranked = suggestions(tree, time(nullptr));
        index.reserve(ranked.size());
        for (size_t i = 0; i < ranked.size(); ++i) {
            const auto& s = ranked[i];
            index.emplace(s.id, i);
        }
        ranked_ready = true;
    }
    string list_keys(string action, initializer_list<string_view> extra) const {
        if (typing) return "Enter accept   Esc cancel";
        // Keep marking, review, help and quit visible down to 40 columns.
        string keys = "Space mark  6 Basket";
        constexpr auto end = "  ? help  q quit"sv;
        int room = f.w - 4 - width(keys) - width(end);
        if (width(action) + 2 > room) action = "↵ open";
        int lead = width(action) + 2;
        if (lead <= room) {
            keys = action + "  " + keys;
            room -= lead;
        }
        for (auto hint : extra) {
            int cells = width(hint) + 2;
            if (cells > room) continue;
            keys += "  ";
            keys += hint;
            room -= cells;
        }
        keys += end;
        return keys;
    }
    void local_filter() {
        auto prompt = "\\ " + clean(query) + (typing ? "▏" : "   ·   Esc clears");
        f.put(2, f.h - 2, fit(prompt, f.w - 4), mint);
    }
    void dashboard() {
        split = 0;
        int start = rows_top();
        const int colors[] = {80, 111, 215, 182, 180};
        const char* labels[] = {"Caches", "Dev files", "Downloads", "Large files", "Project data"};
        if (start == 7) {
            // Each colored segment represents disjoint bytes in the review list.
            int x = 2;
            uint64_t running = 0;
            array<int, 5> groups = {0, 1, 2, 3, 4};
            stable_sort(groups.begin(), groups.end(),
                        [&](int a, int b) { return buckets[a] > buckets[b]; });
            for (int i : groups) {
                if (!buckets[i]) continue;
                running += buckets[i];
                int end = 2 + int(double(running) / review_bytes * (f.w - 4) + 0.5);
                f.put(x, 3, repeat("━", end - x), colors[i]);
                x = end;
            }
            x = 2;
            for (int i : groups) {
                if (!buckets[i]) continue;
                string label = string(labels[i]) + " " + bytes(buckets[i]);
                if (x + width(label) + 2 > f.w - 2) {
                    f.put(x, 4, "…", quiet);
                    break;
                }
                f.put(x, 4, "■", colors[i]);
                f.put(x + 2, 4, label, ink);
                x += 4 + width(label);
            }
            string summary = number(visible.size()) + " to review   " + bytes(review_bytes);
            if (!tools.dismissed.empty())
                summary += "   " + number(tools.dismissed.size()) + " dismissed (D)";
            string order = size_order ? "Sorted by size" : "Ranked by type, size and age";
            f.put(2, 5, fit(summary, f.w - 4), ink, base, true);
            if (width(summary) + width(order) + 6 <= f.w) f.put(f.w - width(order) - 2, 5, order, quiet);
        }
        int type = f.w >= 68 ? 15 : 0;
        int date = f.w >= 60 ? 12 : 0;
        int span = f.color && f.w >= 89 ? min(23, f.w / 6) : 0;
        int barX = f.w - 13 - span;
        int ageX = barX - date;
        int kindX = ageX - type;
        int heading = start - 1;
        f.put(5, heading,
              fit(string(older_only ? "90d+   " : "ITEM   ") + number(visible.empty() ? 0 : pos + 1) +
                      "/" + number(visible.size()),
                  kindX - 6),
              quiet);
        if (type) f.put(kindX, heading, "TYPE", quiet);
        if (date) f.put(ageX, heading, "MODIFIED", quiet);
        f.put(f.w - 6, heading, "SIZE", quiet);
        offset = clamp(offset, max(0, pos - height() + 1), pos);
        offset = min(offset, max(0, int(visible.size()) - height()));
        for (int k = 0; k < height() && k + offset < int(visible.size()); ++k) {
            int i = k + offset, y = start + k;
            auto id = visible[i];
            auto& n = tree.nodes[id];
            auto& s = ranked[index.at(id)];
            int accent = colors[group(s)];
            bool active = pos == i;
            int bg = active ? panel : base;
            if (active) f.put(1, y, string(f.w - 2, ' '), ink, bg);
            f.put(2, y, active ? "▶" : " ", mint, bg, true);
            string label = clean(tree.name(id));
            if (n.is_dir && n.parent &&
                (s.inspect_only || s.kind == "Dependencies" || s.kind == "Build output" ||
                 s.kind == "Environment" || label.starts_with(".")))
                label = clean(tree.name(n.parent)) + "/" + label;
            string prefix = marker(id);
            if (n.is_dir) label += "/";
            if (n.incomplete) label += " *";
            f.put(5, y, prefix + fit(label, kindX - 7 - width(prefix), true), active ? ink : 252, bg,
                  active);
            if (type) f.put(kindX, y, s.kind, accent, bg);
            if (date) f.put(ageX, y, age(s.days), active ? ink : quiet, bg);
            if (span) {
                int units = max(1, int(double(n.size) / biggest * span + 0.5));
                f.put(barX, y, repeat("━", span), 239, bg);
                f.put(barX, y, repeat("━", units), accent, bg);
            }
            f.put(f.w - 12, y, pad(bytes(n.size), 10, true), ink, bg, true);
        }
        int bottom = start + height();
        if (visible.empty()) {
            auto empty = ranked.empty()                 ? "No cleanup targets found"
                         : !older_only && query.empty() ? "All dismissed. Press D to restore."
                                                        : "No matches";
            f.put(2, start, empty, mint);
            if (ranked.empty() && height() > 2)
                f.put(2, start + 2,
                      tree.quick ? "Press F to scan all folders."
                                 : "Press 3 to inspect the largest files.",
                      quiet);
        }
        f.rule(bottom);
        if (auto id = selected()) {
            auto& s = ranked[index.at(id)];
            auto& n = tree.nodes[id];
            f.put(2, bottom + 1, fit(short_path(tree.path(id)), f.w - 4, true), colors[group(s)], base,
                  true);
            if (f.h >= 20) {
                auto detail =
                    (n.is_dir ? totals(id) : string(s.kind)) + "   ·   Modified " + age(s.days);
                if (s.inspect_only) detail += "   ·   Inspect only";
                if (n.incomplete) detail += "   ·   * Omissions";
                f.put(2, bottom + 2, fit(detail, f.w - 4), quiet);
                f.put(2, bottom + 3, fit(s.reason, f.w - 4), ink);
            }
        }
        if (typing || !query.empty())
            local_filter();
        else if (!notice.empty())
            f.put(2, f.h - 2, fit(notice, f.w - 4), gold);
        else if (f.h < 20 && selected())
            f.put(2, f.h - 2, fit(ranked[index.at(selected())].reason, f.w - 4), quiet);
        else if (selected() &&
                 (ranked[index.at(selected())].inspect_only || tree.nodes[selected()].incomplete))
            f.put(2, f.h - 2, "Open to review individual items", gold);
        f.put(2, f.h - 1,
              list_keys("↑↓ move  ↵ inspect",
                        {"d dismiss", "/ find", "s sort", older_only ? "o all" : "o 90d+",
                         o.graphics && o.color ? "z map" : "Tab views", "r scan"}),
              quiet);
    }

    bool draw_map() {
        split = 0;
#ifdef RINGLET_HAS_GRAPHICS
        if (!o.graphics || !o.color || largest || oldest || !query.empty() || typing ||
            !tree.nodes[dir].size || rows.empty())
            return false;
        double aspect = f.term.cell_aspect();
        int available = height() + 1;
        int cols = expanded ? f.w - 4 : min({f.w - 44, f.w * 55 / 100, int(available / aspect + .5)});
        if (cols < 26 || available < 12) return false;
        int lines = expanded ? available : min(available, int(cols * aspect + .5));
        if (lines < 9) return false;
        map_x = 2;
        map_y = 3 + (available - lines) / 2;
        // One logical column is ten points. Fit a Retina bitmap inside the
        // emulated cell rectangle and cap its dimensions in huge terminals.
        double w = cols * 10., h = lines * 10. / aspect;
        if (map.style != style || map.width != w || map.height != h || map_cols != cols ||
            map_lines != lines) {
            map_cols = cols;
            map_lines = lines;
            map.build(tree, dir, rows, w, h, style);
            recent.clear();
        }
        // Reversing direction is common. Retain at most four frames for this
        // folder and geometry, each below the 1 MiB inline protocol limit.
        auto hit = find_if(recent.begin(), recent.end(), [&](auto& frame) { return frame.rank == pos; });
        if (hit != recent.end()) {
            rotate(hit, hit + 1, recent.end());
        } else {
            auto drawing = map.draw(tree, selected(), pos);
            double scale = min(2., 2560. / max(w, h));
            string encoded;
            for (int tries = 0; tries < 3; ++tries) {
                encoded = inline_image(render_png(drawing, scale), cols, lines);
                if (!encoded.empty()) break;
                scale *= 0.7;
            }
            if (recent.size() == 4) recent.erase(recent.begin());
            recent.push_back({pos, make_shared<const string>(std::move(encoded))});
        }
        if (recent.back().data->empty()) return false;
        f.image = {recent.back().data, map_x, map_y, lines};
        if (!expanded) {
            split = cols + 4;
            for (int i = 3; i < f.h - 3; ++i) f.put(split, i, "│", 239);
        }
        return true;
#else
        return false;
#endif
    }
    string map_name() const {
        return style == MapStyle::treemap ? "Treemap"
               : style == MapStyle::flame ? "Flame graph"
                                          : "Sunburst";
    }
    void map_footer() {
        f.rule(f.h - 3);
        auto id = hover ? hover : selected();
        auto& n = tree.nodes[id];
        string stats = bytes(n.size) + "   " + percent(n.size, tree.nodes[dir].size);
        string lead = hover ? "Hover  " : marker(id);
        f.put(2, f.h - 2,
              lead + fit(short_path(tree.path(id)), f.w - width(stats) - 7 - width(lead), true),
              hover ? gold : swatch(pos), base, true);
        f.put(f.w - width(stats) - 2, f.h - 2, stats, ink, base, true);
        auto keys = list_keys(map_name() + "  m style  z list  ↵ open", {});
        f.put(2, f.h - 1, fit(notice.empty() ? keys : notice, f.w - 4), quiet);
    }
    bool marked(Id id) const {
        return find(tools.basket.ids.begin(), tools.basket.ids.end(), id) != tools.basket.ids.end();
    }
    string marker(Id id) const {
        string prefix;
        if (marked(id))
            prefix = "✓ ";
        else if (find(tools.bookmarks.begin(), tools.bookmarks.end(), id) != tools.bookmarks.end())
            prefix = "★ ";
        else if (tree.name(id).starts_with(".") && tree.nodes[id].size >= 256ULL * 1024 * 1024)
            prefix = "◆ ";
        if (o.nerd_font) prefix += nerd_icon(tree.name(id), tree.nodes[id].is_dir);
        return prefix;
    }
    int tool_height() const { return max(1, f.h - 10); }
    void tools_page() {
        split = 0;
        auto& p = tools;
        auto mode = p.mode;
        string right = fit(p.summary, f.w - width(p.title) - 7, mode != Tool::changes);
        f.put(2, 3, p.title, mint, base, true);
        f.put(f.w - width(right) - 2, 3, right, ink);
        string hint = "Select a group to inspect its items";
        if (mode == Tool::categories)
            hint = "Enter groups by project   ·   P shows all projects";
        else if (mode == Tool::projects)
            hint = "Enter shows individual items and sizes";
        else if (mode == Tool::changes) {
            if (p.previous.nodes.empty())
                hint = "Compare scans by path or use --compare with a saved snapshot";
            else {
                hint = p.showing_growth() ? "+ all changes" : "+ what grew";
                if (p.previous.skipped || tree.skipped) hint += "   ·   Read errors may affect changes";
                hint +=
                    "   ·   " + scan_date(p.previous.scanned_at) + " → " + scan_date(tree.scanned_at);
            }
        } else if (mode == Tool::basket) {
            if (!capacity || o.scan.apparent || o.scan.cross_mounts)
                hint = "Selected sizes only. Actual free space may differ.";
            else
                hint = bytes(available) + " free now   →   up to " +
                       bytes(available + min(capacity - min(capacity, available), p.basket.total)) +
                       " free   ·   shared blocks may remain";
        } else if (mode == Tool::find)
            hint = "/ " + clean(p.query) + (p.typing ? "▏" : "");
        else if (mode == Tool::duplicates || mode == Tool::copies)
            hint = "Exact matches   ·   shared blocks may limit savings   ·   keep a copy";
        else if (mode == Tool::targets)
            hint = "Review each item before acting";
        else if (mode == Tool::bookmarks)
            hint = "Session only   ·   b toggles a bookmark";
        else if (mode == Tool::dismissed)
            hint = "Hidden from Cleanup and Groups for this session. Files are unchanged.";
        f.put(2, 4, fit(hint, f.w - 4), mode == Tool::find ? mint : quiet);
        f.rule(5);
        int h = tool_height();
        p.offset = clamp(p.offset, max(0, p.cursor - h + 1), p.cursor);
        p.offset = min(p.offset, max(0, int(p.rows.size()) - h));
        int note = f.w >= 72 ? 16 : 0;
        for (int k = 0; k < h && k + p.offset < int(p.rows.size()); ++k) {
            int i = p.offset + k, y = 6 + k;
            auto& row = p.rows[i];
            int bg = i == p.cursor ? panel : base;
            if (i == p.cursor) f.put(1, y, string(f.w - 2, ' '), ink, bg);
            f.put(2, y, i == p.cursor ? "▶" : " ", mint, bg);
            string label = row.label;
            if (row.id != missing) {
                if (label.empty()) {
                    label = short_path(tree.path(row.id)) + (tree.nodes[row.id].is_dir ? "/" : "");
                    if (tree.nodes[row.id].incomplete) label += " *";
                }
                label = marker(row.id) + label;
            }
            int size_x = f.w - 15;
            f.put(5, y, fit(label, size_x - note - 6, true), i == p.cursor ? ink : 252, bg,
                  i == p.cursor);
            if (note) f.put(size_x - note, y, fit(row.note, note - 1), quiet, bg);
            uint64_t amount = mode == Tool::find ? tree.nodes[row.id].size : row.size;
            string value = bytes(amount);
            if (mode == Tool::changes && amount) value = (row.decrease ? "−" : "+") + value;
            f.put(size_x, y, pad(value, 13, true),
                  mode == Tool::changes && !row.decrease && amount ? gold : mint, bg, true);
        }
        if (p.rows.empty()) f.put(2, 6, fit(p.empty, f.w - 4), quiet);
        f.rule(f.h - 4);
        string detail, extra;
        if (auto id = selected()) {
            detail = short_path(tree.path(id));
            extra = tree.nodes[id].is_dir ? totals(id)
                                          : number(tree.nodes[id].size) +
                                                (o.scan.apparent ? " apparent bytes" : " bytes on disk");
            if (mode == Tool::targets) extra = p.rows[p.cursor].reason;
        } else if (mode == Tool::changes)
            extra = "Net sizes. Omissions and hard links can affect changes.";
        else if (mode == Tool::duplicates && tools.detecting())
            extra = "Other views remain available during the check.";
        if (!notice.empty()) detail = notice;
        f.put(2, f.h - 3, fit(detail, f.w - 4, true), notice.empty() ? ink : gold);
        f.put(2, f.h - 2, fit(extra, f.w - 4), quiet);
        auto keys =
            mode == Tool::basket ? "c preview delete command   Esc back   Space unmark   y copy path"
            : mode == Tool::dismissed ? "d restore   Esc back   ↵ inspect   1 Cleanup   ? help"
            : p.typing                ? "Enter accept   Esc cancel   size>1GB   age>180d   ext:zip"
            : p.detecting() ? "x cancel check   Esc back   1 Cleanup   ? help"
                            : "↵ open   Esc back   Space basket   b bookmark   y copy path   ? help";
        f.put(2, f.h - 1, fit(keys, f.w - 4), quiet);
    }

    void open_item(Id id) {
        if (!id || id == missing) return;
        bool folder = tree.nodes[id].is_dir;
        Id parent = folder ? id : tree.nodes[id].parent;
        cleanup = oldest = largest = expanded = false;
        jump = return_to = 0;
        visit(parent, folder ? 0 : id);
    }

    void tool_key(const Event& event) {
        auto& p = tools;
        auto& k = event.key;
        if (p.typing) {
            if (k == "enter")
                p.typing = false;
            else if (k == "esc")
                p.close();
            else if (k == "backspace") {
                erase_char(p.query);
                p.update_query(tree);
            } else if (printable(k) && p.query.size() < 256) {
                p.query += k;
                p.update_query(tree);
            }
            return;
        }
        if (k == "esc" || k == "left" || k == "h" || k == "backspace" || k == "rightclick" || k == "q") {
            p.back(tree);
            return;
        }
        if (k == "click") {
            int row = event.y - 6;
            if (row < 0 || row >= tool_height() || row + p.offset >= int(p.rows.size())) return;
            if (p.cursor != p.offset + row) {
                p.cursor = p.offset + row;
                return;
            }
        } else if (k != "enter" && k != "l" && k != "right")
            return;
        if (!p.descend(tree) && selected()) {
            auto id = selected();
            open_item(id);
            p.return_dir = dir;
        }
    }

    bool shortcuts(const Event& event, string k) {
        if (k == "click" && event.y == 1) {
            for (auto& c : crumbs)
                if (event.x >= c.start && event.x < c.end) {
                    tools.close();
                    cleanup = largest = oldest = false;
                    jump = return_to = 0;
                    visit(c.id);
                    break;
                }
            return true;
        }
        if (k == "4" || k == "5" || k == "6" || k == "7" || k == "B" || k == "D" || k == "P" ||
            k == "/") {
            tools.open(k == "4"   ? Tool::categories
                       : k == "5" ? Tool::changes
                       : k == "6" ? Tool::basket
                       : k == "7" ? Tool::duplicates
                       : k == "B" ? Tool::bookmarks
                       : k == "D" ? Tool::dismissed
                       : k == "P" ? Tool::projects
                                  : Tool::find,
                       tree);
            return true;
        }
        if (k == "+" && tools.active() && tools.mode == Tool::changes) {
            tools.toggle_growth(tree);
            return true;
        }
        if (k == "d") {
            bool restore = tools.active() && tools.mode == Tool::dismissed;
            if (!restore && (tools.active() || !cleanup)) return true;
            auto id = restore ? tools.selected() : selected();
            if (id == missing || (!restore && !id)) return true;
            tools.toggle_dismissed(tree, id);
            if (cleanup) {
                int prior = pos, prior_offset = offset;
                filter();
                pos = min(prior, max(0, int(visible.size()) - 1));
                offset = min(prior_offset, pos);
            }
            notice = restore ? "Restored to Cleanup" : "Dismissed for this session   ·   D to restore";
            return true;
        }
        if (k == "c" && tools.active() && tools.mode == Tool::basket) {
            command = basket_command(tree, tools.basket);
            if (command.error.empty())
                show(Page::command);
            else
                notice = command.error;
            return true;
        }
        if (k == "x" && tools.detecting()) {
            tools.cancel_duplicates();
            notice = "Duplicate check canceled";
            return true;
        }
        if (k == " " || k == "y" || k == "b") {
            auto id = selected();
            if (!id) {
                notice = "Open a group and select an item first";
                return true;
            }
            if (k == "y") {
                auto name = tree.path(id);
                if (clean(name) != name)
                    notice = "Path has control or invalid characters";
                else {
                    f.term.write(clipboard_sequence(name));
                    notice = "Path sent to terminal clipboard (OSC 52)";
                }
            } else if (k == " ") {
                if (!tools.basket.toggle(tree, id))
                    notice = "Already included by a parent folder";
                else
                    notice = bytes(tools.basket.total) + " in basket   ·   6 review";
                if (tools.mode == Tool::basket) tools.refresh_list(tree);
            } else {
                if (erase(tools.bookmarks, id))
                    notice = "Bookmark removed";
                else {
                    tools.bookmarks.push_back(id);
                    notice = "Bookmarked   ·   B lists bookmarks";
                }
                if (tools.mode == Tool::bookmarks) tools.refresh_list(tree);
            }
            return true;
        }
        if (k == "?") {
            show(Page::help);
            return true;
        }
        if (k == "e") {
            show(Page::stats);
            return true;
        }
        if (k == "i" && selected()) {
            show(Page::detail);
            return true;
        }
        if (k == "r") {
            rescan = true;
            return true;
        }
        if (k == "1" || k == "2" || k == "3" || k == "f" || k == "z" || k == "m") {
            tools.close();
            return false;
        }
        if (tools.active()) {
            tool_key(event);
            return true;
        }
        return false;
    }

    void listing() {
        if (tools.active()) return tools_page();
        if (cleanup) return dashboard();
        bool graphic = draw_map();
        if (graphic && expanded) return map_footer();
        if (!graphic && expanded) {
            expanded = false;
            notice = "Map unavailable here. Showing folder sizes.";
        }
        int x = split + 2;
        string heading = largest ? "TOP FILES" : "CONTENTS";
        if (oldest) heading = "OLDEST";
        if (!query.empty() || typing) heading = "MATCHES";
        auto counter = number(visible.empty() ? 0 : pos + 1) + "/" + number(visible.size());
        f.put(x, 3, fit(heading + "  " + counter, f.w - x - 19), quiet);
        f.put(f.w - (oldest ? 22 : 18), 3, oldest ? "MODIFIED" : "SHARE", quiet);
        f.put(f.w - 6, 3, "SIZE", quiet);
        if (visible.empty()) f.put(x, top + 1, rows.empty() ? "Nothing to show" : "No matches", quiet);
        offset = clamp(offset, max(0, pos - height() + 1), pos);
        offset = min(offset, max(0, int(visible.size()) - height()));
        for (int k = 0; k < height() && k + offset < int(visible.size()); ++k) {
            int i = offset + k, y = top + k;
            auto id = visible[i];
            auto& n = tree.nodes[id];
            bool active = i == pos;
            int bg = active ? panel : base, accent = swatch(i);
            if (active) f.put(x - 1, y, string(f.w - x, ' '), ink, bg);
            f.put(x, y, active ? "▸" : " ", ink, bg, true);
            f.put(x + 2, y, "▎", accent, bg, true);
            int room = f.w - x - (oldest ? 27 : 23);
            if (!split && room > 30) {
                int span = min(20, room / 3);
                room -= span + 2;
                f.put(x + room + 5, y, bar(n.size, tree.nodes[dir].size, span), accent, bg);
            }
            auto label = marker(id) + clean(tree.name(id));
            f.put(x + 4, y, fit(label, room - (n.is_dir ? 1 : 0)) + (n.is_dir ? "/" : ""), ink, bg,
                  n.is_dir);
            if (oldest)
                f.put(
                    f.w - 23, y,
                    pad(age(n.modified > 0 ? max<int64_t>(0, (time(nullptr) - n.modified) / 86400) : -1),
                        10, true),
                    active ? accent : quiet, bg);
            else
                f.put(f.w - 19, y, pad(percent(n.size, tree.nodes[dir].size), 6, true),
                      active ? accent : quiet, bg);
            f.put(f.w - 12, y, pad(bytes(n.size), 10, true), active ? accent : ink, bg, active);
        }
        f.rule(f.h - 3);
        if (typing || !query.empty())
            local_filter();
        else if (!notice.empty())
            f.put(2, f.h - 2, fit(notice, f.w - 4), gold);
        else if (auto id = hover ? hover : selected()) {
            auto& n = tree.nodes[id];
            int shade = swatch(pos);
            string label = largest || hover ? short_path(tree.path(id)) : clean(tree.name(id));
            string detail = n.is_dir ? totals(id) : number(n.size) + " bytes";
            if (f.w > 78 && n.modified > 0)
                detail += "  ·  Modified " + age(max<int64_t>(0, (time(nullptr) - n.modified) / 86400));
            if (n.incomplete) detail += "  ·  omissions";
            int room = f.w - width(detail) - 6;
            if (hover) {
                detail = bytes(n.size);
                room = f.w - width(detail) - 6;
                f.put(2, f.h - 2, "Hover  " + fit(label, room - 7, true), gold, base, true);
            } else
                f.put(2, f.h - 2, fit(label, room, true), shade, base, true);
            f.put(f.w - width(detail) - 2, f.h - 2, detail, quiet);
        }
        auto keys = graphic ? list_keys(map_name() + "  m style  z expand  ↵ open", {})
                            : list_keys("↑↓ move  → open  ← up",
                                        {"/ find", oldest ? "s size" : "s oldest", "1 cleanup"});
        f.put(2, f.h - 1, keys, quiet);
    }
    void show(Page next) {
        if (next == Page::detail && !(tools.active() && tools.mode == Tool::targets)) prepare_cleanup();
        if (page == Page::command) command = {};
        page = next;
        scroll = 0;
        notice.clear();
    }

    void overlay() {
        string title, footer = "↑↓ scroll    Esc back";
        vector<string> lines;
        auto field = [&](string label, string value) { lines.push_back(pad(label, 17) + value); };
        auto wrap = [&](string_view s) { wrap_lines(lines, s, f.w - 5); };
        if (page == Page::command) {
            title = "DELETE COMMAND";
            auto count = tools.basket.ids.size();
            auto summary =
                number(count) + (count == 1 ? " item" : " items") + "   " + bytes(tools.basket.total);
            if (width(summary) + width(title) + 6 <= f.w)
                f.put(f.w - width(summary) - 2, 3, summary, ink);
            footer = "y copy   p print & exit   Esc back";
            wrap("Preview only. Running this command permanently deletes the selected items.");
            if (command.folders) {
                wrap(command.partial
                         ? "Folders may include items omitted by this scan. All contents are targeted."
                         : "Folders include all contents, even files added after the scan.");
            }
            lines.emplace_back();
            wrap(command.text);
        } else if (page == Page::help) {
            title = "KEYS";
            field("1  2  3", "Cleanup / folders / largest");
            field("4  P", "Group by category / group by project");
            field("5  r", "Space changes / rescan for a new comparison");
            field("+ in Changes", "Rank increases across the scan / show all changes");
            field("Space  6", "Toggle item / review basket");
            field("d  D", "Dismiss in Cleanup / see dismissed items. d restores");
            field("6 then c", "Preview delete command. y copies, p prints and exits");
            field("7  x", "Read files to check for duplicates / cancel check");
            field("b  B", "Toggle bookmark / see session bookmarks");
            field("y", "Send selected path to clipboard via OSC 52");
            field("Tab", "Switch primary view");
            field("N", "Toggle Nerd Font icons");
            if (tree.quick) field("F", "Full scan of this root. Clears the basket and comparison");
            if (o.graphics && o.color) field("m", "Sunburst / treemap / flame graph");
            if (o.graphics && o.color) field("z", "Expand the map or restore the list");
            field("o", "Toggle 90+ days since modification");
            field("s", "Size or priority in Cleanup, oldest or size elsewhere");
            field("↑↓  j k", "Select an item");
            field("→  l  Enter", "Open folder or file details");
            field("←  h  Backspace", "Go up a folder");
            field("g  G", "First / last row");
            field("/", "Search entire scan. Try ext:zip size>1GB age>180d");
            field("\\", "Filter names in this list");
            field("Esc", "Clear filter or go back");
            field("f", "Toggle 200 largest files");
            field("i", "Show path and sizes");
            field("e", "Scan details and omissions");
            field("◆", "Hidden item of at least 256 MiB");
            field("q", "Quit or close this page");
            if (o.mouse)
                wrap("Click a row or map label to select it. Click again to open. Right click goes up.");
            lines.emplace_back();
            wrap("Ringlet is read-only. It never moves, modifies or deletes files.");
            wrap("Cleanup ranks bytes by type and time since modification. A large or old file may "
                 "still be important. * means there were omissions.");
            if (o.graphics && o.color)
                wrap("The center shows the selection. Inner arcs show children and outer arcs show "
                     "deeper levels.");
        } else if (page == Page::stats) {
            title = "SCAN DETAILS";
            wrap(clean(tree.root));
            if (capacity) field("Volume", bytes(available) + " available / " + bytes(capacity));
            field("Total", bytes(tree.nodes[0].size) + (o.scan.apparent ? " apparent" : " on disk"));
            field("Progress", tree.quick ? "100% complete (quick scope)" : "100% complete");
            field("First result", ScanTimes::display(times.first));
            field("Scan time", ScanTimes::display(times.scan));
            field("Readers",
                  to_string(times.readers) +
                      (o.scan.jobs ? " fixed" : " auto   ·   " + to_string(times.peak) + " peak"));
            if (times.images)
                field("First live map", ScanTimes::display(times.first_map) + "   ·   " +
                                            to_string(times.images) + " frames");
            if (tree.quick) field("Quick omissions", number(tree.pruned) + " outside scope");
            field("Read errors", number(tree.skipped));
            field("Symlinks", number(tree.links));
            field("Hard links", number(tree.duplicates));
            field("Special files", number(tree.special));
            field("Mounts skipped", number(tree.mounts));
            field("Excluded", number(tree.excluded));
            for (auto& e : tree.errors) wrap(clean(e));
        } else if (page == Page::detail) {
            title = "ITEM DETAILS";
            auto id = selected();
            auto& n = tree.nodes[id];
            wrap(clean(tree.path(id)));
            lines.emplace_back();
            field("Type", n.is_dir ? "Folder" : "File");
            field(o.scan.apparent ? "Apparent" : "On disk", number(n.size) + " bytes");
            field("Share", percent(n.size, tree.nodes[tools.active() ? 0 : dir].size));
            if (n.is_dir) wrap(totals(id));
            if (n.modified > 0)
                field("Modified", age(max<int64_t>(0, (time(nullptr) - n.modified) / 86400)));
            if (tools.active() && tools.mode == Tool::targets) {
                auto& row = tools.rows[tools.cursor];
                field("Category", row.note);
                wrap(string(row.reason));
            } else if (index.count(id)) {
                auto& target = ranked[index.at(id)];
                field("Category", string(target.kind));
                wrap(string(target.reason));
            }
            if (n.incomplete) wrap("This folder contains omitted items. See scan details (e).");
        }
        f.put(2, 3, title, mint, base, true);
        max_scroll = max(0, int(lines.size()) - (height() - 1));
        scroll = clamp(scroll, 0, max_scroll);
        for (int i = 0; i < height() - 1 && i + scroll < int(lines.size()); ++i)
            f.put(2, top + 1 + i, lines[i + scroll]);
        f.rule(f.h - 3);
        if (page == Page::command && !notice.empty())
            f.put(2, f.h - 2, notice, gold);
        else if (max_scroll)
            f.put(2, f.h - 2, "Scroll  " + to_string(scroll + 1) + " / " + to_string(max_scroll + 1),
                  quiet);
        f.put(2, f.h - 1, footer, quiet);
    }
    void handle_page(const string& k) {
        if (page == Page::command && (k == "y" || k == "p")) {
            // Paths can change while the preview is open. Export the exact
            // preview or return to the basket without sending any part of it.
            auto checked = basket_command(tree, tools.basket);
            if (!checked.error.empty() || checked.text != command.text) {
                show(Page::list);
                notice = checked.error.empty() ? "Basket changed. Preview again." : checked.error;
            } else if (k == "p") {
                print_command = true;
            } else {
                f.term.write(clipboard_sequence(command.text));
                notice = "Copy requested via OSC 52. If blocked, press p to print and exit.";
            }
            return;
        }
        if (k == "esc" || k == "rightclick" || k == "q") {
            show(Page::list);
            return;
        }
        if (k == "down" || k == "wheeldown")
            ++scroll;
        else if (k == "up" || k == "wheelup")
            --scroll;
        else if (k == "pagedown")
            scroll += height() - 1;
        else if (k == "pageup")
            scroll -= height() - 1;
        else if (k == "enter" || k == "?" || k == "left" || k == "backspace")
            show(Page::list);
        else if (k == "j")
            ++scroll;
        else if (k == "k")
            --scroll;
    }

    bool move_selection(string_view k) {
        auto& pos = tools.active() ? tools.cursor : this->pos;
        int end = max(0, int(tools.active() ? tools.rows.size() : visible.size()) - 1);
        int step = tools.active() ? tool_height() : height();
        hover = 0;
        if (k == "up" || k == "k" || k == "wheelup")
            pos = max(0, pos - 1);
        else if (k == "down" || k == "j" || k == "wheeldown")
            pos = min(end, pos + 1);
        else if (k == "pageup")
            pos = max(0, pos - step);
        else if (k == "pagedown")
            pos = min(end, pos + step);
        else if (k == "home" || k == "g")
            pos = 0;
        else if (k == "end" || k == "G")
            pos = end;
        else
            return false;
        notice.clear();
        return true;
    }

    void key(const Event& event) {
        auto k = event.key;
        if (page != Page::list) {
            handle_page(k);
            return;
        }
        if (k == "hover") {
            if (!tools.active() && !typing && !cleanup && (expanded || split) && map_cols && map_lines)
                hover =
                    map.node_at((event.x - map_x + 0.5) / map_cols, (event.y - map_y + 0.5) / map_lines);
            return;
        }
        hover = 0;
        notice.clear();
        if (tools.active() && tools.typing) {
            tool_key(event);
            return;
        }
        if (typing) {
            if (k == "enter")
                typing = false;
            else if (k == "esc") {
                typing = false;
                query.clear();
                filter();
            } else if (k == "backspace") {
                erase_char(query);
                filter();
            } else if (printable(k) && query.size() < 256) {
                query += k;
                filter();
            }
            return;
        }
        if (k == "N") {
            o.nerd_font = !o.nerd_font;
            notice = o.nerd_font ? "Nerd Font on" : "Nerd Font off";
            return;
        }
        if (k == "F" && tree.quick) {
            o.scan.quick = false;
            rescan = true;
            return;
        }
        if (k == "click" && event.y == 0 && event.x >= 12 && event.x < 12 + tab_count() * tab_width())
            k = to_string(1 + (event.x - 12) / tab_width());
        if (k == "tab") k = cleanup ? "2" : largest ? "1" : "3";
        if (shortcuts(event, k)) return;
        if (k == "m") {
            if (!o.graphics || !o.color) {
                notice = "Maps require a graphics terminal and color";
                return;
            }
            style = next_style(style);
            if (cleanup || largest || oldest || !query.empty()) {
                cleanup = largest = oldest = false;
                visit(dir);
                expanded = true;
            }
            return;
        }
        if (k == "z" && o.graphics && o.color) {
            if (cleanup || largest || oldest || !query.empty()) {
                cleanup = largest = oldest = false;
                visit(dir);
            }
            expanded = !expanded;
            return;
        }
        if (expanded && k == "esc") {
            expanded = false;
            return;
        }
        if (k == "1" || k == "2" || k == "3" || k == "f") {
            expanded = false;
            oldest = false;
            bool files = k == "3" || (k == "f" && !largest);
            cleanup = k == "1";
            largest = files;
            jump = return_to = 0;
            visit(cleanup ? 0 : dir);
            return;
        }
        if (k == "click") {
            int row = -1;
            if (expanded || (split && event.x < split)) {
                auto x = (event.x - map_x + 0.5) / map_cols, y = (event.y - map_y + 0.5) / map_lines;
                row = map.hit(x, y);
                auto target = map.node_at(x, y);
                if (target && row == pos && target != selected() && tree.nodes[target].is_dir) {
                    visit(target);
                    return;
                }
            } else if (event.y >= rows_top() && event.y < rows_top() + height())
                row = offset + event.y - rows_top();
            if (row < 0 || row >= int(visible.size())) return;
            if (row != pos) {
                pos = row;
                return;
            }
            k = "enter";
        }
        if (k == "\\")
            typing = true;
        else if (k == "o" && cleanup) {
            older_only = !older_only;
            filter();
        } else if (k == "s") {
            if (cleanup)
                size_order = !size_order;
            else
                oldest = !oldest;
            visit(dir);
        } else if (k == "esc" || k == "left" || k == "h" || k == "backspace" || k == "rightclick") {
            if (!query.empty()) {
                query.clear();
                filter();
            } else if (tools.return_dir == dir) {
                tools.return_dir = missing;
            } else if (largest) {
                largest = false;
                visit(dir);
            } else if (return_to && dir == jump) {
                cleanup = true;
                expanded = false;
                oldest = false;
                visit(0, return_to);
                jump = return_to = 0;
            } else if (dir)
                visit(tree.nodes[dir].parent, dir);
            else
                notice = "At the scan root.";
        } else if (k == "enter" || k == "right" || k == "l") {
            if (auto id = selected()) {
                if (cleanup && (tree.nodes[id].is_dir || k == "right" || k == "l")) {
                    cleanup = false;
                    return_to = id;
                    jump = tree.nodes[id].is_dir ? id : tree.nodes[id].parent;
                    visit(jump, id);
                } else if (tree.nodes[id].is_dir)
                    visit(id);
                else if (largest) {
                    largest = false;
                    visit(tree.nodes[id].parent, id);
                } else
                    show(Page::detail);
            }
        }
    }

    int run(const string& root) {
        Event e;
        while (true) {
            if (rescan && !refresh(root)) return 130;
            tools.poll(tree);
            f.begin();
            bool small = f.w < 40 || f.h < 12;
            if (small)
                f.put(0, 0, "Resize to 40×12 or larger. q quits.");
            else {
                header();
                if (page == Page::list)
                    listing();
                else
                    overlay();
            }
            f.flush();
            if (!small) times.result();
            while (e.key.empty()) {
                if (tools.pending()) {
                    e = f.term.read(tools.detecting() ? 40 : 10);
                    break;
                }
                e = f.term.read(1000);
            }
            if (e.key.empty()) continue;
            if (!small && page == Page::list && !typing && !tools.typing && move_selection(e.key)) {
                // Apply queued motion in order, including reversals at the
                // ends of a list. Draw once and retain the next command.
                for (int i = 1; i < 256; ++i) {
                    e = f.term.read(0);
                    if (e.key.empty() || !move_selection(e.key)) break;
                    e = {};
                }
                continue;
            }
            if (e.key == "quit" ||
                (e.key == "q" && (small || (page == Page::list && !typing && !tools.active()))))
                return 0;
            if (e.key == "redraw")
                f.last.clear();
            else if (!small)
                key(e);
            if (print_command) return 0;
            e = {};
        }
    }
};
} // namespace

int browse(const string& root, const Options& o, Tree baseline) {
    ScanTimes times;
    int status;
    string output;
    {
        Terminal term(o.mouse);
        Browser browser(term, o, times);
        if (!baseline.nodes.empty()) {
            browser.tree = std::move(baseline);
            browser.tools.mode = Tool::changes;
        }
        status = browser.run(root);
        if (browser.print_command) output = std::move(browser.command.text);
    }
    // The alternate screen has been restored. Emit plain text, never shell input.
    if (!output.empty() && !(cout << output << '\n').flush()) return 1;
    if (o.timings && status == 0) times.print();
    return status;
}
} // namespace ringlet
