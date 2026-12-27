#pragma once
#include <string_view>

namespace ringlet {
// Skip credential and Trash directories even within a fully selected location.
bool quick_private(std::string_view name);
// Scans use canonical absolute paths. Call once per directory, before quick_include.
bool quick_whole(std::string_view root, std::string_view directory);
// During discovery, retain only cleanup locations, their ancestors and project markers.
bool quick_include(std::string_view root, std::string_view directory, std::string_view name, bool is_dir,
                   int parent_fd = -1);
// Higher numbers are more useful to show early in interactive scans.
unsigned scan_priority(std::string_view name);
} // namespace ringlet
