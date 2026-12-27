#pragma once
#include "graphics.hpp"
#include "scan.hpp"

namespace ringlet {
int swatch(size_t rank);
enum class MapStyle { sunburst, treemap, flame };

// Layout uses logical points, independent of the output raster and terminal cells.
class DiskMap {
    struct Arc {
        Id id;
        int row, depth, variant;
        double start, end;
    };
    struct Callout {
        size_t arc;
        double y;
        int side;
    };
    std::vector<Arc> arcs;
    std::vector<Callout> labels;
    std::vector<double> radii;
    double radius = 0, gutter = 0;
    Id dir = 0;

    struct Tile {
        Id id;
        int row, depth, variant;
        double x, y, w, h, header = 0;
        uint64_t bytes;
        Id container = 0, grouped = 0; // combined siblings have no individual id
    };
    std::vector<Tile> tiles;
    void treemap(const Tree&, const std::vector<Id>&);
    void flame(const Tree&, const std::vector<Id>&);
    void draw_tiles(Drawing&, const Tree&, int rank) const;
    struct Target {
        Id id = 0;
        int row = -1;
    };
    Target pick(double x, double y) const;

  public:
    double width = 0, height = 0;
    MapStyle style = MapStyle::sunburst;
    void build(const Tree&, Id, const std::vector<Id>& rows, double w, double h,
               MapStyle style = MapStyle::sunburst);
    Drawing draw(const Tree&, Id selected, int rank) const;
    // Fractions of the drawing rectangle, origin at top left.
    int hit(double x, double y) const { return pick(x, y).row; }
    Id node_at(double x, double y) const { return pick(x, y).id; }
};
} // namespace ringlet
