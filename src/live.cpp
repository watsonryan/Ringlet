#include "live.hpp"
#include "inline_image.hpp"
#include <algorithm>
#include <numeric>

namespace ringlet {
using namespace std;

Tree preview_tree(const ScanProgress& snapshot) {
    Tree t;
    t.names.push_back(0);
    t.nodes.emplace_back().is_dir = true;
    auto add_level = [&](Id parent, const vector<ScanProgress::Item>& items, uint64_t observed) {
        auto& n = t.nodes[parent];
        n.first = static_cast<Id>(t.nodes.size());
        uint64_t sum = 0;
        auto add = [&](string_view name, uint64_t amount, bool dir) {
            auto& child = t.nodes.emplace_back();
            child.parent = parent;
            child.name = static_cast<uint32_t>(t.names.size());
            t.names.insert(t.names.end(), name.begin(), name.end());
            t.names.push_back(0);
            child.size = amount;
            child.is_dir = dir;
            ++n.count;
            sum += amount;
        };
        for (auto& item : items) add(item.name, item.bytes, item.is_dir);
        // Account for siblings below the top five, never for unscanned bytes.
        if (sum < observed) add("Other seen", observed - sum, false);
        n.size = sum;
    };
    add_level(0, snapshot.largest, snapshot.folder_bytes);
    for (size_t i = 0; i < snapshot.largest.size(); ++i) {
        auto& item = snapshot.largest[i];
        if (!item.children.empty()) add_level(Id(i + 1), item.children, item.bytes);
    }
    return t;
}

LiveMap draw_preview(const ScanProgress& snapshot, MapStyle style, int cols, int lines, double aspect) {
    LiveMap result;
    if (snapshot.largest.empty() || cols < 20 || lines < 8 || !(aspect > 0)) return result;
    auto tree = preview_tree(snapshot);
    if (!tree.nodes[0].size) return result;
    vector<Id> order(tree.nodes[0].count);
    iota(order.begin(), order.end(), 1);
    stable_sort(order.begin(), order.end(),
                [&](Id a, Id b) { return tree.nodes[a].size > tree.nodes[b].size; });
    for (Id i : order) result.rows.push_back(i - 1);
    auto w = cols * 10., h = lines * 10. / aspect;
    result.layout.build(tree, 0, order, w, h, style);
#ifdef RINGLET_HAS_GRAPHICS
    // Keep previews sharp while bounding time in the PNG encoder and PTY.
    auto drawing = result.layout.draw(tree, 0, -1);
    if (style == MapStyle::sunburst && !drawing.labels.empty()) drawing.labels.back().text = "so far";
    auto scale = min(2., 1920. / max(w, h));
    auto payload = inline_image(render_png(drawing, scale), cols, lines);
    if (!payload.empty()) result.encoded = make_shared<const string>(std::move(payload));
#endif
    return result;
}
} // namespace ringlet
