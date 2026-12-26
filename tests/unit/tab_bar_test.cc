// A tab bar stays the same on the screen from frame to frame, as any row does: made anew each
// time, a tab lost the keyboard before it could be opened with it.
#include "xkit/application.h"
#include "xkit/component.h"
#include "xkit/render_node.h"
#include "xkit/theme.h"
#include "xkit/widget.h"
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

namespace fbx::xkit::testing {

using W = std::shared_ptr<Widget>;

struct TabBarTest : ::testing::Test {
    void SetUp() override { XApplication::requestFocus(nullptr); }
    void TearDown() override { XApplication::requestFocus(nullptr); }
    static void frame(const std::shared_ptr<Element>& e) {
        e->syncState();
        (void)e->getRenderNode()->layout({0, 600, 0, 300});
    }
    // As the Text Editor has it: in a row that wraps.
    static std::shared_ptr<Element> show(const W& w) {
        auto e = std::make_shared<WrapRowWidget>(std::vector<W>{w})->createElement();
        e->mount(nullptr);
        frame(e);
        return e;
    }
    // Tab `i` of the bar in `e`: its header, or a button of it (0 the tab, 1 its ×).
    static std::shared_ptr<RenderNode> header(const std::shared_ptr<Element>& e, size_t i) { return e->getRenderNode()->children().at(0)->children().at(i); }
    static std::shared_ptr<Element> button(const std::shared_ptr<Element>& e, size_t i, size_t which = 0) { return header(e, i)->children().at(which)->getOwnerElement(); }
    static void click(const std::shared_ptr<Element>& e, const Element& on) {
        const auto o = on.getRenderNode()->getAbsoluteOffset();
        const auto s = on.getRenderNode()->getSize();
        shared::InputMessage m{.type_ = shared::InputEventType::MouseButton};
        m.value_a_ = static_cast<int32_t>(o.x_ + s.width_ / 2);
        m.value_b_ = static_cast<int32_t>(o.y_ + s.height_ / 2);
        m.char_value_ = 1;
        (void)e->handleEvent(m);
    }
};

TEST_F(TabBarTest, IsTheSameFromFrameToFrame) {
    auto e = show(std::make_shared<TabBarWidget>(std::vector<std::string>{"a", "b"}, 0));
    const auto bar = e->getRenderNode()->children().at(0);
    const auto a = button(e, 0), b = button(e, 1), close = button(e, 1, 1);
    for (int i = 0; i < 5; ++i) frame(e);
    EXPECT_EQ(e->getRenderNode()->children().at(0), bar);
    EXPECT_EQ(button(e, 0), a);
    EXPECT_EQ(button(e, 1), b);
    EXPECT_EQ(button(e, 1, 1), close);
}

TEST_F(TabBarTest, KeepsTheKeyboard) {
    auto e = show(std::make_shared<TabBarWidget>(std::vector<std::string>{"a", "b"}, 0));
    XApplication::requestFocus(button(e, 1));
    frame(e);
    frame(e);
    ASSERT_NE(XApplication::getFocusedElement(), nullptr);
    EXPECT_EQ(XApplication::getFocusedElement(), button(e, 1));
}

TEST_F(TabBarTest, TellsWhichIsPressed) {
    int picked = -1, closed = -1;
    auto e = show(std::make_shared<TabBarWidget>(std::vector<std::string>{"first", "second"}, 0, [&](int i) { picked = i; }, [&](int i) { closed = i; }));
    frame(e);
    click(e, *button(e, 1));
    EXPECT_EQ(picked, 1);
    EXPECT_EQ(closed, -1);
    click(e, *button(e, 0, 1));
    EXPECT_EQ(closed, 0);
}

TEST_F(TabBarTest, LosesItsClosesWhenTheyreTakenAway) {
    auto bar = std::make_shared<TabBarWidget>(std::vector<std::string>{"a", "b"}, 0);
    auto e = show(bar);
    EXPECT_EQ(header(e, 0)->children().size(), 2u);
    bar->setClosable(false);
    frame(e);
    EXPECT_EQ(header(e, 0)->children().size(), 1u);
}

// (Its colours were the theme's only because it was made again each frame.)
TEST_F(TabBarTest, FollowsTheTheme) {
    auto& themes = ThemeManager::getInstance();
    const bool was = themes.isDarkMode();
    themes.setDarkMode(true);
    auto e = show(std::make_shared<TabBarWidget>(std::vector<std::string>{"a", "b"}, 0));
    const auto fill = [&] {
        Color c{};
        EXPECT_TRUE(header(e, 0)->fillColor(themes.getCurrentTheme(), c));
        return c;
    };
    const Color dark = fill();
    themes.setDarkMode(false);
    e->onThemeChanged(themes.getCurrentTheme());
    frame(e);
    const Color light = fill(), want = themes.getCurrentTheme().surface;
    EXPECT_NE(dark.r, light.r);
    EXPECT_FLOAT_EQ(light.r, want.r);
    EXPECT_FLOAT_EQ(light.b, want.b);
    themes.setDarkMode(was);
}

// In a Component: another tab chosen, and the keyboard stays on the one it was on.
TEST_F(TabBarTest, GoesOnInAComponent) {
    struct Tabs : Component {
        int active = 0;
        W build() override {
            return std::make_shared<WrapRowWidget>(std::vector<W>{std::make_shared<TabBarWidget>(std::vector<std::string>{"a", "b"}, active, [this](int i) { setState([&] { active = i; }); })});
        }
    };
    auto tabs = std::make_shared<Tabs>();
    auto e = tabs->createElement();
    e->mount(nullptr);
    frame(e);
    const auto inner = [&] { return e->getRenderNode()->children().at(0)->getOwnerElement(); };
    const auto b = button(inner(), 1);
    XApplication::requestFocus(b);
    click(e, *b);
    frame(e);
    EXPECT_EQ(tabs->active, 1);
    EXPECT_EQ(button(inner(), 1), b);
    EXPECT_EQ(XApplication::getFocusedElement(), b);
    Color c{};
    EXPECT_TRUE(header(inner(), 1)->fillColor(ThemeManager::getInstance().getCurrentTheme(), c));
    EXPECT_FALSE(header(inner(), 0)->fillColor(ThemeManager::getInstance().getCurrentTheme(), c));
}

}  // namespace fbx::xkit::testing
