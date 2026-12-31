// A Component's screen, built again from its state: what the user has done on it stays (focus,
// caret, typed text, scroll), and what's gone is gone, the keyboard with it.
#include "xkit/application.h"
#include "xkit/component.h"
#include "xkit/list_view.h"
#include "xkit/overlay.h"
#include "xkit/render_node.h"
#include "xkit/widget.h"
#include <gtest/gtest.h>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fbx::xkit::testing {

using W = std::shared_ptr<Widget>;

struct Screen : Component {
    std::function<W()> what;
    int built = 0;
    explicit Screen(std::function<W()> w) : what(std::move(w)) {}
    W build() override { ++built; return what(); }
    template <class F> void change(F f) { setState(f); }
};

struct Fixture : ::testing::Test {
    void SetUp() override { XApplication::requestFocus(nullptr); }
    void TearDown() override { XApplication::requestFocus(nullptr); XApplication::releasePointer(); }
    std::shared_ptr<Element> show(const std::shared_ptr<Screen>& s) {
        auto e = s->createElement();
        e->mount(nullptr);
        frame(e);
        return e;
    }
    static void frame(const std::shared_ptr<Element>& e) {
        e->syncState();
        (void)e->getRenderNode()->layout({0, 400, 0, 300});
    }
    static void type(const std::shared_ptr<Element>& e, const std::string& s) {
        for (const char c : s) {
            shared::InputMessage k{.type_ = shared::InputEventType::KeyPress, .value_a_ = 2, .value_b_ = 1};
            k.char_value_ = static_cast<uint32_t>(c);
            (void)e->handleEvent(k);
        }
    }
    // The element drawn at the end of `path` (which child, from the component's own box down).
    static std::shared_ptr<Element> at(const std::shared_ptr<Element>& e, const std::vector<size_t>& path) {
        auto n = e->getRenderNode();
        for (const size_t i : path) {
            if (i >= n->children().size()) return nullptr;
            n = n->children()[i];
        }
        return n->getOwnerElement();
    }
    static std::string text(const std::shared_ptr<Element>& e) {
        return std::static_pointer_cast<TextInputWidget>(e->sourceWidget())->text();
    }
};
using ComponentTest = Fixture;

W column(std::vector<W> c) { return std::make_shared<FlexColumn>(std::move(c)); }
W field(std::string given = "", std::string key = "") {
    auto f = std::make_shared<TextInputWidget>(std::move(given));
    f->setKey(std::move(key));
    return f;
}
W label(std::string s) { return std::make_shared<TextWidget>(std::move(s), 14.0f); }

TEST_F(ComponentTest, BuiltOnceForAllTheChangesBeforeAFrame) {
    int n = 0;
    auto s = std::make_shared<Screen>([&] { return column({label(std::to_string(n))}); });
    auto e = show(s);
    EXPECT_EQ(s->built, 1);
    s->change([&] { ++n; });
    s->change([&] { ++n; });
    EXPECT_EQ(s->built, 1) << "built before the frame";
    const auto was = at(e, {0, 0});
    frame(e);
    frame(e);
    EXPECT_EQ(s->built, 2);
    EXPECT_EQ(at(e, {0, 0}), was);
    EXPECT_EQ(at(e, {0, 0})->getRenderNode()->visibleText(), "2");
}

TEST_F(ComponentTest, AFieldKeepsFocusAndWhatWasTyped) {
    std::string title = "a";
    auto s = std::make_shared<Screen>([&] { return column({label(title), field()}); });
    auto e = show(s);
    const auto f = at(e, {0, 1});
    ASSERT_NE(f, nullptr);
    XApplication::requestFocus(f);
    type(f, "half");
    ASSERT_EQ(text(f), "half");
    s->change([&] { title = "b"; });
    frame(e);
    EXPECT_EQ(at(e, {0, 1}), f);
    EXPECT_EQ(XApplication::getFocusedElement(), f);
    EXPECT_EQ(text(f), "half");
    type(f, "-way");
    EXPECT_EQ(text(f), "half-way") << "the caret moved";
}

TEST_F(ComponentTest, AFieldTakesATextItWasntGivenBefore) {
    std::string value = "one";
    auto s = std::make_shared<Screen>([&] { return column({field(value)}); });
    auto e = show(s);
    const auto f = at(e, {0, 0});
    type(f, "x");
    s->change([&] { value = "two"; });
    frame(e);
    EXPECT_EQ(at(e, {0, 0}), f);
    EXPECT_EQ(text(f), "two");
    s->change([&] { value = ""; });
    frame(e);
    EXPECT_EQ(text(f), "");
}

TEST_F(ComponentTest, SomethingLeftOutMovesNothingElse) {
    bool error = false;
    auto s = std::make_shared<Screen>([&] { return column({error ? field("", "") : nullptr, field()}); });
    auto e = show(s);
    const auto f = at(e, {0, 0});
    type(f, "mine");
    s->change([&] { error = true; });
    frame(e);
    EXPECT_EQ(at(e, {0, 1}), f) << "the new field took the old one's place";
    EXPECT_EQ(text(at(e, {0, 0})), "");
    EXPECT_EQ(text(f), "mine");
    s->change([&] { error = false; });
    frame(e);
    EXPECT_EQ(at(e, {0, 0}), f);
    EXPECT_EQ(text(f), "mine");
}

TEST_F(ComponentTest, KeysFollowAListInAnotherOrder) {
    std::vector<std::string> names = {"a", "b", "c"};
    auto s = std::make_shared<Screen>([&] {
        std::vector<W> rows;
        for (const auto& n : names) rows.push_back(field("", n));
        return column(rows);
    });
    auto e = show(s);
    const auto a = at(e, {0, 0}), b = at(e, {0, 1}), c = at(e, {0, 2});
    type(b, "bee");
    XApplication::requestFocus(b);
    s->change([&] { names = {"c", "d", "b"}; });
    frame(e);
    EXPECT_EQ(at(e, {0, 0}), c);
    EXPECT_EQ(at(e, {0, 2}), b);
    EXPECT_NE(at(e, {0, 1}), a);
    EXPECT_EQ(text(b), "bee");
    EXPECT_EQ(XApplication::getFocusedElement(), b);
}

TEST_F(ComponentTest, FocusAndPointerDontStayWithWhatsGone) {
    bool there = true;
    auto s = std::make_shared<Screen>([&] { return column({label("x"), there ? column({field()}) : nullptr}); });
    auto e = show(s);
    const auto f = at(e, {0, 1, 0});
    XApplication::requestFocus(f);
    XApplication::capturePointer(f);
    s->change([&] { there = false; });
    frame(e);
    EXPECT_EQ(XApplication::getFocusedElement(), nullptr);
    EXPECT_EQ(XApplication::getPointerCapture(), nullptr);
}

TEST_F(ComponentTest, AListStaysWhereItWasScrolled) {
    int n = 60;
    auto s = std::make_shared<Screen>([&] {
        std::vector<W> rows;
        for (int i = 0; i < n; ++i) rows.push_back(label("row " + std::to_string(i)));
        return std::make_shared<ScrollViewWidget>(column(rows));
    });
    auto e = show(s);
    const auto view = std::dynamic_pointer_cast<RenderScrollView>(at(e, {0})->getRenderNode());
    ASSERT_NE(view, nullptr);
    view->setScrollY(120);
    frame(e);
    s->change([&] { ++n; });
    frame(e);
    EXPECT_EQ(at(e, {0})->getRenderNode(), view);
    EXPECT_FLOAT_EQ(view->getScrollY(), 120);
}

TEST_F(ComponentTest, AColourOrASizeCanBeTakenOffAgain) {
    bool on = true;
    auto s = std::make_shared<Screen>([&] {
        auto c = std::make_shared<ContainerWidget>(field());
        if (on) { c->setBackgroundColor(Color{1, 0, 0, 1}); c->setFixedSize(200, 90); }
        return c;
    });
    auto e = show(s);
    const auto box = at(e, {0});
    const auto f = at(e, {0, 0});
    EXPECT_TRUE(box->getRenderNode()->paintsBackground());
    s->change([&] { on = false; });
    frame(e);
    EXPECT_EQ(at(e, {0}), box);
    EXPECT_EQ(at(e, {0, 0}), f);
    EXPECT_FALSE(box->getRenderNode()->paintsBackground());
    EXPECT_NE(box->getRenderNode()->getSize().height_, 90);
}

TEST_F(ComponentTest, AButtonDoesWhatTheNewOneWould) {
    int n = 0, pressed = -1;
    auto s = std::make_shared<Screen>([&] { return std::make_shared<ButtonWidget>("go", [&, now = n] { pressed = now; }); });
    auto e = show(s);
    const auto b = at(e, {0});
    s->change([&] { n = 7; });
    frame(e);
    EXPECT_EQ(at(e, {0}), b);
    shared::InputMessage press{.type_ = shared::InputEventType::MouseButton, .value_a_ = 5, .value_b_ = 5, .char_value_ = 1};
    (void)b->handleEvent(press);
    EXPECT_EQ(pressed, 7);
}

TEST_F(ComponentTest, ARowsPartsGoOn) {
    bool sub = false, value = false;
    auto s = std::make_shared<Screen>([&] {
        auto t = std::make_shared<ListTileWidget>();
        t->setTitle(label("Wi-Fi")).setTrailing(std::make_shared<SwitchWidget>(value));
        if (sub) t->setSubtitle(field());
        return t;
    });
    auto e = show(s);
    const auto title = at(e, {0, 0}), sw = at(e, {0, 1});
    s->change([&] { sub = value = true; });
    frame(e);
    EXPECT_EQ(at(e, {0, 0}), title);
    EXPECT_EQ(at(e, {0, 2}), sw);
    EXPECT_TRUE(std::static_pointer_cast<SwitchWidget>(sw->sourceWidget())->value());
    EXPECT_EQ(sw->sourceWidget()->accessibilityLabel(), "Wi-Fi");
}

TEST_F(ComponentTest, AWidgetTheAppKeepsIsLeftAlone) {
    const auto mine = std::make_shared<TextInputWidget>("kept");
    int n = 0;
    auto s = std::make_shared<Screen>([&] { return column({label(std::to_string(n)), mine}); });
    auto e = show(s);
    const auto f = at(e, {0, 1});
    s->change([&] { ++n; });
    frame(e);
    EXPECT_EQ(at(e, {0, 1}), f);
    EXPECT_EQ(f->sourceWidget(), mine);
}

struct Inner : Component {
    std::string given;
    int own = 0;
    bool takes;
    Inner(std::string g, bool t) : given(std::move(g)), takes(t) {}
    W build() override { return label(given + std::to_string(own)); }
    bool takeInputs(Component& next) override {
        if (!takes) return false;
        given = static_cast<Inner&>(next).given;
        return true;
    }
    void add() { setState([this] { ++own; }); }
};

TEST_F(ComponentTest, AComponentInAnotherKeepsItsStateIfItTakesTheNewInputs) {
    for (const bool takes : {true, false}) {
        std::string given = "a";
        std::shared_ptr<Inner> last;
        auto s = std::make_shared<Screen>([&] { last = std::make_shared<Inner>(given, takes); return column({last}); });
        auto e = show(s);
        const auto first = last;
        first->add();
        frame(e);
        EXPECT_EQ(at(e, {0, 0, 0})->getRenderNode()->visibleText(), "a1");
        s->change([&] { given = "b"; });
        frame(e);
        EXPECT_EQ(at(e, {0, 0, 0})->getRenderNode()->visibleText(), takes ? "b1" : "b0");
        if (takes) {
            first->add();
            frame(e);
            EXPECT_EQ(at(e, {0, 0, 0})->getRenderNode()->visibleText(), "b2");
        }
    }
}

TEST_F(ComponentTest, ALargeTextKeepsCaretAndUndo) {
    std::string title = "a", given;
    auto s = std::make_shared<Screen>([&] { return column({label(title), std::make_shared<MultilineTextInputWidget>(given)}); });
    auto e = show(s);
    const auto f = at(e, {0, 1});
    const auto box = [&] { return std::static_pointer_cast<MultilineTextInputWidget>(f->sourceWidget()); };
    XApplication::requestFocus(f);
    box()->replaceRange(0, 0, "one two");
    box()->select(3, 3);
    ASSERT_EQ(box()->text(), "one two");
    s->change([&] { title = "b"; });
    frame(e);
    EXPECT_EQ(at(e, {0, 1}), f);
    EXPECT_EQ(XApplication::getFocusedElement(), f);
    EXPECT_EQ(box()->text(), "one two");
    EXPECT_EQ(box()->caret().cursor, 3u);
    shared::InputMessage undo{.type_ = shared::InputEventType::KeyPress, .value_a_ = 44, .value_b_ = 1, .modifiers_ = 2};   // Ctrl+Z
    (void)f->handleEvent(undo);
    EXPECT_EQ(box()->text(), "") << "what could be undone is gone";
    s->change([&] { given = "new"; });
    frame(e);
    EXPECT_EQ(box()->text(), "new");
}

TEST_F(ComponentTest, AnOpenMenuPicksForTheWidgetThereIsNow) {
    OverlayManager::instance().dismissAll();
    std::vector<std::string> options = {"Red", "Green"};
    int n = 0, given = 0, heard = -1, by = -1;
    auto s = std::make_shared<Screen>([&] {
        return column({std::make_shared<DropdownWidget>(options, given, [&, now = n](int i) { heard = i; by = now; })});
    });
    auto e = show(s);
    const auto d = at(e, {0, 0});
    const auto selected = [&] { return std::static_pointer_cast<DropdownWidget>(d->sourceWidget())->selected(); };
    shared::InputMessage press{.type_ = shared::InputEventType::MouseButton, .value_a_ = 5, .value_b_ = 5, .char_value_ = 1};
    (void)d->handleEvent(press);
    ASSERT_EQ(OverlayManager::instance().count(), 1u);
    s->change([&] { n = 5; });
    frame(e);
    ASSERT_EQ(at(e, {0, 0}), d);
    ASSERT_EQ(OverlayManager::instance().count(), 1u) << "the menu closed";
    const auto list = std::dynamic_pointer_cast<FlexColumn>(OverlayManager::instance().overlays().back().content);
    std::static_pointer_cast<ButtonWidget>(list->childAt(1))->click();
    EXPECT_EQ(heard, 1);
    EXPECT_EQ(by, 5) << "the callback of a widget that's gone";
    EXPECT_EQ(selected(), 1);
    EXPECT_TRUE(OverlayManager::instance().empty());
    s->change([&] { given = 1; });
    frame(e);
    EXPECT_EQ(selected(), 1);
    s->change([&] { given = 0; });
    frame(e);
    EXPECT_EQ(selected(), 0);
    (void)d->handleEvent(press);
    s->change([&] { options = {"Blue"}; });
    frame(e);
    EXPECT_TRUE(OverlayManager::instance().empty()) << "a menu of options there aren't";
    EXPECT_EQ(selected(), 0);
}

TEST_F(ComponentTest, ATableStaysSortedAndScrolled) {
    std::vector<std::vector<std::string>> rows = {{"b", "2"}, {"a", "1"}};
    auto s = std::make_shared<Screen>([&] {
        return column({std::make_shared<TableWidget>(std::vector<TableColumn>{{"Name", 300}, {"Size", 300}}, rows, [](int) {})});
    });
    auto e = show(s);
    const auto t = at(e, {0, 0});
    const auto table = [&] { return std::static_pointer_cast<TableWidget>(t->sourceWidget()); };
    table()->toggleSort(0);
    table()->setSelectedRow(1);
    const auto view = std::static_pointer_cast<RenderHScroll>(t->getRenderNode());
    frame(e);
    view->setScrollX(50);
    frame(e);
    s->change([&] { rows.push_back({"c", "3"}); });
    frame(e);
    EXPECT_EQ(at(e, {0, 0}), t);
    EXPECT_EQ(table()->rows().size(), 3u);
    EXPECT_EQ(table()->sortCol(), 0);
    EXPECT_EQ(table()->selectedRow(), 1);
    EXPECT_FLOAT_EQ(view->getScrollX(), 50);
    s->change([&] { rows.resize(1); });
    frame(e);
    EXPECT_EQ(view->children()[0]->children().size(), 3u) << "the header, its line and one row";
}

TEST_F(ComponentTest, AListsPicksFollowTheirRows) {
    std::vector<std::string> names = {"a", "b", "c"};
    int told = 0;
    auto s = std::make_shared<Screen>([&] {
        auto l = std::make_shared<ListViewWidget>();
        std::vector<ListRow> rows;
        for (const auto& n : names) rows.push_back({.text = n});
        l->setRows(std::move(rows));
        l->setOnPicked([&] { ++told; });
        return column({l});
    });
    auto e = show(s);
    const auto l = at(e, {0, 0});
    const auto list = [&] { return std::static_pointer_cast<ListViewWidget>(l->sourceWidget()); };
    list()->pick(1, true);
    list()->setCurrent(2);
    told = 0;
    s->change([&] { names = {"new", "a", "c", "b"}; });
    frame(e);
    EXPECT_EQ(at(e, {0, 0}), l);
    EXPECT_EQ(list()->pickedRows(), (std::vector<size_t>{3}));
    EXPECT_EQ(list()->current(), 2u);
    EXPECT_EQ(told, 0);
    const auto was = list()->version();
    s->change([] {});
    frame(e);
    EXPECT_EQ(list()->version(), was) << "the same rows drawn from the start";
    s->change([&] { names = {"a", "c"}; });
    frame(e);
    EXPECT_EQ(list()->pickedCount(), 0u);
    EXPECT_NE(list()->version(), was);
}

TEST_F(ComponentTest, TheSamePictureIsntMadeAgain) {
    uint8_t shade = 10;
    int n = 0;
    auto s = std::make_shared<Screen>([&] {
        return column({label(std::to_string(n)), std::make_shared<ImageWidget>(std::vector<uint8_t>(16, shade), 2, 2)});
    });
    auto e = show(s);
    const auto p = at(e, {0, 1});
    s->change([&] { ++n; });
    frame(e);
    EXPECT_EQ(at(e, {0, 1}), p);
    s->change([&] { shade = 20; });
    frame(e);
    EXPECT_NE(at(e, {0, 1}), p);
}

TEST_F(ComponentTest, ASwitchShowsTheStateIfTheAppIsTold) {
    for (const bool told : {true, false}) {
        int heard = 0;
        auto s = std::make_shared<Screen>([&] {
            return column({std::make_shared<SwitchWidget>(false, told ? [&](bool) { ++heard; } : std::function<void(bool)>{})});
        });
        auto e = show(s);
        const auto sw = at(e, {0, 0});
        const auto on = [&] { return std::static_pointer_cast<SwitchWidget>(sw->sourceWidget())->value(); };
        shared::InputMessage press{.type_ = shared::InputEventType::MouseButton, .value_a_ = 5, .value_b_ = 5, .char_value_ = 1};
        (void)sw->handleEvent(press);
        ASSERT_TRUE(on());
        s->change([] {});   // (a change that was refused: the state is as it was)
        frame(e);
        ASSERT_EQ(at(e, {0, 0}), sw);
        EXPECT_EQ(on(), !told);
        EXPECT_EQ(heard, told ? 1 : 0);
    }
}

TEST_F(ComponentTest, ACheckboxKeepsItsOwnSize) {
    bool large = true;
    auto s = std::make_shared<Screen>([&] {
        auto c = std::make_shared<CheckboxWidget>(false);
        if (large) c->setFixedSize(40, 40);
        return column({c});
    });
    auto e = show(s);
    s->change([&] { large = false; });
    frame(e);
    EXPECT_FLOAT_EQ(at(e, {0, 0})->getRenderNode()->getSize().width_, 20);
}

shared::InputMessage mouse(int x, int y, bool down) {
    return {.type_ = shared::InputEventType::MouseButton, .value_a_ = x, .value_b_ = y, .char_value_ = down ? 1 : 0};
}

TEST_F(ComponentTest, SegmentsGoOnAndShowTheState) {
    int mode = 0, n = 0;
    std::shared_ptr<Screen> s;
    s = std::make_shared<Screen>([&] {
        return column({label(std::to_string(n)), std::make_shared<SegmentedControlWidget>(std::vector<std::string>{"One", "Two"}, mode, [&](int m) { s->change([&] { mode = m; }); })});
    });
    auto e = show(s);
    const auto seg = at(e, {0, 1}), two = at(e, {0, 1, 1});
    const auto o = two->getRenderNode()->getAbsoluteOffset();
    (void)seg->handleEvent(mouse(static_cast<int>(o.x_) + 5, static_cast<int>(o.y_) + 5, true));
    EXPECT_EQ(mode, 1);
    frame(e);
    EXPECT_EQ(at(e, {0, 1}), seg);
    EXPECT_EQ(std::static_pointer_cast<SegmentedControlWidget>(seg->sourceWidget())->selected(), 1);
    const auto now = at(e, {0, 1, 1});
    s->change([&] { ++n; });
    frame(e);
    EXPECT_EQ(at(e, {0, 1, 1}), now) << "the segment was made again";
}

TEST_F(ComponentTest, ASplittersDragGoesOnWhileTheScreenChanges) {
    float ratio = 0.5f;
    std::shared_ptr<Screen> s;
    s = std::make_shared<Screen>([&] {
        auto bar = std::make_shared<SplitterWidget>(SplitterWidget::Orientation::Vertical);
        bar->onDrag([&](float r) { s->change([&] { ratio = r; }); });
        return column({label(std::to_string(ratio)), bar});
    });
    auto e = show(s);
    const auto bar = at(e, {0, 1});
    (void)bar->handleEvent(mouse(10, 30, true));
    const float first = ratio;
    frame(e);
    ASSERT_EQ(at(e, {0, 1}), bar);
    ASSERT_EQ(XApplication::getPointerCapture(), bar) << "the drag ended";
    shared::InputMessage move{.type_ = shared::InputEventType::MouseMove, .value_a_ = 30, .value_b_ = 30};
    (void)bar->handleEvent(move);
    EXPECT_NE(ratio, first);
}

TEST_F(ComponentTest, AnOpenSectionStaysOpenWithWhatsInIt) {
    std::string title = "a";
    auto s = std::make_shared<Screen>([&] { return std::make_shared<ExpanderWidget>(title, field()); });
    auto e = show(s);
    const auto x = at(e, {0});
    ASSERT_EQ(at(e, {0, 1}), nullptr);
    (void)x->handleEvent(mouse(5, 5, true));
    frame(e);
    const auto f = at(e, {0, 1});
    ASSERT_NE(f, nullptr);
    type(f, "kept");
    s->change([&] { title = "b"; });
    frame(e);
    EXPECT_EQ(at(e, {0}), x);
    EXPECT_EQ(at(e, {0, 1}), f);
    EXPECT_EQ(text(f), "kept");
}

TEST_F(ComponentTest, RadioButtonsStepperAndBadgeGoOn) {
    const auto group = RadioGroupController::create();
    int n = 1;
    auto s = std::make_shared<Screen>([&] {
        return column({std::make_shared<RadioButtonWidget>(group, 0), std::make_shared<StepperWidget>(5.0f, 0.0f, 10.0f), std::make_shared<BadgeWidget>(field(), n)});
    });
    auto e = show(s);
    const auto radio = at(e, {0, 0}), stepper = at(e, {0, 1}), f = at(e, {0, 2, 0});
    group->select(0);
    std::static_pointer_cast<StepperWidget>(stepper->sourceWidget())->setValue(7);
    type(f, "in");
    s->change([&] { ++n; });
    frame(e);
    EXPECT_EQ(at(e, {0, 0}), radio);
    EXPECT_EQ(at(e, {0, 1}), stepper);
    EXPECT_EQ(at(e, {0, 1, 1})->getRenderNode()->visibleText(), "7");
    EXPECT_EQ(at(e, {0, 2, 0}), f);
    EXPECT_EQ(text(f), "in");
}

TEST_F(ComponentTest, AStepperShowsEachStep) {   // (it was drawn with its first value again each frame)
    const auto w = std::make_shared<StepperWidget>(5.0f, 0.0f, 10.0f);
    auto s = std::make_shared<Screen>([&] { return column({w}); });
    auto e = show(s);
    (void)w->stepUp();
    frame(e);
    EXPECT_EQ(at(e, {0, 0, 1})->getRenderNode()->visibleText(), "6");
}

// ── Values ──

TEST_F(ComponentTest, AValueReadHasItSaidAgain) {
    Value<int> n = 1;
    Value<std::string> unread = std::string("a");
    auto s = std::make_shared<Screen>([&] { return column({label(std::to_string(n))}); });
    auto e = show(s);
    n = 2;
    ++n;
    n += 4;
    EXPECT_EQ(s->built, 1);   // (before the next frame, once for all)
    frame(e);
    EXPECT_EQ(s->built, 2);
    EXPECT_EQ(at(e, {0, 0})->getRenderNode()->visibleText(), "7");
    n = 7;                    // the same
    unread = "b";             // nobody's
    frame(e);
    EXPECT_EQ(s->built, 2);
    --n;                      // (it's still read: each time it's built)
    frame(e);
    EXPECT_EQ(at(e, {0, 0})->getRenderNode()->visibleText(), "6");
}

TEST_F(ComponentTest, OnlyThoseWhoReadAValueAreSaidAgain) {
    Value<int> left = 0, both = 0;
    auto a = std::make_shared<Screen>([&] { return label(std::to_string(left + both)); });
    auto b = std::make_shared<Screen>([&] { return label(std::to_string(both)); });
    auto top = std::make_shared<Screen>([&] { return column({a, b}); });
    auto e = show(top);
    left = 1;
    frame(e);
    EXPECT_EQ(a->built, 2);
    EXPECT_EQ(b->built, 1);
    both = 1;
    frame(e);
    EXPECT_EQ(a->built, 3);
    EXPECT_EQ(b->built, 2);
    EXPECT_EQ(top->built, 1);   // what's in it isn't what it read
}

TEST_F(ComponentTest, AListInAValueIsChangedInPlace) {
    Value<std::vector<std::string>> names;
    auto s = std::make_shared<Screen>([&] {
        std::vector<W> rows;
        for (const auto& n : names.get()) rows.push_back(field(n, n));
        return column(rows);
    });
    auto e = show(s);
    names.change([](auto& n) { n.push_back("b"); });
    frame(e);
    const auto b = at(e, {0, 0});
    ASSERT_TRUE(b);
    names.change([](auto& n) { n.insert(n.begin(), "a"); });
    frame(e);
    EXPECT_EQ(names->size(), 2u);
    EXPECT_EQ(at(e, {0, 1}), b);   // the same field, moved down
}

// What's called later does nothing once its component is gone (a `[this]` there would be a crash).
struct Asker : Component {
    int answers = 0;
    std::string last;
    W build() override { return std::make_shared<TextWidget>(last, 13.0f); }
    std::function<void(std::string)> asks() { return whileHere([this](std::string a) { ++answers; last = std::move(a); }); }
    std::function<void(std::string)> asksFromAnywhere() { return fromAnywhere([this](std::string a) { ++answers; last = std::move(a); }); }
    std::function<void()> counts(int* gone_too) { return whileHere([this, gone_too] { ++answers; ++*gone_too; }); }
};

TEST_F(ComponentTest, ACallbackForLaterIsNothingOnceItsComponentIsGone) {
    auto asker = std::make_shared<Asker>();
    const auto answer = asker->asks();
    int called = 0;
    const auto count = asker->counts(&called);
    answer("first");
    count();
    EXPECT_EQ(2, asker->answers);
    EXPECT_EQ("first", asker->last);
    EXPECT_EQ(1, called);
    const auto copy = answer;                    // (a copy is the same callback)
    const auto far = asker->asksFromAnywhere();  // (queued for the UI's thread, which this test hasn't: only that it can be called from another)
    std::thread([far] { far("from a thread"); }).join();
    EXPECT_EQ(2, asker->answers);
    asker.reset();
    answer("late");                              // (under ASan: no use of what's freed)
    copy("later still");
    count();
    EXPECT_EQ(1, called);
}

TEST_F(ComponentTest, AValueMayOutliveItsReaders) {
    Value<int> n = 0;
    {
        auto s = std::make_shared<Screen>([&] { return label(std::to_string(n)); });
        auto e = show(s);
        e->unmount();
    }
    n = 1;
    EXPECT_EQ(n.get(), 1);
}

}  // namespace fbx::xkit::testing
