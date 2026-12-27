#include "inline_image.hpp"
#include <cstdlib>

namespace ringlet {
bool iterm_supported() {
    auto env = [](const char* key) -> std::string_view {
        const char* value = std::getenv(key);
        return value ? value : "";
    };
    auto term = env("TERM"), program = env("TERM_PROGRAM");
    // Multiplexers can inherit the outer emulator's environment.
    if (term == "dumb" || term.starts_with("screen") || term.starts_with("tmux") || program == "tmux" ||
        program == "screen" || !env("TMUX").empty() || !env("STY").empty() || !env("ZELLIJ").empty() ||
        !env("ZELLIJ_SESSION_NAME").empty())
        return false;
    return program == "iTerm.app" || program == "WezTerm" || !env("ITERM_SESSION_ID").empty();
}

static void append_base64(std::string& out, std::string_view input) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    auto byte = [&](std::size_t i) {
        return i < input.size() ? static_cast<unsigned char>(input[i]) : 0u;
    };
    for (std::size_t i = 0; i < input.size(); i += 3) {
        unsigned block = (byte(i) << 16) | (byte(i + 1) << 8) | byte(i + 2);
        out += alphabet[block >> 18];
        out += alphabet[(block >> 12) & 63];
        out += i + 1 < input.size() ? alphabet[(block >> 6) & 63] : '=';
        out += i + 2 < input.size() ? alphabet[block & 63] : '=';
    }
}

std::string clipboard_sequence(std::string_view path) {
    std::string out = "\033]52;c;";
    append_base64(out, path);
    return out + '\a';
}

std::string inline_image(std::string_view png, int cols, int rows) {
    // https://iterm2.com/documentation-images.html
    constexpr std::size_t limit = 1 << 20;
    if (cols <= 0 || rows <= 0 || png.empty() || png.size() >= limit) return {};

    std::string out = "\033]1337;File=inline=1;width=" + std::to_string(cols) +
                      ";height=" + std::to_string(rows) + ";preserveAspectRatio=0:";
    const auto length = out.size() + ((png.size() + 2) / 3) * 4 + 1; // includes BEL
    if (length >= limit) return {};
    out.reserve(length);

    append_base64(out, png);
    out += '\a';
    return out;
}
} // namespace ringlet
