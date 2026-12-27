#include "inline_image.hpp"
#include <cassert>
#include <cstdlib>

using namespace ringlet;
using namespace std::literals;

int main() {
    for (auto name :
         {"TERM_PROGRAM", "ITERM_SESSION_ID", "TMUX", "STY", "ZELLIJ", "ZELLIJ_SESSION_NAME"})
        unsetenv(name);
    setenv("TERM", "xterm-256color", 1);
    assert(!iterm_supported());
    setenv("TERM_PROGRAM", "iTerm.app", 1);
    assert(iterm_supported());
    setenv("TERM_PROGRAM", "WezTerm", 1);
    assert(iterm_supported());
    setenv("TERM_PROGRAM", "Apple_Terminal", 1);
    assert(!iterm_supported());
    unsetenv("TERM_PROGRAM");
    setenv("ITERM_SESSION_ID", "test", 1);
    assert(iterm_supported());
    for (auto term : {"screen-256color", "tmux-256color", "dumb"}) {
        setenv("TERM", term, 1);
        assert(!iterm_supported());
    }
    setenv("TERM", "xterm-256color", 1);
    for (auto name : {"TMUX", "STY", "ZELLIJ", "ZELLIJ_SESSION_NAME"}) {
        setenv(name, "active", 1);
        assert(!iterm_supported());
        unsetenv(name);
    }

    const std::string prefix = "\033]1337;File=inline=1;width=42;height=21;preserveAspectRatio=0:";
    assert(inline_image("\x89PNG\r\n\x1a\n", 42, 21) == prefix + "iVBORw0KGgo=\a");
    assert(inline_image("\x00\xfb\xff"sv, 42, 21) == prefix + "APv/\a");
    assert(inline_image("\x1b", 42, 21) == prefix + "Gw==\a");
    assert(inline_image("", 42, 21).empty());
    assert(inline_image("data", 0, 21).empty());
    assert(inline_image("data", 42, -1).empty());

    constexpr std::size_t limit = 1 << 20;
    std::string largest((limit - prefix.size() - 2) / 4 * 3, '\0');
    auto image = inline_image(largest, 42, 21);
    assert(image.size() < limit && image.size() >= limit - 4);
    assert(inline_image(largest + "x", 42, 21).empty());
    assert(inline_image(std::string(limit, 'x'), 42, 21).empty());
}
