#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include <gtest/gtest.h>
#include <memory>

namespace fbx::xkit::testing {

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

} // namespace fbx::xkit::testing
