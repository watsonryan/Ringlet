#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ringlet {
// File names are untrusted bytes. Only clean text may be sent to the terminal.
// Nerd Fonts Mono glyphs, including a one-column gap.
std::string nerd_icon(std::string_view name, bool directory);
std::string clean(std::string_view text);
std::string json_string(std::string_view text);
int width(std::string_view text);
std::string fit(std::string_view text, int columns, bool tail = false);
void wrap_lines(std::vector<std::string>& lines, std::string_view text, int columns);
std::string pad(std::string_view text, int columns, bool right = false);
std::string bytes(uint64_t n);
std::string number(uint64_t n);
std::string percent(uint64_t n, uint64_t total);
std::string repeat(std::string_view s, int n);
std::string bar(uint64_t n, uint64_t total, int columns);
} // namespace ringlet
