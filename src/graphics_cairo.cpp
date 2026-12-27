#include "graphics.hpp"
#include <cairo.h>
#include <cmath>
#include <memory>
#include <utility>

namespace ringlet {
#if CAIRO_HAS_PNG_FUNCTIONS
namespace {
void color(cairo_t* cr, RGB rgb) {
    cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255.);
}

std::string fit_label(cairo_t* cr, const Label& label) {
    auto fits = [&](const std::string& text) {
        cairo_text_extents_t extents{};
        cairo_text_extents(cr, text.c_str(), &extents);
        return extents.width <= label.max_width;
    };
    const auto& text = label.text;
    if (label.max_width <= 0 || fits(text)) return text;

    // Search byte offsets, measuring only complete UTF-8 prefixes plus the ellipsis.
    std::string best;
    size_t lo = 0, hi = text.size();
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        auto cut = mid;
        while (cut && (text[cut] & 0xc0) == 0x80) --cut;
        auto candidate = text.substr(0, cut) + "…";
        if (fits(candidate)) {
            best = std::move(candidate);
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return best;
}

void draw_label(cairo_t* cr, const Label& label) {
    if (label.text.empty() || label.size <= 0) return;
    cairo_save(cr);
    cairo_translate(cr, label.x, label.y);
    cairo_rotate(cr, label.rotation);
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                           label.bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, label.size);
    const auto text = fit_label(cr, label);
    cairo_text_extents_t extents{};
    cairo_text_extents(cr, text.c_str(), &extents);
    cairo_move_to(cr, -extents.x_bearing - extents.width / 2, -extents.y_bearing - extents.height / 2);
    color(cr, label.color);
    cairo_show_text(cr, text.c_str());
    cairo_restore(cr);
}

cairo_status_t append_png(void* output, const unsigned char* data, unsigned length) noexcept {
    try {
        static_cast<std::string*>(output)->append(reinterpret_cast<const char*>(data), length);
        return CAIRO_STATUS_SUCCESS;
    } catch (...) {
        // Never unwind through Cairo's C callback.
        return CAIRO_STATUS_WRITE_ERROR;
    }
}
} // namespace

std::string render_png(const Drawing& drawing, double scale) try {
    const double width = std::round(drawing.width * scale);
    const double height = std::round(drawing.height * scale);
    // Bound the raw image buffer to 64 MiB even with extreme terminal dimensions.
    if (!(scale > 0 && width >= 1 && height >= 1 && width * height <= 16 * 1024 * 1024)) return {};

    using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
    using Context = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>;
    Surface surface(cairo_image_surface_create(CAIRO_FORMAT_RGB24, int(width), int(height)),
                    cairo_surface_destroy);
    if (cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) return {};
    Context context(cairo_create(surface.get()), cairo_destroy);
    auto* cr = context.get();
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    color(cr, drawing.background);
    cairo_paint(cr);
    cairo_translate(cr, width / 2, height / 2);
    cairo_scale(cr, scale, scale);

    for (const auto& box : drawing.rectangles) {
        color(cr, box.color);
        cairo_rectangle(cr, box.x, box.y, box.width, box.height);
        cairo_fill(cr);
    }
    for (const auto& s : drawing.sectors) {
        if (s.outer <= s.inner || s.inner < 0 || s.start == s.end) continue;
        cairo_arc(cr, 0, 0, s.outer, s.start, s.end);
        if (s.inner > 0)
            cairo_arc_negative(cr, 0, 0, s.inner, s.end, s.start);
        else
            cairo_line_to(cr, 0, 0);
        cairo_close_path(cr);
        color(cr, s.color);
        cairo_fill(cr);
    }
    for (const auto& line : drawing.strokes) {
        if (line.width <= 0) continue;
        cairo_set_line_width(cr, line.width);
        cairo_move_to(cr, line.x1, line.y1);
        cairo_line_to(cr, line.x2, line.y2);
        color(cr, line.color);
        cairo_stroke(cr);
    }
    for (const auto& label : drawing.labels) draw_label(cr, label);
    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) return {};

    std::string png;
    if (cairo_surface_write_to_png_stream(surface.get(), append_png, &png) != CAIRO_STATUS_SUCCESS)
        return {};
    return png;
} catch (const std::bad_alloc&) {
    return {};
}
#else
std::string render_png(const Drawing&, double) { return {}; }
#endif
} // namespace ringlet
