// Widget rendering verification: build a widget → element → RenderNode, lay it
// out, paint into a DisplayList, and assert the emitted draw commands (position,
// size, colour). This covers the widget pipeline (layout → RenderNode::paint →
// DrawCommands) without Vulkan — the GPU rasterisation of those commands is
// generic and covered separately by the compositor offscreen_render test.

#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include "xrender/display_list.h"
#include "shared/protocol.h"
#include <gtest/gtest.h>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

using namespace fbx::xkit;
namespace shared = fbx::shared;

namespace {
// Decode all DrawRect commands from a DisplayList.
std::vector<shared::RectData> rects(const fbx::xrender::DisplayList& dl) {
    std::vector<shared::RectData> out;
    auto cmds = dl.getCommands();
    auto buf  = dl.getDataBuffer();
    for (const auto& c : cmds) {
        if (c.type_ != shared::CommandType::DrawRect) continue;
        if (c.data_offset_ + sizeof(shared::RectData) > buf.size()) continue;
        shared::RectData r{};
        std::memcpy(&r, buf.data() + c.data_offset_, sizeof(r));
        out.push_back(r);
    }
    return out;
}

// Paint a widget's laid-out tree into a fresh DisplayList.
fbx::xrender::DisplayList paintWidget(std::shared_ptr<Widget> w, float vw, float vh,
                                      fbx::xrender::DisplayList& dl) {
    auto el = w->createElement();
    el->mount(nullptr);
    (void)el->getRenderNode()->layout(Constraints{0, vw, 0, vh});
    el->getRenderNode()->paint(dl, {0.0f, 0.0f});
    return {};  // dl filled by reference
}

bool near(float a, float b, float eps = 0.5f) { return std::abs(a - b) < eps; }
}  // namespace

TEST(WidgetRender, ContainerEmitsColouredRectOfItsSize) {
    auto box = std::make_shared<ContainerWidget>();
    box->setFixedSize(100.0f, 50.0f);
    box->setBackgroundColor(Color{1.0f, 0.0f, 0.0f, 1.0f});   // red

    fbx::xrender::DisplayList dl;
    paintWidget(box, 500, 500, dl);

    auto rs = rects(dl);
    // At least one red rect of the container's size at the origin.
    bool found = false;
    for (const auto& r : rs)
        if (near(r.width_, 100) && near(r.height_, 50) &&
            near(r.r_, 1) && near(r.g_, 0) && near(r.b_, 0)) { found = true; break; }
    EXPECT_TRUE(found) << "no 100x50 red rect among " << rs.size() << " rects";
}

// Its colour was painted square first, then round: the square showed at the corners.
TEST(WidgetRender, AColouredButtonHasNoSquareBehindIt) {
    auto btn = std::make_shared<ButtonWidget>("New", [] {});
    btn->setBackgroundColor(Color{0.2f, 0.2f, 0.3f, 1.0f});
    fbx::xrender::DisplayList unasked;
    paintWidget(btn, 500, 500, unasked);
    ASSERT_FALSE(rects(unasked).empty());
    for (const auto& r : rects(unasked)) EXPECT_FLOAT_EQ(r.border_radius_, 12.0f);

    btn->setBorderRadius(6.0f);
    fbx::xrender::DisplayList asked;
    paintWidget(btn, 500, 500, asked);
    for (const auto& r : rects(asked)) EXPECT_FLOAT_EQ(r.border_radius_, 6.0f);
}

TEST(WidgetRender, FlexColumnStacksChildrenVertically) {
    auto a = std::make_shared<ContainerWidget>();
    a->setFixedSize(100.0f, 30.0f);
    a->setBackgroundColor(Color{1.0f, 0.0f, 0.0f, 1.0f});
    auto b = std::make_shared<ContainerWidget>();
    b->setFixedSize(100.0f, 30.0f);
    b->setBackgroundColor(Color{0.0f, 0.0f, 1.0f, 1.0f});   // blue
    auto col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{a, b});

    fbx::xrender::DisplayList dl;
    paintWidget(col, 500, 500, dl);

    auto rs = rects(dl);
    // The blue child must be painted below the red one (stacked, y ≈ 30).
    std::optional<float> red_y, blue_y;
    for (const auto& r : rs) {
        if (near(r.r_, 1) && near(r.b_, 0) && near(r.height_, 30)) red_y = r.y_;
        if (near(r.b_, 1) && near(r.r_, 0) && near(r.height_, 30)) blue_y = r.y_;
    }
    ASSERT_TRUE(red_y.has_value());
    ASSERT_TRUE(blue_y.has_value());
    EXPECT_TRUE(near(*red_y, 0));
    EXPECT_TRUE(near(*blue_y, 30)) << "blue at y=" << *blue_y << " (expected ~30)";
    EXPECT_GT(*blue_y, *red_y);
}

TEST(WidgetRender, ParentOffsetTranslatesDraws) {
    auto box = std::make_shared<ContainerWidget>();
    box->setFixedSize(40.0f, 40.0f);
    box->setBackgroundColor(Color{0.0f, 1.0f, 0.0f, 1.0f});   // green

    auto el = box->createElement();
    el->mount(nullptr);
    (void)el->getRenderNode()->layout(Constraints{0, 500, 0, 500});

    fbx::xrender::DisplayList dl;
    el->getRenderNode()->paint(dl, {25.0f, 60.0f});   // painted at a parent offset

    bool found = false;
    for (const auto& r : rects(dl))
        if (near(r.width_, 40) && near(r.height_, 40) && near(r.x_, 25) && near(r.y_, 60))
            { found = true; break; }
    EXPECT_TRUE(found) << "green rect not translated to (25,60)";
}

namespace {
// Leaves its stack full of 0xab, where the next call's locals will be.
__attribute__((noinline)) void scribbleOnTheStack() {
    volatile unsigned char junk[4096];
    for (auto& b : junk) b = 0xab;
}
}  // namespace

// An image's command is the same bytes every time it is painted, its padding
// included: frames are compared byte for byte, and one that differs is sent.
TEST(WidgetRender, AnImagePaintsTheSameBytesEveryTime) {
    RenderImage image(std::vector<uint8_t>(4 * 4 * 4, 0x80), 4, 4, 24.0f, 24.0f);
    (void)image.layout(Constraints{0, 100, 0, 100});
    std::vector<std::vector<uint8_t>> painted;
    for (int i = 0; i < 2; i++) {
        scribbleOnTheStack();
        fbx::xrender::DisplayList dl;
        image.paint(dl, {34.0f, 1028.0f});
        ASSERT_EQ(1u, dl.getCommands().size());
        ASSERT_EQ(shared::CommandType::DrawImage, dl.getCommands()[0].type_);
        auto buf = dl.getDataBuffer();
        painted.emplace_back(buf.begin(), buf.end());
    }
    ASSERT_EQ(sizeof(shared::ImageData), painted[0].size());
    EXPECT_EQ(painted[0], painted[1]);
    // Between texture_id_ and the pointer, and after opacity_: zeros.
    const size_t gap = offsetof(shared::ImageData, texture_id_) + sizeof(uint32_t);
    for (size_t at = gap; at < offsetof(shared::ImageData, pixel_ptr_); at++)
        EXPECT_EQ(0, painted[0][at]) << at;
    for (size_t at = offsetof(shared::ImageData, opacity_) + sizeof(float);
         at < sizeof(shared::ImageData); at++)
        EXPECT_EQ(0, painted[0][at]) << at;
}

// A Spacer takes the grow, basis and margin set on it, as any widget does: blank
// cells in a row of equal columns (a month grid's days before the 1st) get their
// share of the width. A flexible one flexes with none set.
TEST(SpacerLayout, TakesTheGrowAndBasisSetOnIt) {
    std::vector<std::shared_ptr<Widget>> cells;
    for (int i = 0; i < 7; ++i) {
        std::shared_ptr<Widget> cell = i < 3 ? std::static_pointer_cast<Widget>(std::make_shared<Spacer>(0, 10))
                                             : std::make_shared<ContainerWidget>();
        cell->setFlexGrow(1.0f);
        cell->setFlexBasis(0.0f);
        cells.push_back(cell);
    }
    auto row = std::make_shared<FlexRow>(cells);
    auto el = row->createElement();
    el->mount(nullptr);
    (void)el->getRenderNode()->layout(Constraints{700, 700, 0, 100});
    const auto& kids = el->getRenderNode()->children();
    ASSERT_EQ(kids.size(), 7u);
    for (const auto& k : kids) EXPECT_TRUE(near(k->getSize().width_, 100.0f)) << k->getSize().width_;
}

TEST(SpacerLayout, AFlexibleOneFillsWhatsLeftAndKeepsItsMargin) {
    auto left = std::make_shared<ContainerWidget>(100, 20);
    auto gap = std::make_shared<Spacer>(12, 1, true);
    auto right = std::make_shared<ContainerWidget>(124, 20);
    auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{left, gap, right});
    auto el = row->createElement();
    el->mount(nullptr);
    (void)el->getRenderNode()->layout(Constraints{500, 500, 0, 100});
    const auto& kids = el->getRenderNode()->children();
    ASSERT_EQ(kids.size(), 3u);
    EXPECT_TRUE(near(kids[1]->getSize().width_, 500.0f - 100.0f - 124.0f)) << kids[1]->getSize().width_;

    auto margined = std::make_shared<Spacer>(10, 10);
    margined->setMargin(0, 0, 0, 30);
    auto row2 = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{margined, std::make_shared<ContainerWidget>(10, 10)});
    auto el2 = row2->createElement();
    el2->mount(nullptr);
    (void)el2->getRenderNode()->layout(Constraints{0, 500, 0, 100});
    EXPECT_TRUE(near(el2->getRenderNode()->getSize().width_, 50.0f)) << el2->getRenderNode()->getSize().width_;
}
