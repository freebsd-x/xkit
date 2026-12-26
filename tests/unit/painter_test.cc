// The painter (xkit/painter.h): what each of its calls puts on a canvas.
#include "xkit/painter.h"

#include <cmath>

#include <gtest/gtest.h>

using namespace fbx::xkit;
using fbx::raster::Canvas;
using fbx::raster::Raster;

namespace {

struct Px {
    int r, g, b, a;
};
Px at(const Canvas& c, int x, int y) {
    const Raster r = c.toRaster();
    const uint8_t* p = &r.rgba[(static_cast<size_t>(y) * r.width + static_cast<size_t>(x)) * 4];
    return {p[0], p[1], p[2], p[3]};
}
constexpr Color red{1, 0, 0, 1}, blue{0, 0, 1, 1}, green{0, 1, 0, 1};

}  // namespace

// A filled rectangle, scaled by 2.
TEST(Painter, FillsARectangleAtTheDisplaysScale) {
    Canvas c(100, 100);
    Painter p(c, 2);
    p.fillRect(10, 10, 20, 20, red);
    EXPECT_TRUE(at(c, 30, 30).r == 255 && at(c, 30, 30).a == 255);
    EXPECT_TRUE(at(c, 10, 10).a == 0);
    EXPECT_TRUE(at(c, 59, 59).a == 255);
    EXPECT_TRUE(at(c, 62, 62).a == 0);
}

// A circle: inside, outside, and the hole of an even-odd ring.
TEST(Painter, EvenOddLeavesTheHole) {
    Canvas c(100, 100);
    Painter p(c);
    Path ring;
    ring.circle(50, 50, 40).circle(50, 50, 20);
    p.fill(ring, blue, true);
    EXPECT_TRUE(at(c, 50, 50).a == 0);
    EXPECT_TRUE(at(c, 50, 20).b == 255);
    EXPECT_TRUE(at(c, 2, 2).a == 0);
}

// A stroked line, and the same line dashed.
TEST(Painter, StrokesALineWholeAndDashed) {
    Canvas c(100, 40);
    Painter p(c);
    Path l;
    l.moveTo(5, 10).lineTo(95, 10);
    p.stroke(l, red, {.width = 4});
    EXPECT_TRUE(at(c, 50, 10).r == 255);
    EXPECT_TRUE(at(c, 50, 14).a == 0);
    Path d;
    d.moveTo(0, 30).lineTo(100, 30);
    p.stroke(d, green, {.width = 4, .dashes = {10, 10}});
    EXPECT_TRUE(at(c, 5, 30).g == 255);
    EXPECT_TRUE(at(c, 15, 30).a == 0);
    EXPECT_TRUE(at(c, 25, 30).g == 255);
    EXPECT_TRUE(at(c, 35, 30).a == 0);
    Canvas c2(100, 40);
    Painter p2(c2);
    p2.stroke(d, green, {.width = 4, .dashes = {10, 10}, .dash_offset = 10});
    EXPECT_TRUE(at(c2, 5, 30).a == 0);
    EXPECT_TRUE(at(c2, 15, 30).g == 255);
}

// Dashes by themselves.
TEST(Painter, DashesCutALine) {
    std::vector<fbx::raster::Point> line{{0, 0}, {10, 0}, {10, 10}};
    auto d = dashed(line, false, {4, 2}, 0);   // 0-4, 6-10, 12-16, 18-20
    EXPECT_TRUE(d.size() == 4);
    EXPECT_TRUE(d[1].size() == 2 && std::fabs(d[1][0].x - 6) < 1e-4 && std::fabs(d[1][1].x - 10) < 1e-4);
    EXPECT_TRUE(d[2].front().y > 1.9f && d[2].front().y < 2.1f);
    EXPECT_TRUE(dashed(line, false, {}, 0).size() == 1);
    EXPECT_TRUE(dashed(line, false, {0, 0}, 0).size() == 1);
    EXPECT_TRUE(dashed(line, false, {3}, 0).size() == 4);   // 0-3, 6-9, 12-15, 18-20
    auto closed = dashed({{0, 0}, {10, 0}, {10, 10}, {0, 10}}, true, {5, 5}, 0);
    EXPECT_TRUE(closed.size() == 4);
}

// Turned a quarter: a rectangle along x lies along y.
TEST(Painter, TurnsAndPutsBack) {
    Canvas c(100, 100);
    Painter p(c);
    p.translate(50, 50);
    p.rotate(3.14159265f / 2);
    p.fillRect(0, -5, 40, 10, red);
    EXPECT_TRUE(at(c, 50, 80).r == 255);
    EXPECT_TRUE(at(c, 80, 50).a == 0);
    p.save();
    p.scale(2, 2);
    p.restore();
    p.fillRect(-40, -5, 30, 10, blue);
    EXPECT_TRUE(at(c, 50, 20).b == 255);
}

// A clip, then put back.
TEST(Painter, ClipsToAShapeAndToTwo) {
    Canvas c(100, 100);
    Painter p(c);
    p.save();
    p.clip(Path().circle(50, 50, 20));
    p.fillRect(0, 0, 100, 100, red);
    p.restore();
    EXPECT_TRUE(at(c, 50, 50).r == 255);
    EXPECT_TRUE(at(c, 5, 5).a == 0);
    EXPECT_TRUE(at(c, 50, 25).a == 0 || at(c, 50, 25).a < 255);
    p.fillRect(0, 0, 10, 10, blue);
    EXPECT_TRUE(at(c, 5, 5).b == 255);
    // two clips: only where both are
    Canvas c2(100, 100);
    Painter p2(c2);
    p2.clipRect(0, 0, 50, 100);
    p2.clipRect(0, 0, 100, 50);
    p2.fillRect(0, 0, 100, 100, green);
    EXPECT_TRUE(at(c2, 25, 25).g == 255);
    EXPECT_TRUE(at(c2, 75, 25).a == 0);
    EXPECT_TRUE(at(c2, 25, 75).a == 0);
}

// A layer half see-through: two overlapping shapes in it don't show through each other.
TEST(Painter, ALayerFadesAsOne) {
    Canvas c(100, 100);
    Painter p(c);
    p.beginLayer(0.5f);
    p.fillRect(10, 10, 50, 50, red);
    p.fillRect(30, 30, 50, 50, red);
    p.endLayer();
    const Px once = at(c, 15, 15), twice = at(c, 45, 45);
    EXPECT_TRUE(once.a > 120 && once.a < 135);
    EXPECT_TRUE(twice.a == once.a);
}

// Gradients: red at one end, blue at the other; and from the middle outwards.
TEST(Painter, GradientsAlongALineAndRoundAPoint) {
    Canvas c(100, 20);
    Painter p(c);
    p.fillRect(0, 0, 100, 20, Brush::linear(0, 0, 100, 0, {{0, red}, {1, blue}}));
    EXPECT_TRUE(at(c, 2, 10).r > 240 && at(c, 2, 10).b < 15);
    EXPECT_TRUE(at(c, 97, 10).b > 240);
    EXPECT_TRUE(std::abs(at(c, 50, 10).r - at(c, 50, 10).b) < 12);
    Canvas c2(100, 100);
    Painter p2(c2);
    p2.fillRect(0, 0, 100, 100, Brush::radial(50, 50, 50, {{0, red}, {1, blue}}));
    EXPECT_TRUE(at(c2, 50, 50).r > 240);
    EXPECT_TRUE(at(c2, 50, 2).b > 230);
    // under a transform the gradient moves with the shape
    Canvas c3(200, 20);
    Painter p3(c3, 2);
    p3.fillRect(0, 0, 100, 10, Brush::linear(0, 0, 100, 0, {{0, red}, {1, blue}}));
    EXPECT_TRUE(at(c3, 195, 10).b > 240);
    EXPECT_TRUE(std::abs(at(c3, 100, 10).r - at(c3, 100, 10).b) < 12);
}

// A pattern: a 2x2 checker, each of its pixels 10 units.
TEST(Painter, APictureAsAPattern) {
    auto pic = std::make_shared<Raster>();
    pic->width = pic->height = 2;
    pic->rgba = {255, 0, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255, 255, 0, 0, 255};
    Canvas c(80, 80);
    Painter p(c);
    p.fill(Path().circle(40, 40, 38), Brush::pattern(pic, 0, 0, 10));
    EXPECT_TRUE(at(c, 25, 25).r > 200);
    EXPECT_TRUE(at(c, 35, 25).b > 200);
    EXPECT_TRUE(at(c, 45, 45).r > 200);
    EXPECT_TRUE(at(c, 1, 1).a == 0);
}

// A picture, stretched, and through a clip.
TEST(Painter, APictureStretchedThroughAClip) {
    Raster pic;
    pic.width = pic.height = 1;
    pic.rgba = {0, 255, 0, 255};
    Canvas c(50, 50);
    Painter p(c);
    p.clipRect(0, 0, 25, 50);
    p.drawImage(pic, 10, 10, 30, 30);
    EXPECT_TRUE(at(c, 20, 20).g == 255);
    EXPECT_TRUE(at(c, 35, 20).a == 0);
}

// Curves and arcs end where they say; a rounded rectangle's corner is cut.
TEST(Painter, CurvesArcsAndRoundedCorners) {
    Path q;
    q.moveTo(0, 0).quadTo(50, 100, 100, 0).cubicTo(120, 0, 120, 50, 100, 50);
    auto f = q.flattened(1);
    EXPECT_TRUE(f.size() == 1 && !f[0].closed);
    EXPECT_TRUE(std::fabs(f[0].points.back().x - 100) < 1e-3 && std::fabs(f[0].points.back().y - 50) < 1e-3);
    Path a;
    a.arc(50, 50, 10, 0, 3.14159265f);
    auto fa = a.flattened(1);
    EXPECT_TRUE(std::fabs(fa[0].points.front().x - 60) < 1e-3);
    EXPECT_TRUE(std::fabs(fa[0].points.back().x - 40) < 1e-2);
    EXPECT_TRUE(fa[0].points[fa[0].points.size() / 2].y > 59);
    Canvas c(60, 60);
    Painter p(c);
    p.fill(Path().roundedRect(5, 5, 50, 50, 15), red);
    EXPECT_TRUE(at(c, 6, 6).a == 0);
    EXPECT_TRUE(at(c, 30, 6).r == 255);
    EXPECT_TRUE(at(c, 12, 12).a == 255);
}
