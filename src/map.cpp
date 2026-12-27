#include "map.hpp"
#include "report.hpp"
#include "text.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace ringlet {
using namespace std;

namespace {
constexpr double pi = numbers::pi;
constexpr double tau = 2 * pi;
constexpr RGB palette[] = {0x4de1bf, 0x65b8ff, 0xb09afb, 0xf491c0, 0xffaa72,
                           0xecd47d, 0xa7d88a, 0x8ad5ea, 0x8994a7};
RGB branch(int rank) {
    return palette[rank < 0 ? size(palette) - 1 : min(size_t(rank), size(palette) - 1)];
}
RGB mix(RGB a, RGB b, double part) {
    RGB rgb = 0;
    for (int i : {0, 8, 16}) rgb |= RGB(((a >> i) & 255) * (1 - part) + ((b >> i) & 255) * part) << i;
    return rgb;
}
} // namespace
int swatch(size_t rank) {
    constexpr int keys[] = {79, 75, 141, 211, 215, 186, 150, 117, 245};
    return keys[min(rank, size(keys) - 1)];
}

void DiskMap::build(const Tree& t, Id folder, const vector<Id>& rows, double w, double h,
                    MapStyle mode) {
    *this = {};
    style = mode;
    width = w;
    height = h;
    dir = folder;
    if (min(w, h) < 100 || !t.nodes[dir].size || rows.empty()) return;
    if (style == MapStyle::treemap) return treemap(t, rows);
    if (style == MapStyle::flame) return flame(t, rows);
    radius = min(w, h) * 0.485;
    gutter = w / 2 - radius;
    const double hole = max(58., radius * .34);
    const int limit = clamp(int((radius - hole) / 27), 2, 6);
    int levels = 1;
    // Stop at the visible resolution. A muted arc combines siblings too narrow
    // for an individual stroke, without inventing extra depth for leaves.
    auto split = [&](auto&& self, Id parent, const vector<Id>& children, double begin, double end,
                     int depth, int row) -> void {
        double cursor = begin;
        levels = max(levels, depth + 1);
        for (size_t i = 0; i < children.size(); ++i) {
            auto child = children[i];
            const auto& node = t.nodes[child];
            double next = cursor + (end - begin) * (double(node.size) / t.nodes[parent].size);
            if ((next - cursor) * radius < 1.7) break;
            int owner = depth ? row : int(i);
            arcs.push_back({child, owner, depth, int(i % 3), cursor, next});
            if (depth + 1 < limit && node.count && (next - cursor) * radius > 5) {
                auto nested = contents(t, child, false, unsigned((next - cursor) * radius / 1.7) + 1);
                self(self, child, nested, cursor, next, depth + 1, owner);
            }
            cursor = next;
        }
        if ((end - cursor) * radius > 1) arcs.push_back({0, row, depth, 0, cursor, end});
    };
    split(split, dir, rows, 0, tau, 0, -1);
    radii.push_back(hole);
    // Give the labelled inner ring a little extra room.
    for (int i = 1; i <= levels; ++i)
        radii.push_back(hole + (radius - hole) * (i + 0.5) / (levels + 0.5));

    if (gutter < 115) return;
    // Rank by size before choosing labels, then spread them vertically in
    // angular order to avoid overlaps even when several slices are adjacent.
    for (int side : {-1, 1}) {
        vector<Callout> column;
        int capacity = min(10, int((h - 12) / 48));
        for (size_t i = 0; i < arcs.size() && int(column.size()) < capacity; ++i) {
            auto& a = arcs[i];
            if (a.depth || !a.id) continue;
            double angle = (a.start + a.end) / 2;
            if ((sin(angle) > 0 ? 1 : -1) == side) column.push_back({i, -cos(angle) * radius, side});
        }
        sort(column.begin(), column.end(), [](auto& a, auto& b) { return a.y < b.y; });
        double cursor = -h / 2 + 25;
        for (auto& item : column) {
            item.y = max(cursor, item.y);
            cursor = item.y + 48;
        }
        cursor = h / 2 - 25;
        for (auto it = column.rbegin(); it != column.rend(); ++it) {
            it->y = min(cursor, it->y);
            cursor = it->y - 48;
        }
        labels.insert(labels.end(), column.begin(), column.end());
    }
}

void DiskMap::treemap(const Tree& t, const vector<Id>& rows) {
    // Halve the longer side near the halfway point by byte count. Each
    // sibling gets its proportional area, with an inset for nested folders.
    struct Box {
        double x, y, w, h;
    };
    auto layout = [&](auto&& self, Id parent, const vector<Id>& children, Box area, int depth,
                      int owner) -> void {
        const uint64_t total = t.nodes[parent].size;
        vector<uint64_t> sums{0};
        for (Id id : children) {
            auto bytes = t.nodes[id].size;
            if (sums.size() > 384 || area.w * area.h * bytes / total < 240) break;
            sums.push_back(sums.back() + bytes);
        }
        const size_t shown = sums.size() - 1;
        if (sums.back() < total) sums.push_back(total); // combined smaller siblings
        auto split = [&](auto&& partition, size_t first, size_t end, Box box) -> void {
            auto bytes = sums[end] - sums[first];
            if (end - first > 1) {
                auto target = sums[first] + bytes * .5;
                size_t mid =
                    lower_bound(sums.begin() + first + 1, sums.begin() + end, target) - sums.begin();
                if (mid == end || (mid > first + 1 && target - sums[mid - 1] < sums[mid] - target))
                    --mid;
                double part = double(sums[mid] - sums[first]) / bytes;
                Box left = box;
                if (box.w >= box.h) {
                    left.w *= part;
                    box.x += left.w;
                    box.w -= left.w;
                } else {
                    left.h *= part;
                    box.y += left.h;
                    box.h -= left.h;
                }
                partition(partition, first, mid, left);
                partition(partition, mid, end, box);
                return;
            }
            if (box.w < 3 || box.h < 3) return;
            Id id = first < shown ? children[first] : 0;
            int row = depth ? owner : id ? int(first) : -1;
            bool expand = id && depth < 4 && t.nodes[id].count && box.w >= 100 && box.h >= 78;
            double header = expand ? 28 : 0;
            tiles.push_back({id, row, depth, int(first % 4), box.x, box.y, box.w, box.h, header, bytes});
            if (!id) {
                tiles.back().container = parent;
                tiles.back().grouped = t.nodes[parent].count - shown;
            }
            if (expand) {
                Box inside{box.x + 4, box.y + header, box.w - 8, box.h - header - 4};
                auto nested = contents(t, id, false, 384);
                self(self, id, nested, inside, depth + 1, row);
            }
        };
        split(split, 0, sums.size() - 1, area);
    };
    layout(layout, dir, rows, {0, 0, width, height}, 0, -1);
}

void DiskMap::flame(const Tree& t, const vector<Id>& rows) {
    const int limit = clamp(int(height / 32), 2, 14);
    int levels = 1;
    auto stack = [&](auto&& self, Id parent, const vector<Id>& children, double x, double span,
                     int depth, int owner) -> void {
        levels = max(levels, depth + 1);
        const auto total = t.nodes[parent].size;
        uint64_t used = 0;
        size_t i = 0;
        for (; i < children.size(); ++i) {
            Id id = children[i];
            const auto& node = t.nodes[id];
            double w = span * node.size / total;
            if (w < 3) break;
            int row = depth ? owner : int(i);
            tiles.push_back({id, row, depth, int(i % 4), x, 0, w, 0, 0, node.size});
            if (depth + 1 < limit && node.count && w > 6) {
                auto nested = contents(t, id, false, unsigned(w / 3) + 1);
                self(self, id, nested, x, w, depth + 1, row);
            }
            used += node.size;
            x += w;
        }
        double rest = span * (total - used) / total;
        if (rest >= 3)
            tiles.push_back({0, owner, depth, 0, x, 0, rest, 0, 0, total - used, parent,
                             Id(t.nodes[parent].count - i)});
    };
    stack(stack, dir, rows, 0, width, 0, -1);
    for (auto& tile : tiles) {
        tile.h = height / levels;
        tile.y = height - (tile.depth + 1) * tile.h;
    }
}

void DiskMap::draw_tiles(Drawing& d, const Tree& t, int rank) const {
    d.rectangles.reserve(tiles.size() + 1);
    for (auto& tile : tiles) {
        bool active = tile.row == rank && rank >= 0;
        bool heading = tile.header > 0;
        RGB color = branch(tile.row);
        if (tile.depth) color = mix(color, 0x172132, min(.48, .045 * tile.depth + .08 * tile.variant));
        if (active) color = mix(color, 0xffffff, .16);
        if (!tile.id || heading) color = mix(color, 0x141d2a, .66);
        double x = tile.x - width / 2, y = tile.y - height / 2;
        double gap = min({1.1, tile.w / 5, tile.h / 5});
        auto fill = [&](RGB rgb) {
            d.rectangles.push_back({x + gap, y + gap, tile.w - 2 * gap, tile.h - 2 * gap, rgb});
        };
        if (active && !tile.depth && min(tile.w, tile.h) > 10) {
            fill(0xf5faff);
            gap += 2;
        }
        fill(color);

        bool vertical = !heading && tile.w < 120 && tile.h > tile.w * 1.6;
        double span = vertical ? tile.h : tile.w;
        double thick = heading ? tile.header : vertical ? tile.w : tile.h;
        if (span < 48 || thick < 17) continue;
        double cx = x + tile.w / 2, cy = y + thick / 2;
        if (vertical) cy = y + tile.h / 2;
        RGB ink =
            heading || !tile.id || 2 * (color >> 16) + 5 * ((color >> 8) & 255) + (color & 255) < 1100
                ? 0xffffff
                : 0x101924;
        auto text = [&](string label, double size, double dy, bool bold) {
            d.labels.push_back({cx + (vertical ? dy : 0), cy + (vertical ? 0 : dy),
                                vertical ? -pi / 2 : 0, size, span - 15, ink, bold, std::move(label)});
        };
        string name = tile.id        ? clean(t.name(tile.id))
                      : tile.grouped ? number(tile.grouped) + (tile.grouped == 1 ? " item" : " items")
                                     : "Folder data";
        if (tile.id && t.nodes[tile.id].is_dir) name += "/";
        if (thick >= 46 && span >= 66) {
            double size = clamp(min(span / 10, thick / 4), 13., tile.depth ? 16. : 20.);
            bool share = thick >= 100 && span >= 120;
            text(std::move(name), size, -size * (share ? 1.24 : .62), true);
            text(bytes(tile.bytes), max(12., size * .85), share ? 0 : size * .67, false);
            if (share)
                text(percent(tile.bytes, t.nodes[dir].size), max(12., size * .75), size * 1.12, false);
        } else {
            if (span > 175) name += "   " + bytes(tile.bytes);
            text(std::move(name), heading ? 14 : thick < 22 ? 11 : 13, 0, true);
        }
    }
}

DiskMap::Target DiskMap::pick(double u, double v) const {
    if (!(u >= 0 && v >= 0 && u < 1 && v < 1)) return {};
    if (style != MapStyle::sunburst) {
        double x = u * width, y = v * height;
        // Children are drawn over their parents. Pick the last matching tile.
        for (auto it = tiles.rbegin(); it != tiles.rend(); ++it) {
            if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h)
                return {it->id ? it->id : it->container, it->row};
        }
        return {};
    }
    if (radii.empty()) return {};
    double x = (u - .5) * width, y = (v - .5) * height, r = hypot(x, y);
    if (abs(x) > radius + 10) {
        for (auto& label : labels)
            if (label.side * x > 0 && abs(label.y - y) < 22)
                return {arcs[label.arc].id, arcs[label.arc].row};
    }
    if (r < radii.front() || r >= radius) return {};
    int depth = int(upper_bound(radii.begin(), radii.end(), r) - radii.begin()) - 1;
    double a = atan2(x, -y);
    if (a < 0) a += tau;
    for (auto& arc : arcs)
        if (arc.depth == depth && a >= arc.start && a < arc.end) return {arc.id, arc.row};
    return {};
}

Drawing DiskMap::draw(const Tree& t, Id selected, int rank) const {
    Drawing d{};
    d.width = width;
    d.height = height;
    if (style != MapStyle::sunburst) {
        draw_tiles(d, t, rank);
        return d;
    }
    if (radii.empty()) return d;
    const double hole = radii.front();
    for (auto& a : arcs) {
        bool active = a.row == rank;
        double inner = radii[a.depth] + 0.9, outer = radii[a.depth + 1] - 0.9;
        double mid = (inner + outer) / 2;
        double span = a.end - a.start;
        double gap = span > tau - 1e-6 ? 0 : min(.16 * span, (a.depth ? 0.65 : 1.25) / mid);
        double from = a.start - pi / 2 + gap, to = a.end - pi / 2 - gap;
        RGB color = branch(a.row);
        if (a.depth) color = mix(color, 0x172132, min(.63, .07 * a.depth + .12 * a.variant));
        if (!a.id)
            color = mix(color, 0x323943, .63);
        else if (active)
            color = mix(color, 0xffffff, .17);
        d.sectors.push_back({inner, outer, from, to, color});
        if (!a.depth && active) d.sectors.push_back({inner - 5, inner - 2, from, to, 0xf6f9ff});
        if (!a.id || a.depth > 1 || (a.depth == 0 && !labels.empty())) continue;
        // Fit each text box inside its own annular sector. Leave narrow
        // sections unlabelled rather than writing across adjacent branches.
        double font = a.depth ? 12 : 14;
        if (outer - inner < font + 6) continue;
        double room = min(2 * (mid - font * .65) * tan(min(1.35, span / 2 - gap)),
                          2 * sqrt(max(0., outer * outer - pow(mid + font * .65, 2)))) -
                      8;
        if (room < 44) continue;
        double theta = (from + to) / 2;
        if (span > tau - .001) theta = -pi / 2;
        double tilt = remainder(theta + pi / 2, pi);
        string name = clean(t.name(a.id));
        if (a.depth && ringlet::width(name) * font * .52 > room) continue;
        d.labels.push_back(
            {cos(theta) * mid, sin(theta) * mid, tilt, font, room, 0x101920, true, std::move(name)});
    }

    for (auto& label : labels) {
        const auto& a = arcs[label.arc];
        double theta = (a.start + a.end) / 2 - pi / 2;
        double edge = radii[1];
        for (auto& sub : arcs)
            if (sub.row == a.row && sub.start <= theta + pi / 2 && sub.end > theta + pi / 2)
                edge = max(edge, radii[sub.depth + 1]);
        double side = label.side, y = label.y, x = side * (radius + gutter / 2 + 10);
        double tx = (radius + 12) * side;
        auto color = branch(a.row);
        d.strokes.push_back({cos(theta) * (edge + 2), sin(theta) * (edge + 2), tx, y, 1.3, color});
        d.strokes.push_back({tx, y, tx + side * 8, y, 1.3, color});
        d.labels.push_back({x, y - 9, 0, 15, gutter - 32, 0xf4f7fa, true, clean(t.name(a.id))});
        auto amount = t.nodes[a.id].size;
        auto value = bytes(amount);
        if (gutter >= 170) value += "   " + percent(amount, t.nodes[dir].size);
        d.labels.push_back({x, y + 10, 0, 14, gutter - 32, color, false, value});
    }
    const bool focus = selected && rank >= 0;
    uint64_t amount = t.nodes[focus ? selected : dir].size;
    double size = clamp(hole * .26, 15., 28.);
    auto name = focus ? clean(t.name(selected)) : string("TOTAL");
    d.labels.push_back(
        {0, -size * 1.28, 0, clamp(size * .72, 12., 17.), hole * 1.54, branch(rank), true, name});
    d.labels.push_back({0, 0, 0, size, hole * 1.85, 0xf7fafc, true, bytes(amount)});
    d.labels.push_back({0, size * 1.27, 0, clamp(size * .72, 12., 17.), hole * 1.58, 0xc3cbd6, false,
                        focus ? percent(amount, t.nodes[dir].size) : "on disk"});
    return d;
}
} // namespace ringlet
