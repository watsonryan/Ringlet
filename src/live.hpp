#pragma once
#include "map.hpp"
#include <memory>

namespace ringlet {
// Own a small immutable projection. The renderer never reads the growing index.
Tree preview_tree(const ScanProgress& snapshot);
struct LiveMap {
    DiskMap layout;
    std::vector<Id> rows; // map rank -> index in the captured progress rows
    std::shared_ptr<const std::string> encoded;
};
LiveMap draw_preview(const ScanProgress&, MapStyle, int cols, int lines, double aspect);
} // namespace ringlet
