// TouchRouter: one finger on a touchscreen for widgets made for the mouse.
// A 500-high scroll view over 1000 of content fills x 0..400; to its right,
// nothing scrolls.
#include "xkit/touch_router.h"
#include "xkit/render_node.h"
#include "shared/protocol.h"
#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace fbx::xkit::testing {
namespace shared = fbx::shared;
using T = shared::InputEventType;

namespace {
struct Rig {
    std::shared_ptr<RenderScrollView> view = std::make_shared<RenderScrollView>();
    std::shared_ptr<RenderBox> content = std::make_shared<RenderBox>(400.0f, 1000.0f);
    bool widget_takes_touch = false;
    bool gliding = false;                 // the view was gliding when touched
    std::vector<shared::InputMessage> raw, pointer;
    std::vector<float> flings;            // non-zero flings only
    int stops = 0;                        // fling(0)
    TouchRouter router{{
        .raw = [this](const shared::InputMessage& m) { raw.push_back(m); return widget_takes_touch; },
        .pointer = [this](const shared::InputMessage& m) { pointer.push_back(m); },
        .scrollAt = [this](Offset at) -> RenderScrollView* {
            return at.x_ >= 0 && at.x_ < 400 && at.y_ >= 0 && at.y_ < 500 ? view.get() : nullptr;
        },
        .changed = [] {},
    }};

    Rig() {
        view->addChild(content);
        (void)view->layout(Constraints{0, 400, 0, 500});
        view->setFlinger([this](float v) {
            if (v == 0.0f) ++stops; else flings.push_back(v);
            return std::exchange(gliding, false);
        });
    }
    void touch(T type, float x, float y, double t, uint32_t slot = 0) {
        shared::InputMessage m{};
        m.type_ = type;
        m.value_a_ = static_cast<int32_t>(x);
        m.value_b_ = static_cast<int32_t>(y);
        m.modifiers_ = slot;
        router.handle(m, t);
    }
    void up(double t) { touch(T::TouchUp, 0, 0, t); }
};

bool isMove(const shared::InputMessage& m, int x, int y) {
    return m.type_ == T::MouseMove && m.value_a_ == x && m.value_b_ == y;
}
bool isButton(const shared::InputMessage& m, int x, int y, uint32_t pressed) {
    return m.type_ == T::MouseButton && m.value_a_ == x && m.value_b_ == y &&
           m.char_value_ == pressed && (m.modifiers_ >> 16) == 272u;
}
}  // namespace

TEST(TouchRouterTest, TapIsAClickWhereTheFingerWas) {
    Rig r;
    r.touch(T::TouchDown, 100, 100, 0);
    r.up(80);
    ASSERT_EQ(r.pointer.size(), 3u);
    EXPECT_TRUE(isMove(r.pointer[0], 100, 100));
    EXPECT_TRUE(isButton(r.pointer[1], 100, 100, 1));
    EXPECT_TRUE(isButton(r.pointer[2], 100, 100, 0));
    EXPECT_EQ(r.view->getScrollY(), 0.0f);
}

TEST(TouchRouterTest, AWobbleUnderTheSlopIsStillATap) {
    Rig r;
    r.touch(T::TouchDown, 100, 100, 0);
    r.touch(T::TouchMove, 104, 106, 20);   // 7.2 px
    r.up(60);
    ASSERT_EQ(r.pointer.size(), 3u);
    EXPECT_TRUE(isButton(r.pointer[1], 100, 100, 1));
    EXPECT_EQ(r.view->getScrollY(), 0.0f);
}

TEST(TouchRouterTest, DraggingUpScrollsWithTheFingerAndClicksNothing) {
    Rig r;
    r.touch(T::TouchDown, 100, 300, 0);
    r.touch(T::TouchMove, 100, 288, 10);   // past the slop: scrolling from here
    EXPECT_TRUE(r.router.scrolling());
    r.touch(T::TouchMove, 100, 188, 400);
    EXPECT_EQ(r.view->getScrollY(), 100.0f);
    r.touch(T::TouchMove, 100, 238, 800);  // back down a little
    EXPECT_EQ(r.view->getScrollY(), 50.0f);
    r.up(1000);                             // (stopped long before: no glide)
    EXPECT_TRUE(r.pointer.empty());
    EXPECT_TRUE(r.flings.empty());
}

TEST(TouchRouterTest, ItStopsAtTheEnds) {
    Rig r;
    r.touch(T::TouchDown, 100, 450, 0);
    r.touch(T::TouchMove, 100, 438, 10);
    r.touch(T::TouchMove, 100, -800, 300);  // far more than the 500 there is
    EXPECT_EQ(r.view->getScrollY(), 500.0f);
    r.touch(T::TouchMove, 100, 2000, 600);
    EXPECT_EQ(r.view->getScrollY(), 0.0f);
}

TEST(TouchRouterTest, LettingGoWhileMovingGlidesOnAtTheFingersSpeed) {
    Rig r;
    r.touch(T::TouchDown, 100, 400, 0);
    r.touch(T::TouchMove, 100, 380, 10);
    r.touch(T::TouchMove, 100, 300, 50);    // up 80 px in 40 ms: 2 px/ms
    r.up(55);
    ASSERT_EQ(r.flings.size(), 1u);
    // The finger went up, the page goes on down it: 2 px/ms is 33.3 px a frame.
    // (Over the last 100 ms: 100 px in 50 ms, the same 2 px/ms.)
    EXPECT_NEAR(r.flings[0], 2.0f * 1000.0f / 60.0f, 0.5f);
}

TEST(TouchRouterTest, StoppingBeforeLettingGoDoesNotGlide) {
    Rig r;
    r.touch(T::TouchDown, 100, 400, 0);
    r.touch(T::TouchMove, 100, 380, 10);
    r.touch(T::TouchMove, 100, 300, 50);
    r.up(300);                              // held still for 250 ms first
    EXPECT_TRUE(r.flings.empty());
}

TEST(TouchRouterTest, ATouchOnAGlidingPageOnlyStopsIt) {
    Rig r;
    r.gliding = true;
    r.touch(T::TouchDown, 100, 100, 0);
    EXPECT_EQ(r.stops, 1);
    r.up(60);
    EXPECT_TRUE(r.pointer.empty());         // no click on what slid under the finger
    // ...but a page at rest is clicked.
    r.touch(T::TouchDown, 100, 100, 1000);
    r.up(1060);
    EXPECT_EQ(r.pointer.size(), 3u);
}

TEST(TouchRouterTest, AWidgetThatHandlesTouchGetsItAsItIs) {
    Rig r;
    r.widget_takes_touch = true;
    r.touch(T::TouchDown, 100, 300, 0);
    r.touch(T::TouchMove, 100, 100, 50);
    r.up(100);
    EXPECT_EQ(r.raw.size(), 3u);
    EXPECT_TRUE(r.pointer.empty());
    EXPECT_EQ(r.view->getScrollY(), 0.0f);
}

TEST(TouchRouterTest, ASidewaysDragIsAMouseDrag) {
    Rig r;   // (a slider on the page, say)
    r.touch(T::TouchDown, 100, 100, 0);
    r.touch(T::TouchMove, 140, 104, 30);
    r.touch(T::TouchMove, 180, 106, 60);
    r.up(90);
    ASSERT_EQ(r.pointer.size(), 5u);
    EXPECT_TRUE(isMove(r.pointer[0], 100, 100));
    EXPECT_TRUE(isButton(r.pointer[1], 100, 100, 1));   // pressed where it started
    EXPECT_TRUE(isMove(r.pointer[2], 140, 104));
    EXPECT_TRUE(isMove(r.pointer[3], 180, 106));
    EXPECT_TRUE(isButton(r.pointer[4], 180, 106, 0));   // let go where it ended
    EXPECT_EQ(r.view->getScrollY(), 0.0f);
}

TEST(TouchRouterTest, WhereNothingScrollsADragIsAMouseDrag) {
    Rig r;
    r.touch(T::TouchDown, 450, 100, 0);
    r.touch(T::TouchMove, 450, 200, 30);
    r.up(60);
    ASSERT_EQ(r.pointer.size(), 4u);
    EXPECT_TRUE(isButton(r.pointer[1], 450, 100, 1));
    EXPECT_TRUE(isMove(r.pointer[2], 450, 200));
    EXPECT_TRUE(isButton(r.pointer[3], 450, 200, 0));
}

TEST(TouchRouterTest, OtherFingersGoToTheWidgetsAsTheyAre) {
    Rig r;
    r.touch(T::TouchDown, 100, 100, 0, 1);
    r.touch(T::TouchMove, 100, 300, 30, 1);
    r.touch(T::TouchUp, 0, 0, 60, 1);
    EXPECT_EQ(r.raw.size(), 3u);
    EXPECT_TRUE(r.pointer.empty());
    EXPECT_EQ(r.view->getScrollY(), 0.0f);
}

}  // namespace fbx::xkit::testing
