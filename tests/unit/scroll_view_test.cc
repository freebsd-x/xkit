#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include "shared/protocol.h"
#include <gtest/gtest.h>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>
#include <chrono>
#include <thread>
#include "xkit/application.h"

namespace fbx::xkit::testing {
namespace shared = fbx::shared;

class ScrollViewTest : public ::testing::Test {};

TEST_F(ScrollViewTest, ConstraintsAreInfiniteForChild) {
    // A ScrollView with max constraints 500x500
    // Its child is a FlexColumn containing two 300-height boxes (total 600)
    
    // We mock this by creating a RenderScrollView and a child that wants to be 1000 height
    auto scroll_node = std::make_shared<RenderScrollView>();
    auto child_node = std::make_shared<RenderBox>(100.0f, 1000.0f);
    scroll_node->addChild(child_node);

    Constraints c{0, 500, 0, 500};
    Size scroll_size = scroll_node->layout(c);

    // The ScrollView itself should clamp to its parent's constraints
    EXPECT_EQ(scroll_size.height_, 500.0f);

    // But the child should have been allowed to layout to its full 1000 height
    EXPECT_EQ(child_node->getSize().height_, 1000.0f);
}

TEST_F(ScrollViewTest, WhatsInsideCanFillIt) {
    auto scroll_node = std::make_shared<RenderScrollView>();
    auto child_node = std::make_shared<RenderBox>(100.0f, 50.0f);
    scroll_node->addChild(child_node);
    (void)scroll_node->layout({0, 500, 300, 300});
    EXPECT_EQ(child_node->getSize().height_, 50.0f);
    scroll_node->setFills(true);
    (void)scroll_node->layout({0, 500, 300, 300});
    EXPECT_EQ(child_node->getSize().height_, 300.0f);
    EXPECT_EQ(scroll_node->maxScroll(), 0.0f);
}

// Wider than it's given room for, as a web page may be (a box is as wide as there's room, no more).
struct WideNode : RenderNode {
    [[nodiscard]] Size performLayout(const Constraints&) noexcept override { return {900.0f, 1000.0f}; }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}
};

// Across: nobody's but whoever sets it. Left alone, what's wider than the view is where it always was.
TEST_F(ScrollViewTest, AcrossOnlyWhenItsSet) {
    auto view = std::make_shared<RenderScrollView>();
    auto wide = std::make_shared<WideNode>();
    wide->addChild(std::make_shared<RenderBox>(80.0f, 60.0f));
    wide->children()[0]->setBackgroundColor({1, 0, 0, 1});
    (void)wide->children()[0]->layout({0, 80, 0, 60});
    view->addChild(wide);
    EXPECT_EQ(view->layout({0, 500, 0, 400}).width_, 500.0f);
    EXPECT_FALSE(std::signbit(wide->getOffset().x_));
    view->setScrollY(120);
    view->applyScroll();
    EXPECT_EQ(wide->getOffset().x_, 0.0f);
    EXPECT_FALSE(std::signbit(wide->getOffset().x_));
    EXPECT_EQ(wide->getOffset().y_, -120.0f);
    EXPECT_EQ(view->getScrollX(), 0.0f);
    fbx::xrender::DisplayList before;
    view->paint(before);

    view->setScrollX(150);
    view->applyScroll();
    EXPECT_EQ(wide->getOffset().x_, -150.0f);
    EXPECT_EQ(wide->getOffset().y_, -120.0f);
    EXPECT_EQ(wide->getAbsoluteOffset().x_, view->getAbsoluteOffset().x_ - 150.0f);
    EXPECT_EQ(view->getSize().width_, 500.0f);
    view->setScrollX(5000);                       // (no further than it goes)
    view->applyScroll();
    EXPECT_EQ(view->getScrollX(), view->maxScrollX());
    EXPECT_EQ(view->maxScrollX(), 400.0f);
    EXPECT_EQ(wide->getOffset().x_, -400.0f);

    view->setScrollX(0);                          // back: drawn to the byte as before
    view->applyScroll();
    fbx::xrender::DisplayList after;
    view->paint(after);
    ASSERT_EQ(before.commandCount(), after.commandCount());
    const auto a = before.getDataBuffer(), b = after.getDataBuffer();
    ASSERT_EQ(a.size(), b.size());
    EXPECT_EQ(std::memcmp(a.data(), b.data(), a.size()), 0);

    // What isn't wider has nowhere to go; nor a box that would be, which has the room there is.
    auto narrow = std::make_shared<RenderScrollView>();
    narrow->addChild(std::make_shared<RenderBox>(900.0f, 1000.0f));
    (void)narrow->layout({0, 500, 0, 400});
    narrow->setScrollX(50);
    narrow->applyScroll();
    EXPECT_EQ(narrow->getScrollX(), 0.0f);
}

TEST_F(ScrollViewTest, RowsThatWrapInTheMiddleOrFromTheLeft) {
    auto row = std::make_shared<RenderWrapRow>();
    auto box = std::make_shared<RenderBox>(100.0f, 50.0f);
    row->addChild(box);
    (void)row->layout({0, 500, 0, 500});
    EXPECT_EQ(box->getOffset().x_, 200.0f);
    row->setCentred(false);
    (void)row->layout({0, 500, 0, 500});
    EXPECT_EQ(box->getOffset().x_, 0.0f);
}

TEST_F(ScrollViewTest, ScrollingTranslatesChildOffset) {
    auto scroll_node = std::make_shared<RenderScrollView>();
    auto child_node = std::make_shared<RenderBox>(100.0f, 1000.0f);
    scroll_node->addChild(child_node);

    Constraints c{0, 500, 0, 500};
    (void)scroll_node->layout(c);

    // Initial offset should be 0
    EXPECT_EQ(child_node->getOffset().y_, 0.0f);

    // Apply scroll
    scroll_node->setScrollY(150.0f);
    (void)scroll_node->layout(c); // Re-layout updates the offset

    // Child should be shifted up
    EXPECT_EQ(child_node->getOffset().y_, -150.0f);
}

// Keyboard focus scrolls its control into view (revealInScrollViews): a
// 500-high view over 1000 of content, a 40-high control placed by hand.
namespace {
struct Reveal {
    std::shared_ptr<RenderScrollView> view = std::make_shared<RenderScrollView>();
    std::shared_ptr<RenderBox> content = std::make_shared<RenderBox>(100.0f, 1000.0f);
    std::shared_ptr<RenderBox> target;
    Reveal(float y, float h) : target(std::make_shared<RenderBox>(100.0f, h)) {
        content->addChild(target);
        view->addChild(content);
        (void)view->layout({0, 500, 0, 500});
        (void)target->layout({100, 100, h, h});
        target->setOffset({0.0f, y});
    }
    float shownTop() const { return target->getAbsoluteOffset().y_ - view->getAbsoluteOffset().y_; }
};
}  // namespace

TEST_F(ScrollViewTest, FocusBelowTheFoldScrollsDownJustEnough) {
    Reveal r(800.0f, 40.0f);
    EXPECT_TRUE(revealInScrollViews(*r.target));
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 356.0f);              // its bottom 16 above the view's
    EXPECT_FLOAT_EQ(r.shownTop() + 40.0f, 500.0f - 16.0f);
}

TEST_F(ScrollViewTest, FocusAboveScrollsUp) {
    Reveal r(100.0f, 40.0f);
    r.view->setScrollY(400.0f);
    r.view->applyScroll();
    EXPECT_TRUE(revealInScrollViews(*r.target));
    EXPECT_FLOAT_EQ(r.shownTop(), 16.0f);
}

TEST_F(ScrollViewTest, FocusAlreadyShownDoesNotMove) {
    Reveal r(200.0f, 40.0f);
    EXPECT_FALSE(revealInScrollViews(*r.target));
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 0.0f);
}

TEST_F(ScrollViewTest, FocusTallerThanTheViewShowsItsTop) {
    Reveal r(300.0f, 700.0f);
    EXPECT_TRUE(revealInScrollViews(*r.target));
    EXPECT_FLOAT_EQ(r.shownTop(), 0.0f);
}

TEST_F(ScrollViewTest, FocusNearTheEndStopsAtTheEnd) {
    // Can't scroll past the content: as far as it goes, the control in view.
    Reveal r(950.0f, 40.0f);
    (void)revealInScrollViews(*r.target);
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 500.0f);               // 1000 - 500
    EXPECT_LE(r.shownTop() + 40.0f, 500.0f);
}

// Page Up / Page Down / Home / End (scrollByKey): a 500-high view over 1000.
TEST_F(ScrollViewTest, PageKeysMoveAViewLessOverlap) {
    Reveal r(0.0f, 10.0f);
    EXPECT_TRUE(scrollByKey(*r.view, 109));                       // Page Down
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 460.0f);                // 500 - 40 kept in sight
    EXPECT_TRUE(scrollByKey(*r.view, 109));
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 500.0f);                // the end, not past it
    EXPECT_FALSE(scrollByKey(*r.view, 109));                      // nothing further
    EXPECT_TRUE(scrollByKey(*r.view, 104));                       // Page Up
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 40.0f);
}

TEST_F(ScrollViewTest, HomeAndEnd) {
    Reveal r(0.0f, 10.0f);
    EXPECT_TRUE(scrollByKey(*r.view, 107));                       // End
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 500.0f);
    EXPECT_TRUE(scrollByKey(*r.view, 102));                       // Home
    EXPECT_FLOAT_EQ(r.view->getScrollY(), 0.0f);
    EXPECT_FALSE(scrollByKey(*r.view, 30));                       // another key: no
}

TEST_F(ScrollViewTest, TheViewAroundAndTheBiggest) {
    Reveal r(100.0f, 40.0f);
    EXPECT_EQ(scrollViewAround(r.target.get()), r.view.get());
    EXPECT_EQ(mainScrollView(*r.view), r.view.get());
    // Nothing to scroll: not a candidate.
    auto still = std::make_shared<RenderScrollView>();
    auto small = std::make_shared<RenderBox>(100.0f, 100.0f);
    auto inside = std::make_shared<RenderBox>(10.0f, 10.0f);
    small->addChild(inside);
    still->addChild(small);
    (void)still->layout({0, 500, 0, 500});
    EXPECT_EQ(scrollViewAround(inside.get()), nullptr);
    EXPECT_EQ(mainScrollView(*still), nullptr);
}

// The scroll bar: thumb geometry, then a drag and a track click through the
// element (500 high over 1000: the thumb is half the 496 track).
TEST_F(ScrollViewTest, ThumbShowsHowMuchAndWhere) {
    Reveal r(0.0f, 10.0f);
    RenderScrollView::Thumb t;
    ASSERT_TRUE(r.view->thumb(t));
    EXPECT_FLOAT_EQ(t.h, 248.0f);
    EXPECT_FLOAT_EQ(t.y, 2.0f);
    r.view->setScrollY(500.0f);
    r.view->applyScroll();
    ASSERT_TRUE(r.view->thumb(t));
    EXPECT_FLOAT_EQ(t.y + t.h, 498.0f);                          // at the bottom
    auto still = std::make_shared<RenderScrollView>();
    still->addChild(std::make_shared<RenderBox>(100.0f, 100.0f));
    (void)still->layout({0, 500, 0, 500});
    EXPECT_FALSE(still->thumb(t));                               // nothing to scroll: no bar
}

namespace {
shared::InputMessage mouse(shared::InputEventType type, int x, int y, bool down) {
    shared::InputMessage m{};
    m.type_ = type;
    m.value_a_ = x;
    m.value_b_ = y;
    m.char_value_ = down ? 1 : 0;
    m.modifiers_ = 272u << 16;
    return m;
}
}  // namespace

TEST_F(ScrollViewTest, DraggingTheThumbScrolls) {
    auto sv = std::make_shared<ScrollViewWidget>(std::make_shared<Spacer>(400, 1000));
    auto el = sv->createElement();
    el->mount(nullptr);
    auto node = std::static_pointer_cast<RenderScrollView>(el->getRenderNode());
    (void)node->layout({0, 400, 0, 500});
    using T = shared::InputEventType;
    EXPECT_TRUE(el->handleEvent(mouse(T::MouseButton, 395, 100, true)));    // on the thumb
    EXPECT_TRUE(el->handleEvent(mouse(T::MouseMove, 395, 224, false)));     // down 124
    EXPECT_FLOAT_EQ(node->getScrollY(), 250.0f);                            // half the track's room
    EXPECT_TRUE(el->handleEvent(mouse(T::MouseButton, 395, 224, false)));   // let go
    (void)el->handleEvent(mouse(T::MouseMove, 395, 400, false));
    EXPECT_FLOAT_EQ(node->getScrollY(), 250.0f);                            // no longer dragging
}

// Pointed at or held, the bar is wider, and what's beside it stays where it was.
TEST_F(ScrollViewTest, TheBarIsWiderUnderThePointer) {
    auto sv = std::make_shared<ScrollViewWidget>(std::make_shared<Spacer>(400, 1000));
    auto el = sv->createElement();
    el->mount(nullptr);
    auto node = std::static_pointer_cast<RenderScrollView>(el->getRenderNode());
    (void)node->layout({0, 400, 0, 500});
    const auto wide = [&] { RenderScrollView::Thumb t; EXPECT_TRUE(node->thumb(t)); EXPECT_FLOAT_EQ(t.x + t.w, 398.0f); return t.w; };
    const auto grown = [] { for (int i = 0; i < 100 && XApplication::stepScrollers(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(4)); };
    const Offset on{390, 100};
    EXPECT_EQ(scrollBarAt(*node, {380, 100}), nullptr);
    EXPECT_EQ(scrollBarAt(*node, {390, 100}), node);
    EXPECT_FLOAT_EQ(wide(), 6.0f);
    node->pointAtBar(&on);
    EXPECT_LT(wide(), 10.0f);                                               // (not at once)
    grown();
    EXPECT_FLOAT_EQ(wide(), 10.0f);
    using T = shared::InputEventType;
    EXPECT_TRUE(el->handleEvent(mouse(T::MouseButton, 388, 100, true)));    // held, and the pointer goes off it
    node->pointAtBar(nullptr);
    grown();
    EXPECT_FLOAT_EQ(wide(), 10.0f);
    EXPECT_TRUE(el->handleEvent(mouse(T::MouseButton, 200, 100, false)));   // let go
    grown();
    EXPECT_FLOAT_EQ(wide(), 6.0f);
    prefs::g_reduce_motion = true;                                          // at once
    node->pointAtBar(&on);
    (void)XApplication::stepScrollers();
    prefs::g_reduce_motion = false;
    EXPECT_FLOAT_EQ(wide(), 10.0f);
    // Nothing to scroll: no bar to point at.
    auto still = std::make_shared<RenderScrollView>();
    still->addChild(std::make_shared<RenderBox>(400.0f, 100.0f));
    (void)still->layout({0, 400, 0, 500});
    EXPECT_EQ(scrollBarAt(*still, {395, 100}), nullptr);
}

// A notch of a mouse's wheel (kWheelNotch, 15 as libinput says) scrolls about 120 pixels:
// it went 7500, and Quick Settings' Lock button came under the pointer at once.
TEST_F(ScrollViewTest, ANotchOfTheWheelScrollsAFewLines) {
    auto sv = std::make_shared<ScrollViewWidget>(std::make_shared<Spacer>(400, 5000));
    auto el = sv->createElement();
    el->mount(nullptr);
    auto node = std::static_pointer_cast<RenderScrollView>(el->getRenderNode());
    (void)node->layout({0, 400, 0, 500});
    shared::InputMessage wheel{};
    wheel.type_ = shared::InputEventType::MouseWheel;
    wheel.value_b_ = shared::kWheelNotch;
    EXPECT_TRUE(el->handleEvent(wheel));
    for (int i = 0; i < 200 && XApplication::stepScrollers(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    EXPECT_GT(node->getScrollY(), 100.0f);
    EXPECT_LE(node->getScrollY(), 120.5f);
    // With Reduce Motion, all at once: just as far.
    prefs::g_reduce_motion = true;
    EXPECT_TRUE(el->handleEvent(wheel));
    (void)XApplication::stepScrollers();
    prefs::g_reduce_motion = false;
    EXPECT_NEAR(node->getScrollY(), 120.0f + 120.0f, 20.0f);
    // A touchpad's small moves (a fifth of a notch each) come to as much as a notch.
    const float before = node->getScrollY();
    wheel.value_b_ = 3;
    for (int i = 0; i < 5; ++i) EXPECT_TRUE(el->handleEvent(wheel));
    for (int i = 0; i < 200 && XApplication::stepScrollers(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    EXPECT_NEAR(node->getScrollY() - before, 120.0f, 20.0f);
}

TEST_F(ScrollViewTest, ClickingTheTrackMovesAPage) {
    auto sv = std::make_shared<ScrollViewWidget>(std::make_shared<Spacer>(400, 1000));
    auto el = sv->createElement();
    el->mount(nullptr);
    auto node = std::static_pointer_cast<RenderScrollView>(el->getRenderNode());
    (void)node->layout({0, 400, 0, 500});
    using T = shared::InputEventType;
    EXPECT_TRUE(el->handleEvent(mouse(T::MouseButton, 395, 450, true)));    // below the thumb
    (void)el->handleEvent(mouse(T::MouseButton, 395, 450, false));
    EXPECT_FLOAT_EQ(node->getScrollY(), 460.0f);                            // a page down
    (void)el->handleEvent(mouse(T::MouseButton, 100, 450, true));           // the content, not the bar
    (void)el->handleEvent(mouse(T::MouseButton, 100, 450, false));
    EXPECT_FLOAT_EQ(node->getScrollY(), 460.0f);
}

// One scroll view in another: the inner one is cut to the outer, which goes on
// being cut after it.
TEST_F(ScrollViewTest, ClipsNest) {
    auto outer = std::make_shared<RenderScrollView>(), inner = std::make_shared<RenderScrollView>();
    inner->addChild(std::make_shared<RenderBox>(100.0f, 1000.0f));
    outer->addChild(inner);
    (void)outer->layout({400, 400, 500, 500});   // (at just these sizes)
    (void)inner->layout({600, 600, 300, 300});
    inner->setOffset({50, 400});
    fbx::xrender::DisplayList dl;
    outer->paint(dl);
    std::vector<shared::ScissorData> sets;
    size_t resets = 0;
    for (const auto& c : dl.getCommands()) {
        if (c.type_ == shared::CommandType::ResetScissor) { ++resets; EXPECT_EQ(sets.size(), 3u); }
        if (c.type_ != shared::CommandType::SetScissor) continue;
        shared::ScissorData d{};
        std::memcpy(&d, dl.getDataBuffer().data() + c.data_offset_, sizeof d);
        sets.push_back(d);
    }
    ASSERT_EQ(sets.size(), 3u);
    EXPECT_EQ(resets, 1u);
    const auto is = [](const shared::ScissorData& d, float x, float y, float w, float h) { return d.x_ == x && d.y_ == y && d.width_ == w && d.height_ == h; };
    EXPECT_TRUE(is(sets[0], 0, 0, 400, 500));
    EXPECT_TRUE(is(sets[1], 50, 400, 350, 100));
    EXPECT_TRUE(is(sets[2], 0, 0, 400, 500));
}

} // namespace fbx::xkit::testing

TEST(ScrollView, AcrossOnATouchpadIsntUpOrDown) {
    using namespace fbx;
    using namespace fbx::xkit;
    auto sv = std::make_shared<ScrollViewWidget>(std::make_shared<Spacer>(400, 1000));
    auto el = sv->createElement();
    el->mount(nullptr);
    auto node = std::static_pointer_cast<RenderScrollView>(el->getRenderNode());
    (void)node->layout({0, 400, 0, 500});
    shared::InputMessage wheel{};
    wheel.type_ = shared::InputEventType::MouseWheel;
    wheel.value_a_ = 30;
    EXPECT_FALSE(el->handleEvent(wheel));
    for (int i = 0; i < 20 && XApplication::stepScrollers(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    EXPECT_FLOAT_EQ(node->getScrollY(), 0.0f);
}
