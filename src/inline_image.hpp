#pragma once
#include <string>
#include <string_view>

namespace ringlet {
// Environment hint for an interactive terminal. No probe or terminal I/O.
bool iterm_supported();
std::string clipboard_sequence(std::string_view path);
// Encode a generated PNG for a rectangle of character cells. An empty
// result requests the text fallback.
std::string inline_image(std::string_view png, int cols, int rows);
} // namespace ringlet
