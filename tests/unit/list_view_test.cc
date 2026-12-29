// The list Files shows a folder in: clicks, keys, and only what's in sight drawn.
#include "xkit/application.h"
#include "xkit/element.h"
#include "xkit/list_view.h"
#include "xkit/overlay.h"
#include "shared/icons.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>

using namespace fbx;
using namespace fbx::xkit;

namespace {
constexpr uint32_t kLeft = 272u << 16, kRight = 273u << 16, kShift = 1, kCtrl = 2;

struct Fixture {
    std::shared_ptr<ListViewWidget> list = std::make_shared<ListViewWidget>();
    std::shared_ptr<ScrollViewWidget> scroll = std::make_shared<ScrollViewWidget>(list);
    std::shared_ptr<Element> el;
    std::vector<size_t> opened, menus, dragged;

    explicit Fixture(size_t n) {
        std::vector<ListRow> rows;
        for (size_t i = 0; i < n; ++i) rows.push_back({"file " + std::to_string(i), ListRow::Icon::File, {}, false});
        list->setRows(std::move(rows));
        list->setOnOpen([this](size_t i) { opened.push_back(i); });
        list->setOnMenu([this](size_t i, float, float) { menus.push_back(i); });
        list->setDragData([this](size_t i) -> std::optional<std::string> { dragged.push_back(i); return std::nullopt; });
        el = scroll->createElement();
        el->mount(nullptr);
        frame();
    }
    ~Fixture() { XApplication::requestFocus(nullptr); }
    void frame() {
        el->syncState();
        (void)el->getRenderNode()->layout(Constraints{400.0f, 400.0f, 200.0f, 200.0f});
    }
    RenderScrollView& view() { return static_cast<RenderScrollView&>(*el->getRenderNode()); }
    void mouse(float x, float y, bool down, uint32_t mods = kLeft) {
        shared::InputMessage m{};
        m.type_ = shared::InputEventType::MouseButton;
        m.value_a_ = static_cast<int32_t>(x);
        m.value_b_ = static_cast<int32_t>(y);
        m.char_value_ = down ? 1 : 0;
        m.modifiers_ = mods;
        (void)el->handleEvent(m);
        frame();
    }
    void click(size_t row, uint32_t keys = 0) {          // as it's scrolled now
        const float y = static_cast<float>(row) * 40.0f + 20.0f - view().getScrollY();
        mouse(80, y, true, kLeft | keys);
        mouse(80, y, false, kLeft | keys);
    }
    void move(float x, float y) {
        shared::InputMessage m{};
        m.type_ = shared::InputEventType::MouseMove;
        m.value_a_ = static_cast<int32_t>(x);
        m.value_b_ = static_cast<int32_t>(y);
        (void)el->handleEvent(m);
    }
    void key(int code, uint32_t mods = 0) {
        shared::InputMessage m{};
        m.type_ = shared::InputEventType::KeyPress;
        m.value_a_ = code;
        m.value_b_ = 1;
        m.modifiers_ = mods;
        const auto f = XApplication::getFocusedElement();
        (void)(f ? f : el)->handleEvent(m);
        frame();
    }
    using V = std::vector<size_t>;
};
}  // namespace

using V = std::vector<size_t>;

TEST(ListView, AClickOpens) {
    Fixture f(20);
    f.click(2);
    EXPECT_EQ(f.opened, V{2});
    f.mouse(80, 20, true);
    f.mouse(80, 60, false);                              // let go on another row
    EXPECT_EQ(f.opened, V{2});
    f.mouse(80, 190, true);
    EXPECT_EQ(f.opened, V{2});                           // when it's let go, not before
    f.mouse(80, 190, false);
    EXPECT_EQ(f.opened, (V{2, 4}));
    EXPECT_EQ(f.list->pickedCount(), 0u);
}

// As Files has it: one click makes a row the current one, two open it.
TEST(ListView, ADoubleClickOpens) {
    Fixture f(20);
    f.list->setOpenByDoubleClick(true);
    f.click(2);
    EXPECT_TRUE(f.opened.empty());
    EXPECT_EQ(f.list->current(), 2u);
    EXPECT_EQ(f.list->pickedCount(), 0u);
    f.click(3);                                          // on another one: a first click there
    EXPECT_TRUE(f.opened.empty());
    f.click(3);
    EXPECT_EQ(f.opened, V{3});
    f.click(3);                                          // a third isn't a second again
    EXPECT_EQ(f.opened, V{3});
    f.list->setRows(f.list->rows());                     // another folder's rows meanwhile
    f.frame();
    f.click(3);
    EXPECT_EQ(f.opened, V{3});
    f.key(28);                                           // Enter opens at once
    EXPECT_EQ(f.opened, (V{3, 3}));
}

TEST(ListView, CtrlAndShiftPick) {
    Fixture f(20);
    f.click(1, kCtrl);
    f.click(3, kShift);
    EXPECT_EQ(f.list->pickedRows(), (V{1, 2, 3}));
    f.click(0, kShift);                                  // from the same one
    EXPECT_EQ(f.list->pickedRows(), (V{0, 1}));
    f.click(3, kCtrl);
    EXPECT_EQ(f.list->pickedRows(), (V{0, 1, 3}));
    f.click(1);                                          // while some are, a click picks
    EXPECT_EQ(f.list->pickedRows(), (V{0, 3}));
    EXPECT_TRUE(f.opened.empty());
    f.key(1);                                            // Esc
    EXPECT_EQ(f.list->pickedCount(), 0u);
    f.click(1);
    EXPECT_EQ(f.opened, V{1});
}

TEST(ListView, TheMenu) {
    Fixture f(20);
    f.mouse(80, 60, true, kRight);
    f.mouse(380, 100, true);                             // the "⋯"
    f.mouse(380, 100, false);
    EXPECT_EQ(f.menus, (V{1, 2}));
    EXPECT_TRUE(f.opened.empty());
}

TEST(ListView, ARowWithoutAMenu) {
    Fixture f(3);
    auto rows = f.list->rows();
    rows[1].menu = false;
    f.list->setRows(std::move(rows));
    f.frame();
    const auto lines = f.el->getRenderNode()->children().front()->visibleLines();
    EXPECT_EQ(std::count_if(lines.begin(), lines.end(), [](const auto& l) { return l.text == ICON_MORE; }), 2);
    f.mouse(80, 60, true, kRight);
    EXPECT_TRUE(f.menus.empty());
    f.mouse(380, 60, true);                              // where the others have the "⋯": the row itself
    f.mouse(380, 60, false);
    EXPECT_EQ(f.opened, V{1});
    f.mouse(380, 100, true);
    EXPECT_EQ(f.menus, V{2});
}

TEST(ListView, ADragIsNotAClick) {
    Fixture f(20);
    f.mouse(80, 60, true);
    f.move(83, 62);
    EXPECT_TRUE(f.dragged.empty());
    f.move(120, 62);
    f.mouse(120, 62, false);
    EXPECT_EQ(f.dragged, V{1});
    EXPECT_TRUE(f.opened.empty());
}

TEST(ListView, Keys) {
    Fixture f(50);
    f.key(108);                                          // Down, though it wasn't clicked
    EXPECT_EQ(f.list->current(), 0u);
    f.key(108);
    f.key(28);
    EXPECT_EQ(f.opened, V{1});
    f.key(108, kShift);
    f.key(108, kShift);
    EXPECT_EQ(f.list->pickedRows(), (V{1, 2, 3}));
    f.key(103, kShift);
    EXPECT_EQ(f.list->pickedRows(), (V{1, 2}));
    f.key(107);                                          // End: in view
    EXPECT_EQ(f.list->current(), 49u);
    EXPECT_FLOAT_EQ(f.view().getScrollY(), 50 * 40.0f - 200.0f);
    f.click(48);
    EXPECT_EQ(f.list->pickedRows(), (V{1, 2, 48}));
    f.key(102);
    EXPECT_FLOAT_EQ(f.view().getScrollY(), 0.0f);
    f.key(109);
    EXPECT_EQ(f.list->current(), 4u);
    f.key(30, kCtrl);
    EXPECT_EQ(f.list->pickedCount(), 50u);
    f.key(57);
    EXPECT_EQ(f.list->pickedCount(), 49u);
}

TEST(ListView, Columns) {
    Fixture f(2);
    f.list->setRows({{"a long name that has to make room for what is beside it.txt", ListRow::Icon::File, {}, false, {"1.2 MB", "2026-12-16 14:05"}},
                     {"b", ListRow::Icon::Folder, "~/x", false, {"", "2025-01-02 03:04"}}});
    f.frame();
    const size_t whole = f.el->getRenderNode()->children()[0]->visibleLines()[0].text.size();
    f.list->setColumns({{80.0f, true}, {130.0f, false}});
    f.frame();
    const auto lines = f.el->getRenderNode()->children()[0]->visibleLines();
    auto x = [&](const std::string& s) {
        for (const auto& l : lines) if (l.text == s) return l.at.x_;
        ADD_FAILURE() << s << " isn't shown";
        return 0.0f;
    };
    EXPECT_LT(lines[0].text.size(), whole);                         // the name made room
    EXPECT_LT(x("1.2 MB"), 400.0f - 44.0f - 130.0f);                // before the date
    EXPECT_FLOAT_EQ(400.0f - 44.0f - 130.0f + 8.0f, x("2026-12-16 14:05"));
    EXPECT_FLOAT_EQ(x("2026-12-16 14:05"), x("2025-01-02 03:04"));
    EXPECT_LT(x("~/x"), x("1.2 MB"));
}

TEST(ListView, PlainOnesJustOpen) {
    Fixture f(5);
    f.list->setPlain(true);
    f.list->setCurrent(1);
    f.click(3);
    f.click(2, kCtrl);
    EXPECT_EQ((std::vector<size_t>{3, 2}), f.opened);
    EXPECT_EQ(0u, f.list->pickedCount());
    EXPECT_EQ(1u, f.list->current());                               // the app's to say
    XApplication::requestFocus(nullptr);
    f.key(108);
    EXPECT_EQ(1u, f.list->current());                               // not its keys
    f.click(3);
    f.key(108);
    EXPECT_EQ(2u, f.list->current());
    EXPECT_EQ(3u, f.list->rowAt(80.0f, 130.0f));                    // where a drop would go
    EXPECT_EQ(ListViewWidget::kNone, f.list->rowAt(80.0f, 5000.0f));
}

TEST(ListView, NoKeysBehindADialog) {
    Fixture f(5);
    f.click(1, kCtrl);
    const auto id = OverlayManager::instance().show({.content = std::make_shared<Spacer>(1, 1), .modal = true});
    f.key(28);
    f.key(30, kCtrl);
    OverlayManager::instance().dismiss(id);
    EXPECT_TRUE(f.opened.empty());
    EXPECT_EQ(f.list->pickedCount(), 1u);
}

TEST(ListView, OtherRowsWhileTheButtonIsDown) {
    Fixture f(20);
    f.mouse(80, 60, true);
    f.list->setRows({{"another", ListRow::Icon::Folder, {}, false}, {"and", ListRow::Icon::Folder, {}, false}});
    f.frame();
    f.mouse(80, 60, false);
    EXPECT_TRUE(f.opened.empty());                       // not what was pressed
}

TEST(ListView, ShowsARow) {
    Fixture f(100);
    f.list->show(60);
    f.frame();
    f.frame();
    const float y = f.view().getScrollY();
    EXPECT_LE(y, 60 * 40.0f);
    EXPECT_GE(y + 200.0f, 61 * 40.0f);
}

TEST(ListView, TenThousandRows) {
    Fixture f(10000);
    f.key(107);
    EXPECT_FLOAT_EQ(f.view().getScrollY(), 10000 * 40.0f - 200.0f);   // the last one can be reached
    { xrender::DisplayList dl; f.el->getRenderNode()->paint(dl, {}); }   // (the fonts are read)
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) {
        f.frame();
        xrender::DisplayList dl;
        f.el->getRenderNode()->paint(dl, {});
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 100;
    std::printf("one frame of 10,000 rows: %.3f ms\n", ms);
    EXPECT_LT(ms, 4.0);
}

TEST(ListView, LongNamesKeepTheirEnding) {
    Fixture f(1);
    std::string name;
    for (int i = 0; i < 80; ++i) name += "긴";
    f.list->setRows({{name + ".tar.gz", ListRow::Icon::File, "~/somewhere", false}});
    f.frame();
    const auto lines = f.el->getRenderNode()->children()[0]->visibleLines();
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_TRUE(lines[0].text.ends_with(".tar.gz")) << lines[0].text;
    EXPECT_NE(lines[0].text.find("…"), std::string::npos);
    EXPECT_LT(lines[0].at.x_ + xrender::FontManager::measureText(lines[0].text, 15.0f), lines[1].at.x_);
}

// In a list of places a name comes first: what's beside it is whole, or not there.
TEST(ListView, APlacesNameComesFirst) {
    Fixture f(1);
    const auto shows = [&](const std::string& name, const std::string& type) {
        f.list->setRows({{name, ListRow::Icon::Drive, type, false}});
        f.frame();
        std::vector<std::string> out;
        for (const auto& l : f.el->getRenderNode()->children()[0]->visibleLines()) out.push_back(l.text);
        out.pop_back();                                      // (the "⋯")
        return out;
    };
    using S = std::vector<std::string>;
    f.list->setPlain(true);
    EXPECT_EQ(shows("HOLIDAY", "FAT32"), (S{"HOLIDAY", "FAT32"}));
    const auto long_one = shows("Pictures of the summer and of all the winters before it", "FAT32");
    ASSERT_EQ(long_one.size(), 1u);                          // as much of the name as fits, and no type
    EXPECT_TRUE(long_one[0].starts_with("Pictures of the")) << long_one[0];
}
