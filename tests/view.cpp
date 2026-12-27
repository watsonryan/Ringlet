#include "live.hpp"
#include "map.hpp"
#include "report.hpp"
#include "text.hpp"
#include <cassert>
#include <clocale>
#include <sstream>

using namespace ringlet;

int main() {
    if (!std::setlocale(LC_CTYPE, "C.UTF-8")) std::setlocale(LC_CTYPE, "en_US.UTF-8");
    assert(clean("file\033[1m\n") == "file?[1m?");
    assert(clean("\xff") == "�");
    assert(json_string("a\"\n\\") == "\"a\\\"\\u000a\\\\\"");
    assert(width("abc界") == 5);
    assert(fit("abc界", 4) == "abc…");
    assert(fit("abc界", 4, true) == "…c界");
    assert(percent(1, 0) == "0%");
    assert(percent(1, 10000) == "<0.1%");
    assert(bytes(1024) == "1.0 KiB");
    assert(nerd_icon("Downloads", true) == "\uf019 ");
    assert(nerd_icon("bundle.zip", false) != nerd_icon("main.cpp", false));
    ScanProgress preview;
    preview.largest = {{"build", 70, true, 42}, {"release.zip", 15, false, 99}};
    preview.largest[0].children = {{"debug", 45, true, 54}};
    preview.folder_bytes = 100;
    auto partial = preview_tree(preview);
    assert(partial.nodes[0].size == 100 && partial.nodes[0].count == 3);
    assert(partial.nodes[1].count == 2 && partial.name(partial.nodes[1].first) == "debug");
    assert(partial.nodes[3].size == 15 && partial.name(3) == "Other seen");
    auto nested = contents(partial, 1);
    assert(partial.nodes[nested.back()].size == 25);
    for (auto style : {MapStyle::sunburst, MapStyle::treemap, MapStyle::flame}) {
        auto live = draw_preview(preview, style, 60, 14, 0.5);
        assert(live.layout.width > 0 && live.layout.style == style);
        assert(live.rows[0] == 0 && live.rows.size() == 3);
#ifdef RINGLET_HAS_GRAPHICS
        assert(live.encoded && live.encoded->find("width=60;height=14") != std::string::npos);
#endif
    }
    assert(!draw_preview({}, MapStyle::treemap, 60, 14, 0.5).encoded);
    Tree t;
    t.root = "/root";
    auto insert = [&](Id parent, std::string name, uint64_t size, Id first, Id count) {
        Node n;
        n.size = size;
        n.parent = parent;
        n.first = first;
        n.count = count;
        n.is_dir = count != 0;
        n.name = t.names.size();
        t.names.insert(t.names.end(), name.begin(), name.end());
        t.names.push_back(0);
        t.nodes.push_back(n);
    };
    insert(0, "root", 100, 1, 3);
    insert(0, "one", 25, 0, 0);
    insert(0, "two", 50, 4, 2);
    insert(0, "other", 25, 0, 0);
    insert(2, "small", 5, 0, 0);
    insert(2, "large", 45, 0, 0);
    auto rows = contents(t, 0);
    assert((rows == std::vector<Id>{2, 1, 3}));
    assert((contents(t, 0, true, 2) == std::vector<Id>{5, 1}));
    assert((contents(t, 0, false, 1) == std::vector<Id>{2}));
    assert(t.path(5) == "/root/two/large");
    // A directory can tie the smallest winner, with a better name inside.
    Tree equal = t;
    equal.nodes[1].size = equal.nodes[2].size = equal.nodes[5].size = 50;
    equal.nodes[4].size = 0;
    assert((contents(equal, 0, true, 1) == std::vector<Id>{5}));
    equal.nodes[1].size = 51;
    assert((contents(equal, 0, true, 1) == std::vector<Id>{1}));
    for (int diameter : {280, 340, 440, 500, 800, 1000}) {
        DiskMap map;
        map.build(t, 0, rows, diameter, diameter);
        assert(map.hit(-1, 0) == -1);
        assert(map.hit(1, 0) == -1);
        assert(map.hit(0, 0) == -1);
        assert(map.hit(0.5, 0.5) == -1);
        assert(map.hit(.95, .5) == 0);
        assert(map.node_at(.95, .5) == 5);
        assert(map.node_at(.5, .5) == 0);
        assert(map.hit(.05, .5) == -1);
        assert(map.hit(.24, .58) == 1);
        auto d = map.draw(t, rows[0], 0);
        assert(d.sectors.size() >= 5);
        assert(d.labels.back().text == "50.0%");
        assert(d.labels[d.labels.size() - 3].text == "two");
        map.build(t, 2, contents(t, 2), diameter, diameter);
        assert(map.hit(.05, .5) == 0);
        assert(map.hit(.95, .5) == 0);
    }
    DiskMap wide;
    wide.build(t, 0, rows, 960, 440);
    auto drawing = wide.draw(t, rows[0], 0);
    assert(drawing.strokes.size() == 6);
    assert(wide.hit(.9, .5) == 0);
    assert(wide.node_at(.9, .5) == 2);
    assert(wide.hit(.1, .15) == 2);
    // Both new layouts place the 50-byte branch on the left. Its 45-byte
    // child is independently inspectable while clicks select the branch.
    for (auto style : {MapStyle::treemap, MapStyle::flame}) {
        wide.build(t, 0, rows, 960, 440, style);
        assert(wide.hit(-.1, .1) == -1 && wide.node_at(.5, 1) == 0);
        assert(wide.hit(.2, .25) == 0 && wide.node_at(.2, .25) == 5);
        assert(wide.hit(.475, .25) == 0 && wide.node_at(.475, .25) == 4);
        assert(wide.hit(.65, .8) == 1 && wide.hit(.9, .8) == 2);
        if (style == MapStyle::flame) {
            assert(wide.node_at(.2, .8) == 2);
            assert(wide.node_at(.65, .25) == 0 && wide.hit(.65, .25) == -1);
        } else {
            assert(wide.node_at(.2, .04) == 2);
            assert(wide.node_at(.65, .25) == 1);
        }
        auto tiles = wide.draw(t, 2, 0);
        assert(!tiles.rectangles.empty() && tiles.sectors.empty());
        bool name = false, amount = false;
        for (const auto& label : tiles.labels) {
            if (label.text == "large") {
                name = true;
                assert(wide.node_at(.5 + label.x / 960, .5 + label.y / 440) == 5);
            }
            if (label.text == "45 B") amount = true;
        }
        assert(name && amount);
        assert(tiles.rectangles.front().color != wide.draw(t, 1, 1).rectangles.front().color);
#ifdef RINGLET_HAS_GRAPHICS
        assert(render_png(tiles, 2.).starts_with("\211PNG\r\n\032\n"));
#endif
        wide.build(t, 2, contents(t, 2), 440, 440, style);
        assert(wide.node_at(.2, .8) == 5 && wide.hit(.2, .8) == 0);
        wide.build(t, 1, {}, 440, 440, style);
        assert(wide.hit(.2, .8) == -1 && wide.node_at(.2, .8) == 0);

        // Hundreds of tiny siblings merge into a labelled tile. Hovering
        // that region still identifies their enclosing folder.
        Tree crowded = t;
        crowded.nodes[0].size = 2000;
        crowded.nodes[2].size = crowded.nodes[2].count = 1000;
        crowded.nodes[1].size = crowded.nodes[3].size = 500;
        crowded.nodes[4].size = crowded.nodes[5].size = 1;
        crowded.nodes.resize(1004, crowded.nodes[4]);
        wide.build(crowded, 0, rows, 960, 440, style);
        assert(wide.hit(.2, .25) == 0 && wide.node_at(.2, .25) == 2);
        bool grouped = false;
        for (const auto& label : wide.draw(crowded, 2, 0).labels)
            if (label.text.find("1,000 items") != std::string::npos) grouped = true;
        assert(grouped);
    }
    // A narrow, tall file has room to display its name along the long edge.
    Tree thin = t;
    thin.nodes[4].size = 1;
    thin.nodes[5].size = 49;
    wide.build(thin, 2, contents(thin, 2), 960, 440, MapStyle::flame);
    bool narrow_name = false;
    for (const auto& label : wide.draw(thin, 5, 0).labels)
        if (label.text.starts_with("small")) narrow_name = true;
    assert(narrow_name);
#ifdef RINGLET_HAS_GRAPHICS
    auto png = render_png(drawing, 2.);
    assert(png.starts_with("\211PNG\r\n\032\n"));
    auto dimension = [&](int position) {
        unsigned value = 0;
        for (int i = 0; i < 4; ++i)
            value = value * 256 + static_cast<unsigned char>(png.at(position + i));
        return value;
    };
    assert(dimension(16) == 1920 && dimension(20) == 880);
    assert(render_png(drawing, 0.).empty());
#endif
    std::ostringstream out;
    Options o;
    o.json = true;
    o.depth = 2;
    report(t, o, out);
    assert(out.str().find("\"path\":\"/root/two/large\",\"bytes\":45") != std::string::npos);
}
