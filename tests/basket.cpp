#include "review.hpp"
#include "text.hpp"
#include <cassert>
#include <clocale>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unistd.h>

using namespace ringlet;
using namespace std;
namespace fs = std::filesystem;

int main() {
    if (!setlocale(LC_CTYPE, "C.UTF-8")) setlocale(LC_CTYPE, "en_US.UTF-8");
    auto tmp = (fs::temp_directory_path() / "ringlet-basket-XXXXXX").string();
    if (!mkdtemp(tmp.data())) throw runtime_error("mkdtemp");
    const auto root = fs::canonical(tmp);
    const auto base = root.string();
    const string weird = "-Bob's café $HOME $(echo bad) ! * ? [a] `x` \\";
    fs::create_directories(root / "Downloads" / "sub dir");
    ofstream(root / weird) << "file";
    ofstream(root / "line\nbreak") << "unsafe";
    ofstream(root / "Downloads" / "sub dir" / "a.txt") << "data";
    ofstream(root / "other") << "other";
    ofstream(root / "fourth") << "fourth";
    auto t = scan(base);
    auto id = [&](string_view label) -> Id {
        for (Id i = 1; i < t.nodes.size(); ++i)
            if (t.name(i) == label) return i;
        throw runtime_error("Missing fixture");
    };
    auto invalid = [&](const Basket& b) {
        auto result = basket_command(t, b);
        assert(result.text.empty() && !result.error.empty());
    };
    Basket b;
    invalid(b);
    assert(!b.toggle(t, 0) && !b.toggle(t, missing));
    invalid(Basket{{0}});
    invalid(Basket{{missing}});
    assert(b.toggle(t, id(weird)));
    const auto files = "/bin/rm -i -- '" + base + "/-Bob'\\''s café $HOME $(echo bad) ! * ? [a] `x` \\'";
    auto command = basket_command(t, b);
    assert(command.text == files && command.error.empty() && !command.folders);
    vector<string> wrapped;
    wrap_lines(wrapped, command.text, 11);
    string joined;
    for (auto& line : wrapped) {
        assert(width(line) <= 11);
        joined += line;
    }
    assert(joined == command.text);
    assert(b.toggle(t, id("line\nbreak")));
    invalid(b); // Never silently export just part of a basket.
    b.toggle(t, id("line\nbreak"));
    b.toggle(t, id("a.txt"));
    b.toggle(t, id("other"));
    b.toggle(t, id("fourth"));
    assert(basket_command(t, b).text.starts_with("/bin/rm -I -- "));
    b.toggle(t, id("fourth"));
    b.toggle(t, id("other"));
    b.toggle(t, id("sub dir"));
    command = basket_command(t, b);
    assert(command.text.starts_with(files + " && /bin/rm -rI "));
    assert(command.text.ends_with(" -- '" + base + "/Downloads/sub dir'"));
    assert(command.folders == 1 && command.text.find("a.txt") == string::npos);
    assert(command.text.find('\n') == string::npos);
    t.quick = true;
    assert(basket_command(t, b).partial);
    t.quick = false;
    t.nodes[id("sub dir")].incomplete = true;
    assert(basket_command(t, b).partial);
    assert(fs::file_size(root / weird) == 4 && fs::is_directory(root / "Downloads" / "sub dir"));

    // A changed file, a replacement folder, or even a symlink to the
    // original ancestor invalidates a previously previewed command.
    ofstream(root / weird, ios::app) << " changed";
    invalid(b);
    b.toggle(t, id(weird));
    fs::rename(root / "Downloads", root / "moved");
    fs::create_directory_symlink(root / "moved", root / "Downloads");
    invalid(b);
    fs::remove(root / "Downloads");
    fs::create_directories(root / "Downloads" / "sub dir");
    invalid(b);
    fs::remove_all(root);
}
