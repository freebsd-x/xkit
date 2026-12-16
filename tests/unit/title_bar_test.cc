// Unit tests for a window's own title bar: which of it takes clicks, and is it light.

#include "xkit/title_bar.h"
#include <gtest/gtest.h>
#include <memory>

using namespace fbx::xkit;
using titlebar::Span;

namespace {
struct Box : RenderNode {
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override { return {c.max_width_, c.max_height_}; }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}
};
std::shared_ptr<Box> box(float x, float y, float w, float h, CursorShape cursor = CursorShape::Inherit) {
    auto b = std::make_shared<Box>();
    b->setFixedSize(w, h);
    (void)b->layout({0, 5000, 0, 5000});
    b->setOffset({x, y});
    b->setCursor(cursor);
    return b;
}
struct Window {
    std::shared_ptr<Box> content = box(0, 0, 800, 600), bar = box(0, 0, 800, 40);
    std::vector<OverlaySpec> popups;
    Window() { content->addChild(bar); }
    [[nodiscard]] std::vector<Span> spans(size_t most = 64) const { return titlebar::spans(*content, popups, 662, 40, most); }
};
}  // namespace

TEST(TitleBar, ControlsTakeClicks) {
    Window w;
    auto tab = box(10, 4, 100, 32, CursorShape::Pointer);
    tab->addChild(box(80, 8, 16, 16, CursorShape::Pointer));   // (its own close button)
    w.bar->addChild(tab);
    w.bar->addChild(box(200, 4, 100, 32));                     // a plain label
    w.bar->addChild(box(400, 4, 500, 32, CursorShape::Text));  // a field, cut at the buttons
    auto hidden = box(120, 4, 50, 32, CursorShape::Pointer);
    hidden->setVisibility(false);
    w.bar->addChild(hidden);
    w.content->addChild(box(300, 60, 50, 20, CursorShape::Pointer));   // below the bar
    EXPECT_EQ(w.spans(), (std::vector<Span>{{10, 110}, {400, 662}}));
}

TEST(TitleBar, PopupsTakeClicks) {
    Window w;
    w.bar->addChild(box(10, 4, 100, 32, CursorShape::Pointer));
    OverlaySpec tip, menu, dialog;
    tip.interactive = false;
    w.popups = {tip};
    EXPECT_EQ(w.spans(), (std::vector<Span>{{10, 110}}));
    w.popups = {menu};
    EXPECT_EQ(w.spans(), (std::vector<Span>{{0, 662}}));      // a click anywhere closes it
    dialog.modal = true;
    dialog.bounds = {200, 100, 300, 200};
    w.popups = {dialog};
    EXPECT_TRUE(w.spans().empty());                           // the window can still be moved
    w.popups[0].bounds.y = 20;                                // (a tall one, over the bar)
    EXPECT_EQ(w.spans(), (std::vector<Span>{{200, 500}}));
}

TEST(TitleBar, TooManyAreTakenTogether) {
    Window w;
    for (float x : {0.0f, 100.0f, 130.0f, 300.0f}) w.bar->addChild(box(x, 4, 20, 32, CursorShape::Pointer));
    EXPECT_EQ(w.spans(3), (std::vector<Span>{{0, 20}, {100, 150}, {300, 320}}));
    EXPECT_EQ(w.spans(1), (std::vector<Span>{{0, 320}}));
}

TEST(TitleBar, LightOrDark) {
    Window w;
    const Theme theme{};
    const Color dark{0.05f, 0.05f, 0.1f, 1}, light{0.95f, 0.95f, 0.97f, 1};
    EXPECT_FALSE(titlebar::lightAt(*w.content, {700, 20}, theme, dark));
    EXPECT_TRUE(titlebar::lightAt(*w.content, {700, 20}, theme, light));
    w.bar->setBackgroundColor({1, 1, 1, 0.1f});   // a tint
    EXPECT_FALSE(titlebar::lightAt(*w.content, {700, 20}, theme, dark));
    w.bar->setBackgroundColor({0.1f, 0.1f, 0.12f, 1});
    EXPECT_FALSE(titlebar::lightAt(*w.content, {700, 20}, theme, light));
}
