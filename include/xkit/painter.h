#pragma once

// A 2D canvas for apps: paths filled and stroked, with gradients, transforms, clips and
// layers, drawn by the processor into a picture (so it looks the same with a graphics
// card and without). It stands on the SDK's rasteriser (xrender/raster.h), the one web
// pages are drawn with. A CanvasWidget shows what a Painter drew.
//
//   Painter p(canvas, scale);
//   Path line;
//   line.moveTo(0, 40).cubicTo(20, 0, 40, 80, 60, 40);
//   p.stroke(line, Brush(theme.accent), {.width = 2, .cap = Cap::Round});

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "xkit/theme.h"
#include "xrender/raster.h"

namespace fbx::xkit {

// Lines, curves and arcs, in the order they were added. Each moveTo starts a new piece;
// close() joins a piece's end to its start.
class Path {
public:
    Path& moveTo(float x, float y);
    Path& lineTo(float x, float y);
    Path& quadTo(float cx, float cy, float x, float y);
    Path& cubicTo(float c1x, float c1y, float c2x, float c2y, float x, float y);
    // Part of a circle about (cx, cy), from one angle to the other (radians, clockwise
    // from the x axis as the screen has it), joined to what came before by a line.
    Path& arc(float cx, float cy, float r, float from, float to, bool anticlockwise = false);
    Path& close();
    // Whole shapes, each a piece of its own.
    Path& rect(float x, float y, float w, float h);
    Path& roundedRect(float x, float y, float w, float h, float radius);
    Path& ellipse(float cx, float cy, float rx, float ry);
    Path& circle(float cx, float cy, float r) { return ellipse(cx, cy, r, r); }
    [[nodiscard]] bool empty() const noexcept { return ops_.empty(); }
    void clear() noexcept { ops_.clear(); }

    // As straight pieces, fine enough for `scale` pixels to a unit; each says whether it
    // was closed.
    struct Piece {
        std::vector<raster::Point> points;
        bool closed = false;
    };
    [[nodiscard]] std::vector<Piece> flattened(float scale) const;

private:
    enum class Kind : uint8_t { Move, Line, Quad, Cubic, Arc, Close };
    struct Op {
        Kind kind;
        float v[6];
    };
    std::vector<Op> ops_;
};

enum class Cap : uint8_t { Butt, Round, Square };
enum class Join : uint8_t { Miter, Round, Bevel };

struct Stroke {
    float width = 1;
    Cap cap = Cap::Butt;
    Join join = Join::Miter;
    float miter_limit = 4;
    // Lengths drawn and left out in turn (empty: a whole line), and how far into them
    // the line begins.
    std::vector<float> dashes;
    float dash_offset = 0;
};

// What a shape is filled or stroked with: one colour, a gradient along a line or round a
// point (in the coordinates the shape is drawn in), or a picture repeated as a pattern.
class Brush {
public:
    Brush(Color color);                  // NOLINT(google-explicit-constructor): a colour is a brush
    Brush(raster::Color color);          // NOLINT(google-explicit-constructor)
    struct Stop {
        float offset;   // 0 to 1, in order
        Color color;
    };
    [[nodiscard]] static Brush linear(float x1, float y1, float x2, float y2, std::vector<Stop> stops);
    [[nodiscard]] static Brush radial(float cx, float cy, float r, std::vector<Stop> stops);
    // The picture's top left at (x, y), each of its pixels `size` units, repeated both ways.
    [[nodiscard]] static Brush pattern(std::shared_ptr<const raster::Raster> picture, float x = 0, float y = 0, float size = 1);

private:
    friend class Painter;
    Brush() = default;
    raster::Color color_{0, 0, 0, 0};
    std::shared_ptr<raster::GradientPaint> gradient_;
    std::shared_ptr<const raster::Raster> picture_;
    float px_ = 0, py_ = 0, psize_ = 1;
};

[[nodiscard]] raster::Color toRaster(Color c) noexcept;

// Draws on a canvas. Nothing it's given is kept after a call returns.
class Painter {
public:
    // `scale`: canvas pixels to one unit of what's drawn (the display's scale).
    explicit Painter(raster::Canvas& canvas, float scale = 1);
    ~Painter();
    Painter(const Painter&) = delete;
    Painter& operator=(const Painter&) = delete;

    // The transform and the clip, kept and put back.
    void save();
    void restore();
    void translate(float x, float y);
    void rotate(float radians);
    void scale(float x, float y);
    // Only inside the shape from now (and inside what it was clipped to before).
    void clip(const Path& path, bool even_odd = false);
    void clipRect(float x, float y, float w, float h);
    // What's drawn until endLayer is put down as one, this see-through.
    void beginLayer(float opacity);
    void endLayer();

    void fill(const Path& path, const Brush& brush, bool even_odd = false);
    void stroke(const Path& path, const Brush& brush, const Stroke& style = {});
    void fillRect(float x, float y, float w, float h, const Brush& brush);
    // One line of text in the desktop's font, its left end at x and its baseline at y.
    // `size` as TextWidget has it (textSize(TextRole::Body)); weight 400 or 700.
    void drawText(std::string_view text, float x, float y, float size, Color color, uint16_t weight = 400);
    // How far such a line goes, and how far above and below its baseline.
    struct TextSize {
        float width = 0, ascent = 0, descent = 0;
    };
    [[nodiscard]] static TextSize measureText(std::string_view text, float size, uint16_t weight = 400);
    // A picture stretched over the rectangle.
    void drawImage(const raster::Raster& picture, float x, float y, float w, float h, float opacity = 1);
    // Every pixel see-through again (the clip left aside).
    void clear();

private:
    struct State {
        raster::Matrix ctm;
        std::shared_ptr<const raster::Canvas> mask;   // coverage of the clip (null: all)
    };
    struct Layer {
        std::unique_ptr<raster::Canvas> canvas;
        float opacity = 1;
    };
    [[nodiscard]] raster::Canvas& target() noexcept;
    void paint(const raster::Contours& device, bool even_odd, const Brush& brush);
    void narrow(const raster::Contours& device, bool even_odd);

    raster::Canvas& canvas_;
    std::vector<State> states_;
    std::vector<Layer> layers_;
};

// A line of text as its coverage: a white picture whose alpha is the glyphs, `scale`
// pixels to a unit; its top is `ascent` above the baseline. Without `render`, only the
// measures. Nothing if there's no font.
struct TextMask {
    raster::Raster mask;
    float advance = 0, ascent = 0, descent = 0;   // in units
};
[[nodiscard]] std::optional<TextMask> textMask(std::string_view text, float size, uint16_t weight, float scale, bool render = true);

// A line cut into its dashes: the pieces drawn. `closed`: its end joins its start.
[[nodiscard]] std::vector<std::vector<raster::Point>> dashed(const std::vector<raster::Point>& line, bool closed,
                                                             const std::vector<float>& dashes, float offset);

}  // namespace fbx::xkit
