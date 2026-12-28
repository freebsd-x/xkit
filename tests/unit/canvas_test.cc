// CanvasWidget (xkit/canvas.h): what an app draws is shown at the display's scale, and
// drawn again only when, and where, the app says so.
#include "xkit/application.h"
#include "xkit/canvas.h"
#include "xkit/element.h"
#include "xkit/render_node.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

using namespace fbx;
using namespace fbx::xkit;

namespace {

struct Shown {
    shared::ImageData img{};
    bool any = false;
    [[nodiscard]] int alpha(uint32_t x, uint32_t y) const { return img.pixel_ptr_[(static_cast<size_t>(y) * img.pixel_width_ + x) * 4 + 3]; }
    [[nodiscard]] int red(uint32_t x, uint32_t y) const { return img.pixel_ptr_[(static_cast<size_t>(y) * img.pixel_width_ + x) * 4]; }
};

class CanvasTest : public ::testing::Test {
protected:
    void TearDown() override { prefs::g_display_scale = 1.0f; }

    // One frame of it, this large.
    Shown frame(Element& el, float w, float h) {
        el.syncState();
        (void)el.getRenderNode()->layout(Constraints{0, w, 0, h});
        xrender::DisplayList dl;
        el.getRenderNode()->paint(dl);
        Shown out;
        for (const auto& c : dl.getCommands())
            if (c.type_ == shared::CommandType::DrawImage) {
                std::memcpy(&out.img, dl.getDataBuffer().data() + c.data_offset_, sizeof(out.img));
                out.any = true;
            }
        return out;
    }
};

}  // namespace

TEST_F(CanvasTest, DrawsAtTheDisplaysScaleAndOnlyWhenAsked) {
    int drawn = 0;
    auto w = std::make_shared<CanvasWidget>([&](Painter& p, float width, float height) {
        ++drawn;
        EXPECT_FLOAT_EQ(width, 100);
        EXPECT_FLOAT_EQ(height, 40);
        p.fillRect(10, 10, 20, 20, Color{1, 0, 0, 1});
    });
    w->setHeight(40);
    auto el = w->createElement();
    el->mount(nullptr);
    Shown a = frame(*el, 100, 500);                      // as wide as it's given, 40 tall
    ASSERT_TRUE(a.any);
    EXPECT_EQ(a.img.pixel_width_, 100u);
    EXPECT_EQ(a.img.pixel_height_, 40u);
    EXPECT_EQ(a.red(20, 20), 255);
    EXPECT_EQ(a.alpha(5, 5), 0);
    const uint32_t id = a.img.texture_id_;
    EXPECT_EQ(frame(*el, 100, 500).img.texture_id_, id);   // nothing changed: the same picture
    EXPECT_EQ(drawn, 1);
    w->redraw();
    EXPECT_NE(frame(*el, 100, 500).img.texture_id_, id);
    EXPECT_EQ(drawn, 2);

    prefs::g_display_scale = 2.0f;                       // sharp on another display
    a = frame(*el, 100, 500);
    EXPECT_EQ(drawn, 3);
    EXPECT_EQ(a.img.pixel_width_, 200u);
    EXPECT_FLOAT_EQ(a.img.width_, 100);
    EXPECT_EQ(a.red(40, 40), 255);
    EXPECT_EQ(a.alpha(10, 10), 0);
}

// With setFlexGrow it fills what the others in a column leave (an app's board over a bar of
// controls), and isn't the 150 it is where nothing bounds it.
TEST_F(CanvasTest, FillsWhatIsLeftOfAColumn) {
    float seen_w = 0, seen_h = 0;
    auto canvas = std::make_shared<CanvasWidget>([&](Painter&, float width, float height) { seen_w = width, seen_h = height; });
    canvas->setFlexGrow(1);
    auto column = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{canvas, std::make_shared<Spacer>(10, 60)});
    auto el = column->createElement();
    el->mount(nullptr);
    const Shown s = frame(*el, 400, 500);
    ASSERT_TRUE(s.any);
    EXPECT_FLOAT_EQ(seen_w, 400);
    EXPECT_FLOAT_EQ(seen_h, 440);
    EXPECT_FLOAT_EQ(s.img.height_, 440);
    el->unmount();
}

TEST_F(CanvasTest, OnlyThePartAskedForChanges) {
    Color now{1, 0, 0, 1};
    auto w = std::make_shared<CanvasWidget>([&](Painter& p, float width, float height) { p.fillRect(0, 0, width, height, now); });
    w->setFixedSize(60, 60);
    auto el = w->createElement();
    el->mount(nullptr);
    (void)frame(*el, 500, 500);
    now = {0, 0, 1, 1};
    w->redraw(10, 10, 20, 20);
    const Shown a = frame(*el, 500, 500);
    EXPECT_EQ(a.img.pixel_width_, 60u);
    EXPECT_EQ(a.red(20, 20), 0);                         // blue in the part
    EXPECT_EQ(a.red(5, 5), 255);                         // red as before around it
    EXPECT_EQ(a.red(40, 40), 255);
    EXPECT_EQ(a.alpha(10, 10), 255);                     // nothing half drawn at its edge
}

TEST_F(CanvasTest, SaysWhereThePointerIs) {
    std::vector<std::tuple<float, float, bool>> said;
    auto w = std::make_shared<CanvasWidget>([](Painter&, float, float) {});
    w->setFixedSize(50, 50);
    w->setOnPointer([&](float x, float y, bool over) { said.emplace_back(x, y, over); });
    auto el = w->createElement();
    el->mount(nullptr);
    (void)frame(*el, 500, 500);
    for (int x : {20, 80, 90}) {                         // over it, then off it: told once
        shared::InputMessage m{};
        m.type_ = shared::InputEventType::MouseMove;
        m.value_a_ = x;
        m.value_b_ = 10;
        (void)el->handleEvent(m);
    }
    ASSERT_EQ(said.size(), 2u);
    EXPECT_EQ(said[0], std::make_tuple(20.0f, 10.0f, true));
    EXPECT_FALSE(std::get<2>(said[1]));
}

// A button is told where it goes down over the canvas, and going up wherever that is; one
// that went down elsewhere isn't the canvas's.
TEST_F(CanvasTest, ButtonsAndAFinger) {
    std::vector<std::tuple<uint32_t, bool, float, float>> said;
    auto w = std::make_shared<CanvasWidget>([](Painter&, float, float) {});
    w->setFixedSize(60, 30);
    w->setOnButton([&](uint32_t button, bool down, float x, float y) { said.emplace_back(button, down, x, y); });
    auto el = w->createElement();
    el->mount(nullptr);
    (void)frame(*el, 500, 500);
    const auto send = [&](shared::InputEventType type, int x, int y, bool down, uint32_t button) {
        shared::InputMessage m{};
        m.type_ = type, m.value_a_ = x, m.value_b_ = y, m.char_value_ = down ? 1 : 0, m.modifiers_ = button << 16;
        return el->handleEvent(m);
    };
    using enum shared::InputEventType;
    EXPECT_FALSE(send(MouseButton, 200, 10, true, 272));        // beside it
    EXPECT_FALSE(send(MouseButton, 20, 10, false, 272));        // let go over it: not its press
    EXPECT_TRUE(said.empty());
    EXPECT_TRUE(send(MouseButton, 20, 10, true, 272));
    EXPECT_TRUE(send(MouseButton, 21, 10, true, 273));
    EXPECT_TRUE(send(MouseButton, 200, 40, false, 272));
    EXPECT_TRUE(send(MouseButton, 21, 10, false, 273));
    EXPECT_TRUE(send(TouchDown, 5, 6, false, 0));
    (void)send(TouchMove, 9, 6, false, 0);
    (void)send(TouchUp, 0, 0, false, 0);
    ASSERT_EQ(said.size(), 6u);
    EXPECT_EQ(said[0], std::make_tuple(272u, true, 20.0f, 10.0f));
    EXPECT_EQ(said[2], std::make_tuple(272u, false, 200.0f, 40.0f));
    EXPECT_EQ(said[3], std::make_tuple(273u, false, 21.0f, 10.0f));
    EXPECT_EQ(said[4], std::make_tuple(272u, true, 5.0f, 6.0f));
    EXPECT_EQ(said[5], std::make_tuple(272u, false, 9.0f, 6.0f));
}

// Text is put down with its baseline where it's asked for, in its colour. (Without a font
// on the machine there's nothing to see.)
TEST_F(CanvasTest, TextStandsOnItsBaseline) {
    const auto size = Painter::measureText("HHH", 20);
    if (!(size.width > 0)) GTEST_SKIP() << "no font";
    EXPECT_GT(size.ascent, 10);
    EXPECT_GT(Painter::measureText("HHHHHH", 20).width, size.width * 1.8f);
    raster::Canvas c(120, 60);
    Painter p(c);
    p.drawText("HHH", 10, 40, 20, Color{1, 0, 0, 1});
    const raster::Raster r = c.toRaster();
    int top = 60, bottom = -1, left = 120, right = -1;
    for (int y = 0; y < 60; ++y)
        for (int x = 0; x < 120; ++x) {
            const uint8_t* px = &r.rgba[static_cast<size_t>(y * 120 + x) * 4];
            if (px[3] < 128) continue;
            EXPECT_GT(px[0], 250);
            EXPECT_LT(px[2], 5);
            top = std::min(top, y), bottom = std::max(bottom, y), left = std::min(left, x), right = std::max(right, x);
        }
    EXPECT_NEAR(bottom, 39, 1);                          // an H ends on the baseline
    EXPECT_LT(top, 30);
    EXPECT_GE(left, 10);
    EXPECT_LE(right, 10 + static_cast<int>(size.width) + 1);
}

// On the graphics card (here: Vulkan worked out by the processor) it shows the same
// drawing; and with no card, or once the card is gone, the processor draws as ever.
TEST_F(CanvasTest, DrawnByTheCardOrElseByTheProcessor) {
    int drawn = 0;
    auto w = std::make_shared<CanvasWidget>([&](Painter& p, float width, float height) {
        ++drawn;
        p.fillRect(0, 0, width, height, Color{0, 0, 1, 1});
        p.fill(Path().circle(30, 30, 20), Color{1, 0, 0, 1});
    });
    w->setFixedSize(60, 60);
    w->setOnCard(true);
    auto el = w->createElement();
    el->mount(nullptr);

    // Not prepared: the processor.
    Shown a = frame(*el, 500, 500);
    ASSERT_TRUE(a.any);
    EXPECT_EQ(CanvasWidget::cardFrames(), 0u);
    EXPECT_EQ(a.red(30, 30), 255);
    EXPECT_EQ(a.red(3, 3), 0);
    const std::vector<uint8_t> by_processor(a.img.pixel_ptr_, a.img.pixel_ptr_ + 60 * 60 * 4);

    if (!CanvasWidget::prepareCard(true)) GTEST_SKIP() << "no Vulkan here: " << CanvasWidget::cardProblem();
    const uint64_t before = CanvasWidget::cardFrames();
    EXPECT_EQ(frame(*el, 500, 500).img.texture_id_, a.img.texture_id_) << "nothing changed: not drawn again";
    w->redraw(0, 0, 10, 10);                             // a part asked for: the card draws all
    a = frame(*el, 500, 500);
    EXPECT_EQ(CanvasWidget::cardFrames(), before + 1);
    EXPECT_EQ(drawn, 2);
    EXPECT_EQ(a.img.pixel_width_, 60u);
    EXPECT_EQ(a.red(30, 30), 255);
    EXPECT_EQ(a.red(3, 3), 0);
    EXPECT_EQ(a.alpha(3, 3), 255);
    size_t far = 0;                                      // alike but for the circle's edge
    for (size_t i = 0; i < by_processor.size(); ++i) far += std::abs(int(by_processor[i]) - int(a.img.pixel_ptr_[i])) > 24;
    EXPECT_LT(far, by_processor.size() / 50);

    w->setOnCard(false);                                 // and back: all of it, by the processor
    a = frame(*el, 500, 500);
    EXPECT_EQ(CanvasWidget::cardFrames(), before + 1);
    EXPECT_TRUE(std::equal(by_processor.begin(), by_processor.end(), a.img.pixel_ptr_));

    w->setOnCard(true);
    CanvasWidget::closeCard();                           // the card gone: the processor still draws
    a = frame(*el, 500, 500);
    EXPECT_EQ(CanvasWidget::cardFrames(), before + 1);
    w->redraw();
    a = frame(*el, 500, 500);
    EXPECT_TRUE(std::equal(by_processor.begin(), by_processor.end(), a.img.pixel_ptr_));
}
