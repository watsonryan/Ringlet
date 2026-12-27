#pragma once
#include "map.hpp"
#include "scan.hpp"
#include <iosfwd>

namespace ringlet {
struct Options {
    ScanOptions scan;
    std::vector<std::string> dismissed;
    MapStyle style = MapStyle::sunburst;
    unsigned depth = 1, limit = 20;
    bool nerd_font = false, timings = false;
    bool json = false, text = false, largest = false;
    bool mouse = true, color = true, explore = false, graphics = false, expanded = false;
};
void write_scope(const Tree&, bool json, std::ostream&);
std::vector<Id> contents(const Tree& t, Id dir, bool largest = false, unsigned limit = 0);
void report(const Tree& t, const Options& options, std::ostream& out);
int browse(const std::string& path, const Options& options, Tree baseline = {});
} // namespace ringlet
