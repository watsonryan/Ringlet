#include "review.hpp"
#include "inline_image.hpp"
#include <cassert>
#include <stdexcept>
using namespace ringlet;
using namespace std;

Tree sample() {
    Tree t;
    t.root = "/a";
    auto add = [&](string name, Id parent, uint64_t size, Id first = 0, Id count = 0) {
        Node n;
        n.size = size;
        n.first = first;
        n.count = count;
        n.parent = parent;
        n.is_dir = !!first;
        n.name = t.names.size();
        n.ino = t.nodes.size() + 1;
        n.modified = 100;
        t.names.insert(t.names.end(), name.begin(), name.end());
        t.names.push_back(0);
        t.nodes.push_back(n);
    };
    add("a", 0, 6030, 1, 3);
    add(".hidden", 0, 6000, 4, 2);
    add("gone", 0, 20);
    add("flat", 0, 10);
    add("test.zip", 1, 4000);
    add("Other.ZIP", 1, 2000);
    return t;
}
int main() {
    auto t = sample();
    const auto hidden = dismissed_ids(t, {"/a/.hidden", "/a/.hidden", "/a/unseen", "/ab"});
    assert((hidden == vector<Id>{1}));
    assert(dismissed_path(t, 4, hidden) && dismissed_path(t, 1, hidden));
    assert(!dismissed_path(t, 2, hidden) && !dismissed_path(t, missing, hidden));
    assert(dismissed_path(t, 3, dismissed_ids(t, {"/"})));
    assert((dismissed_ids(t, {"/a/.hidden/test.zip"}) == vector<Id>{4}));
    Basket b;
    assert(b.toggle(t, 4) && b.total == 4000);
    assert(b.toggle(t, 1) && b.total == 6000 && b.ids.size() == 1);
    assert(!b.toggle(t, 5) && b.total == 6000);
    assert(b.toggle(t, 3) && b.total == 6010);
    assert(b.toggle(t, 1) && b.total == 10);
    auto newer = t;
    newer.nodes[2].name = newer.names.size();
    newer.names.insert(newer.names.end(), {'n', 'e', 'w', 0});
    newer.nodes[1].size += 100;
    newer.nodes[4].size += 100;
    newer.nodes[2].size = 80;
    auto delta = changes(t, newer, 0, 0);
    assert(delta.size() == 3);
    assert(delta[0].after == 1 && delta[0].before == 1 && delta[0].magnitude == 100 &&
           !delta[0].decrease);
    assert(delta[1].after == 2 && delta[1].before == missing && delta[1].magnitude == 80);
    assert(delta[2].after == missing && delta[2].before == 2 && delta[2].decrease);
    assert(changes(t, newer, 1, 1).at(0).after == 4);
    assert(changes(t, newer, 1, missing).size() == 2);
    assert(relocate(t, newer, 4) == 4 && relocate(t, newer, 2) == missing);
    newer.nodes[4].ino = 1234;
    assert(relocate(t, newer, 4) == missing);
    int64_t now = 200 * 86400 + 100;
    auto find = [&](string term) { return search(t, term, now); };
    assert((find("ext:zip size>2KB age>180d").ids == vector<Id>{4}));
    assert((find("ext:ZiP size<=2KiB").ids == vector<Id>{5}));
    assert((find("test").ids == vector<Id>{4}));
    assert((find(".hidden/other").ids == vector<Id>{5}));
    assert(find("age>200d").ids.empty());
    assert(find("size>2bananas").error.size());
    assert(find("age<=3h").error.size());
    assert(search(t, "ext:zip", now, 1).matches == 2 && search(t, "ext:zip", now, 1).ids.front() == 4);
    assert(clipboard_sequence("/abc") == "\033]52;c;L2FiYw==\a");
}
