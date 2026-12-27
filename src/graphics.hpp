#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ringlet {
// All distances in logical points, (0,0) at the canvas center. Angles
// start on the right and increase clockwise. Colors are 0xRRGGBB.
using RGB = uint32_t;
struct Sector {
    double inner, outer, start, end;
    RGB color;
};
struct Rectangle {
    double x, y, width, height;
    RGB color;
};
struct Label {
    double x, y, rotation, size, max_width;
    RGB color;
    bool bold;
    std::string text;
};
struct Stroke {
    double x1, y1, x2, y2, width;
    RGB color;
};
struct Drawing {
    double width, height;
    RGB background = 0x1c1c1c;
    std::vector<Sector> sectors;
    std::vector<Rectangle> rectangles;
    std::vector<Label> labels;
    std::vector<Stroke> strokes;
};
// Return empty on failure. All image data stays in memory.
std::string render_png(const Drawing& drawing, double scale);
} // namespace ringlet
