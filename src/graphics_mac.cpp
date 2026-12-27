#include "graphics.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <ImageIO/ImageIO.h>
#include <cmath>
#include <memory>
#include <numbers>

namespace ringlet {
namespace {
// The Create and Copy functions in these four frameworks return owned CF objects.
struct Release {
    void operator()(CFTypeRef value) const { CFRelease(value); }
};
template <typename T> auto adopt(T* value) { return std::unique_ptr<T, Release>(value); }

auto property(CFTypeRef key, CFTypeRef value) {
    return adopt(value ? CFDictionaryCreate(nullptr, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks,
                                            &kCFTypeDictionaryValueCallBacks)
                       : nullptr);
}

void fill(CGContextRef ctx, RGB rgb) {
    CGContextSetRGBFillColor(ctx, ((rgb >> 16) & 255) / 255., ((rgb >> 8) & 255) / 255.,
                             (rgb & 255) / 255., 1);
}

void stroke(CGContextRef ctx, const Stroke& s) {
    if (!(s.width > 0)) return;
    CGContextSetRGBStrokeColor(ctx, ((s.color >> 16) & 255) / 255., ((s.color >> 8) & 255) / 255.,
                               (s.color & 255) / 255., 1);
    CGContextSetLineWidth(ctx, s.width);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    const CGPoint endpoints[] = {{s.x1, s.y1}, {s.x2, s.y2}};
    CGContextStrokeLineSegments(ctx, endpoints, 2);
}

void sector(CGContextRef ctx, const Sector& s) {
    if (!(s.outer > s.inner && s.inner >= 0 && s.end > s.start)) return;
    fill(ctx, s.color);
    CGContextBeginPath(ctx);
    if (s.end - s.start >= 2 * std::numbers::pi - 1e-10) {
        // Avoid a radial seam when the two ends meet exactly.
        auto circle = [&](double r) {
            CGContextAddEllipseInRect(ctx, CGRectMake(-r, -r, 2 * r, 2 * r));
        };
        circle(s.outer);
        if (s.inner) circle(s.inner);
        CGContextEOFillPath(ctx);
        return;
    }
    CGContextAddArc(ctx, 0, 0, s.outer, s.start, s.end, false);
    if (s.inner)
        CGContextAddArc(ctx, 0, 0, s.inner, s.end, s.start, true);
    else
        CGContextAddLineToPoint(ctx, 0, 0);
    CGContextClosePath(ctx);
    CGContextFillPath(ctx);
}

auto make_line(CFStringRef text, CFDictionaryRef attrs) {
    auto attributed = adopt(CFAttributedStringCreate(nullptr, text, attrs));
    return adopt(attributed ? CTLineCreateWithAttributedString(attributed.get()) : nullptr);
}

void label(CGContextRef ctx, const Label& l) {
    if (l.text.empty() || !(l.size > 0)) return;
    auto str = adopt(CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(l.text.data()),
                                             l.text.size(), kCFStringEncodingUTF8, false));
    if (!str) return;
    auto font = adopt(CTFontCreateUIFontForLanguage(
        l.bold ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem, l.size, nullptr));
    if (!font) return;
    const void* keys[] = {kCTFontAttributeName, kCTForegroundColorFromContextAttributeName};
    const void* values[] = {font.get(), kCFBooleanTrue};
    auto attrs = adopt(CFDictionaryCreate(nullptr, keys, values, 2, &kCFTypeDictionaryKeyCallBacks,
                                          &kCFTypeDictionaryValueCallBacks));
    if (!attrs) return;
    auto line = make_line(str.get(), attrs.get());
    if (!line) return;
    if (l.max_width > 0 &&
        CTLineGetTypographicBounds(line.get(), nullptr, nullptr, nullptr) > l.max_width) {
        auto token = make_line(CFSTR("…"), attrs.get());
        if (!token) return;
        line = adopt(
            CTLineCreateTruncatedLine(line.get(), l.max_width, kCTLineTruncationMiddle, token.get()));
        if (!line) return;
    }

    auto bounds = CTLineGetBoundsWithOptions(line.get(), kCTLineBoundsUseGlyphPathBounds);
    // Bitmap glyphs such as emoji can lack vector outlines.
    if (CGRectIsEmpty(bounds)) bounds = CTLineGetBoundsWithOptions(line.get(), 0);
    if (CGRectIsEmpty(bounds)) return;
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, l.x, l.y);
    CGContextRotateCTM(ctx, l.rotation);
    // Keep text upright inside the chart's downward-positive coordinates.
    CGContextScaleCTM(ctx, 1, -1);
    CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);
    fill(ctx, l.color);
    CGContextSetTextPosition(ctx, -CGRectGetMidX(bounds), -CGRectGetMidY(bounds));
    CTLineDraw(line.get(), ctx);
    CGContextRestoreGState(ctx);
}
} // namespace

std::string render_png(const Drawing& drawing, double scale) {
    double width = std::round(drawing.width * scale), height = std::round(drawing.height * scale);
    // Keep a resized terminal from requesting an unbounded bitmap allocation.
    if (!(scale > 0 && width >= 1 && height >= 1 && width * height <= 4096.0 * 4096.0)) return {};
    auto space = adopt(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    if (!space) return {};
    auto bitmap = adopt(
        CGBitmapContextCreate(nullptr, width, height, 8, 0, space.get(), kCGImageAlphaNoneSkipLast));
    if (!bitmap) return {};
    auto ctx = bitmap.get();
    fill(ctx, drawing.background);
    CGContextFillRect(ctx, CGRectMake(0, 0, width, height));
    CGContextSetShouldAntialias(ctx, true);
    CGContextTranslateCTM(ctx, width / 2, height / 2);
    CGContextScaleCTM(ctx, scale, -scale);
    for (const auto& box : drawing.rectangles) {
        fill(ctx, box.color);
        CGContextFillRect(ctx, CGRectMake(box.x, box.y, box.width, box.height));
    }
    for (const auto& s : drawing.sectors) sector(ctx, s);
    for (const auto& s : drawing.strokes) stroke(ctx, s);
    for (const auto& l : drawing.labels) label(ctx, l);

    auto image = adopt(CGBitmapContextCreateImage(ctx));
    auto data = adopt(CFDataCreateMutable(nullptr, 0));
    if (!image || !data) return {};
    auto destination =
        adopt(CGImageDestinationCreateWithData(data.get(), CFSTR("public.png"), 1, nullptr));
    if (!destination) return {};
    // Flat chart colors compress well as-is. Skip ImageIO's per-row filter search.
    constexpr long mode = IMAGEIO_PNG_FILTER_NONE;
    auto filter = adopt(CFNumberCreate(nullptr, kCFNumberLongType, &mode));
    auto png = property(kCGImagePropertyPNGCompressionFilter, filter.get());
    auto options = property(kCGImagePropertyPNGDictionary, png.get());
    CGImageDestinationAddImage(destination.get(), image.get(), options.get());
    if (!CGImageDestinationFinalize(destination.get())) return {};
    return {reinterpret_cast<const char*>(CFDataGetBytePtr(data.get())),
            static_cast<size_t>(CFDataGetLength(data.get()))};
}
} // namespace ringlet
