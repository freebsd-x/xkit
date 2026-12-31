// Unit tests for overlay placement geometry + the overlay-stack model.

#include "xkit/application.h"
#include "xkit/overlay.h"
#include "xkit/overlay_layout.h"
#include "xkit/render_node.h"
#include "xkit/widget.h"
#include "xkit/dialog.h"
#include "xkit/menu.h"
#include "xrender/display_list.h"
#include "shared/protocol.h"
#include <gtest/gtest.h>
#include <cstring>
#include <memory>

namespace fbx::xkit {                                 // widget_internal.h
bool isShownIn(const RenderNode& root, std::shared_ptr<RenderNode> node) noexcept;
bool menuKey(const fbx::shared::InputMessage& in, const RenderNode& root) noexcept;
}
using namespace fbx::xkit;
using overlay::Rect;
using overlay::Point;
using overlay::Side;

// ── placePopup ────────────────────────────────────────────────────────────────

TEST(OverlayLayout, BelowWithRoom) {
    // anchor at (10,10) 100x20 in a 500x500 viewport; popup 100x80.
    auto p = overlay::placePopup(Rect{10, 10, 100, 20}, 100, 80, 500, 500, Side::Below);
    EXPECT_EQ(p.side, Side::Below);
    EXPECT_FLOAT_EQ(p.x, 10.0f);            // left-aligned to anchor
    EXPECT_FLOAT_EQ(p.y, 10 + 20 + 4.0f);   // below anchor + gap
}

TEST(OverlayLayout, BelowFlipsAboveWhenNoRoom) {
    // anchor near the bottom: no room below, room above → flip.
    auto p = overlay::placePopup(Rect{10, 460, 100, 20}, 100, 80, 500, 500, Side::Below);
    EXPECT_EQ(p.side, Side::Above);
    EXPECT_FLOAT_EQ(p.y, 460 - 4.0f - 80);  // above anchor - gap - height
}

TEST(OverlayLayout, AbovePreferredWithRoom) {
    auto p = overlay::placePopup(Rect{10, 200, 100, 20}, 100, 80, 500, 500, Side::Above);
    EXPECT_EQ(p.side, Side::Above);
    EXPECT_FLOAT_EQ(p.y, 200 - 4.0f - 80);
}

TEST(OverlayLayout, HorizontalClampToViewport) {
    // anchor near right edge → popup would spill; x clamps to vw - popup_w.
    auto p = overlay::placePopup(Rect{460, 10, 30, 20}, 100, 40, 500, 500, Side::Below);
    EXPECT_FLOAT_EQ(p.x, 500 - 100);        // clamped
}

TEST(OverlayLayout, RightFlipsLeftWhenNoRoom) {
    auto p = overlay::placePopup(Rect{460, 10, 30, 20}, 100, 40, 500, 500, Side::Right);
    EXPECT_EQ(p.side, Side::Left);
    EXPECT_FLOAT_EQ(p.x, 460 - 4.0f - 100);
}

TEST(OverlayLayout, PopupLargerThanViewportPinsToOrigin) {
    auto p = overlay::placePopup(Rect{10, 10, 50, 20}, 600, 600, 500, 500, Side::Below);
    EXPECT_FLOAT_EQ(p.x, 0.0f);
    EXPECT_FLOAT_EQ(p.y, 0.0f);
}

TEST(OverlayLayout, Contains) {
    Rect r{10, 10, 100, 50};
    EXPECT_TRUE(overlay::contains(r, Point{50, 30}));
    EXPECT_FALSE(overlay::contains(r, Point{5, 30}));     // left of
    EXPECT_FALSE(overlay::contains(r, Point{110, 30}));   // right edge exclusive
}

// ── OverlayManager ────────────────────────────────────────────────────────────

static OverlaySpec boxed(Rect bounds, bool modal = false) {
    OverlaySpec s;
    s.bounds = bounds;
    s.modal  = modal;
    return s;
}

TEST(OverlayManager, ShowAssignsIncreasingIdsAndDismiss) {
    OverlayManager m;
    uint64_t a = m.show(boxed({0, 0, 10, 10}));
    uint64_t b = m.show(boxed({0, 0, 10, 10}));
    EXPECT_NE(a, b);
    EXPECT_EQ(m.count(), 2u);
    m.dismiss(a);
    EXPECT_EQ(m.count(), 1u);
    EXPECT_EQ(m.overlays().front().id, b);
}

TEST(OverlayManager, DismissFiresCallback) {
    OverlayManager m;
    bool fired = false;
    OverlaySpec s = boxed({0, 0, 10, 10});
    s.on_dismiss = [&] { fired = true; };
    uint64_t id = m.show(std::move(s));
    m.dismiss(id);
    EXPECT_TRUE(fired);
    EXPECT_TRUE(m.empty());
}

TEST(OverlayManager, DismissAll) {
    OverlayManager m;
    m.show(boxed({0, 0, 10, 10}));
    m.show(boxed({0, 0, 10, 10}));
    m.dismissAll();
    EXPECT_TRUE(m.empty());
}

TEST(OverlayManager, AQuestionStaysUntilItsAnswered) {
    OverlayManager m;
    int closed = 0;
    m.show(boxed({0, 0, 10, 10}));
    OverlaySpec q = boxed({100, 100, 50, 50});
    q.stays = true;
    q.on_dismiss = [&] { ++closed; };
    const uint64_t id = m.show(std::move(q));
    m.show(boxed({0, 0, 10, 10}));
    m.dismissPassing();
    ASSERT_EQ(m.count(), 1u);
    EXPECT_EQ(m.overlays()[0].id, id);
    EXPECT_EQ(closed, 0);
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{5, 5}), ClickAction::SwallowModal);
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{120, 120}), ClickAction::PassToOverlay);
    m.dismiss(id);
    EXPECT_EQ(closed, 1);
}

TEST(OverlayManager, TopmostAtReturnsLastOverlapping) {
    OverlayManager m;
    m.show(boxed({0, 0, 100, 100}));      // index 0
    m.show(boxed({50, 50, 100, 100}));    // index 1 (on top)
    // point in the overlap → topmost (index 1)
    EXPECT_EQ(OverlayManager::topmostAt(m.overlays(), Point{60, 60}), 1);
    // point only in the bottom one
    EXPECT_EQ(OverlayManager::topmostAt(m.overlays(), Point{10, 10}), 0);
    // point in neither
    EXPECT_EQ(OverlayManager::topmostAt(m.overlays(), Point{300, 300}), -1);
}

TEST(OverlayManager, ClassifyClick) {
    OverlayManager m;
    // empty stack
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{5, 5}),
              ClickAction::PassToContent);
    // non-modal overlay
    m.show(boxed({100, 100, 50, 50}, /*modal=*/false));
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{120, 120}),
              ClickAction::PassToOverlay);   // inside
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{5, 5}),
              ClickAction::DismissTop);       // outside non-modal
    // modal on top
    m.show(boxed({200, 200, 50, 50}, /*modal=*/true));
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{5, 5}),
              ClickAction::SwallowModal);     // outside modal → blocked
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{210, 210}),
              ClickAction::PassToOverlay);     // inside modal
}

TEST(OverlayManager, NonInteractiveOverlayIsPointerTransparent) {
    OverlayManager m;
    OverlaySpec tip = boxed({100, 100, 80, 30});
    tip.interactive = false;                    // a tooltip
    m.show(std::move(tip));
    // A click on the tooltip is not a hit, and with no interactive overlays the
    // click passes through to content — the tooltip is never click-dismissed.
    EXPECT_EQ(OverlayManager::topmostAt(m.overlays(), Point{120, 110}), -1);
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{120, 110}),
              ClickAction::PassToContent);
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{5, 5}),
              ClickAction::PassToContent);
}

TEST(OverlayManager, TooltipOverPopupStillTargetsPopup) {
    OverlayManager m;
    m.show(boxed({0, 0, 100, 100}));            // interactive popup (index 0)
    OverlaySpec tip = boxed({0, 0, 100, 100});  // tooltip on top, same area
    tip.interactive = false;
    m.show(std::move(tip));                      // index 1
    // The click resolves to the interactive popup beneath the tooltip.
    EXPECT_EQ(OverlayManager::topmostAt(m.overlays(), Point{50, 50}), 0);
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{50, 50}),
              ClickAction::PassToOverlay);
    // Outside the popup → dismiss the popup (not the tooltip).
    EXPECT_EQ(OverlayManager::classifyClick(m.overlays(), Point{500, 500}),
              ClickAction::DismissTop);
    EXPECT_EQ(OverlayManager::topmostInteractive(m.overlays()), 0);
}

// ── Tooltip show decision (pure) ──────────────────────────────────────────────

TEST(Tooltip, ShouldShowTiming) {
    // hovering long enough, not shown, not suppressed → show
    EXPECT_TRUE(fbx::xkit::TooltipWidget::shouldShow(true, false, false, 600, 500));
    // not hovered long enough
    EXPECT_FALSE(fbx::xkit::TooltipWidget::shouldShow(true, false, false, 300, 500));
    // not hovering
    EXPECT_FALSE(fbx::xkit::TooltipWidget::shouldShow(false, false, false, 999, 500));
    // already shown
    EXPECT_FALSE(fbx::xkit::TooltipWidget::shouldShow(true, true, false, 999, 500));
    // suppressed (clicked)
    EXPECT_FALSE(fbx::xkit::TooltipWidget::shouldShow(true, false, true, 999, 500));
}

// ── RenderOverlayHost integration: content fills, overlay positioned ──────────

TEST(OverlayHostLayout, ContentFillsAndOverlayPlaced) {
    auto host    = std::make_shared<RenderOverlayHost>();
    auto content = std::make_shared<RenderBox>(0.0f, 0.0f);      // fills viewport
    auto popup   = std::make_shared<RenderBox>(100.0f, 80.0f);   // fixed popup size
    host->addChild(content);
    host->addChild(popup);
    host->placement_.push_back({Rect{10, 10, 100, 20}, Side::Below});

    (void)host->layout(Constraints{0, 500, 0, 500});

    // content stretched to the full viewport at the origin
    EXPECT_FLOAT_EQ(content->getSize().width_,  500.0f);
    EXPECT_FLOAT_EQ(content->getSize().height_, 500.0f);
    EXPECT_FLOAT_EQ(content->getOffset().x_, 0.0f);
    EXPECT_FLOAT_EQ(content->getOffset().y_, 0.0f);

    // popup placed just below the anchor, left-aligned
    EXPECT_FLOAT_EQ(popup->getOffset().x_, 10.0f);
    EXPECT_FLOAT_EQ(popup->getOffset().y_, 10.0f + 20.0f + 4.0f);

    // resolved bounds recorded for hit-testing
    ASSERT_EQ(host->resolved_.size(), 1u);
    EXPECT_FLOAT_EQ(host->resolved_[0].w, 100.0f);
    EXPECT_FLOAT_EQ(host->resolved_[0].h, 80.0f);
    EXPECT_FLOAT_EQ(host->resolved_[0].y, 34.0f);
}

TEST(OverlayHostLayout, CenteredOverlayCentersInViewport) {
    auto host    = std::make_shared<RenderOverlayHost>();
    auto content = std::make_shared<RenderBox>(0.0f, 0.0f);
    auto card    = std::make_shared<RenderBox>(200.0f, 100.0f);
    host->addChild(content);
    host->addChild(card);
    host->placement_.push_back({Rect{0, 0, 0, 0}, Side::Below,
                                /*centered=*/true, /*bottom=*/false, /*modal=*/true});

    (void)host->layout(Constraints{0, 500, 0, 400});
    EXPECT_FLOAT_EQ(card->getOffset().x_, (500.0f - 200.0f) / 2.0f);  // 150
    EXPECT_FLOAT_EQ(card->getOffset().y_, (400.0f - 100.0f) / 2.0f);  // 150
}

TEST(OverlayHostLayout, OverlayFlipsAboveNearBottomEdge) {
    auto host    = std::make_shared<RenderOverlayHost>();
    auto content = std::make_shared<RenderBox>(0.0f, 0.0f);
    auto popup   = std::make_shared<RenderBox>(100.0f, 80.0f);
    host->addChild(content);
    host->addChild(popup);
    host->placement_.push_back({Rect{10, 460, 100, 20}, Side::Below});  // near bottom

    (void)host->layout(Constraints{0, 500, 0, 500});
    // no room below → flipped above the anchor
    EXPECT_FLOAT_EQ(popup->getOffset().y_, 460.0f - 4.0f - 80.0f);
}

// ── Overlay rendering (draw-command level) ────────────────────────────────────

namespace {
std::vector<fbx::shared::RectData> ovRects(const fbx::xrender::DisplayList& dl) {
    std::vector<fbx::shared::RectData> out;
    auto cmds = dl.getCommands();
    auto buf  = dl.getDataBuffer();
    for (const auto& c : cmds) {
        if (c.type_ != fbx::shared::CommandType::DrawRect) continue;
        if (c.data_offset_ + sizeof(fbx::shared::RectData) > buf.size()) continue;
        fbx::shared::RectData r{};
        std::memcpy(&r, buf.data() + c.data_offset_, sizeof(r));
        out.push_back(r);
    }
    return out;
}
// Paint a standalone content widget (overlay card) into dl.
void paintContent(const std::shared_ptr<fbx::xkit::Widget>& w,
                  fbx::xrender::DisplayList& dl) {
    auto el = w->createElement();
    el->mount(nullptr);
    (void)el->getRenderNode()->layout(fbx::xkit::Constraints{0, 500, 0, 500});
    el->getRenderNode()->paint(dl, {0.0f, 0.0f});
}
bool nearf(float a, float b, float e = 0.6f) { return std::abs(a - b) < e; }
}  // namespace

TEST(OverlayHostFocus, AClosedCardsFieldLosesTheKeyboard) {
    OverlayManager::instance().dismissAll();
    auto behind = std::make_shared<TextInputWidget>("behind"), field = std::make_shared<TextInputWidget>("name");
    auto host = std::make_shared<OverlayHostWidget>(behind)->createElement();
    host->mount(nullptr);
    auto show = [&] {
        OverlaySpec spec;
        spec.content = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{field});
        const auto id = OverlayManager::instance().show(std::move(spec));
        host->syncState();
        return id;
    };
    auto inside = [&](size_t child) {                         // the field in the host's nth child
        auto n = host->getRenderNode()->children()[child];
        while (!std::dynamic_pointer_cast<TextInputWidget>(n->getOwnerElement() ? n->getOwnerElement()->sourceWidget() : nullptr)) n = n->children().at(0);
        return n->getOwnerElement();
    };
    auto id = show();
    XApplication::requestFocus(inside(1));
    OverlayManager::instance().dismiss(id);
    host->syncState();
    EXPECT_EQ(nullptr, XApplication::getFocusedElement());
    id = show();                                              // one that's elsewhere keeps it
    const auto there = inside(0);
    XApplication::requestFocus(there);
    OverlayManager::instance().dismiss(id);
    host->syncState();
    EXPECT_EQ(there, XApplication::getFocusedElement());
    XApplication::requestFocus(nullptr);
    host->unmount();
}

TEST(OverlayRender, ModalHostPaintsFullViewportScrim) {
    auto host    = std::make_shared<RenderOverlayHost>();
    auto content = std::make_shared<RenderBox>(0.0f, 0.0f);
    auto card    = std::make_shared<RenderBox>(120.0f, 80.0f);
    host->addChild(content);
    host->addChild(card);
    host->placement_.push_back({Rect{0,0,0,0}, Side::Below,
                                /*centered=*/true, /*bottom=*/false, /*modal=*/true});
    (void)host->layout(Constraints{0, 500, 0, 400});

    fbx::xrender::DisplayList dl;
    host->paint(dl, {0.0f, 0.0f});
    // A near-opaque-ish dark scrim covering the whole viewport must be emitted.
    bool scrim = false;
    for (const auto& r : ovRects(dl))
        if (nearf(r.width_, 500) && nearf(r.height_, 400) &&
            nearf(r.r_, 0) && nearf(r.g_, 0) && nearf(r.b_, 0) &&
            r.a_ > 0.2f && r.a_ < 0.9f) { scrim = true; break; }
    EXPECT_TRUE(scrim) << "no modal scrim rect painted";
}

TEST(OverlayRender, NonModalHostPaintsNoScrim) {
    auto host    = std::make_shared<RenderOverlayHost>();
    auto content = std::make_shared<RenderBox>(0.0f, 0.0f);
    auto pop     = std::make_shared<RenderBox>(120.0f, 80.0f);
    host->addChild(content);
    host->addChild(pop);
    host->placement_.push_back({Rect{10,10,50,20}, Side::Below,
                                /*centered=*/false, /*bottom=*/false, /*modal=*/false});
    (void)host->layout(Constraints{0, 500, 0, 400});

    fbx::xrender::DisplayList dl;
    host->paint(dl, {0.0f, 0.0f});
    for (const auto& r : ovRects(dl))
        EXPECT_FALSE(nearf(r.width_, 500) && nearf(r.height_, 400) && r.a_ > 0.2f && r.a_ < 0.9f)
            << "unexpected full-viewport scrim for a non-modal overlay";
}

TEST(OverlayRender, DialogCardPaintsRoundedSurface) {
    OverlayManager::instance().dismissAll();
    Dialog::alert("Title", "Message body");
    auto card = OverlayManager::instance().overlays().back().content;
    ASSERT_TRUE(card);
    fbx::xrender::DisplayList dl;
    paintContent(card, dl);
    // The dialog card sets borderRadius(12) → a rounded rect is emitted.
    bool rounded = false;
    for (const auto& r : ovRects(dl))
        if (nearf(r.border_radius_, 12) && r.width_ > 0 && r.height_ > 0) { rounded = true; break; }
    EXPECT_TRUE(rounded) << "dialog card's rounded surface not painted";
    OverlayManager::instance().dismissAll();
}

// ── The keyboard while something is asked ─────────────────────────────────────

namespace {
struct Window {
    std::shared_ptr<TextInputWidget> field = std::make_shared<TextInputWidget>();
    std::shared_ptr<SliderWidget> slider = std::make_shared<SliderWidget>(40.0f, 0.0f, 100.0f);
    std::shared_ptr<Element> el;
    Window() {
        OverlayManager::instance().dismissAll();
        field->setAutofocus(true);
        el = std::make_shared<OverlayHostWidget>(std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{field, slider}))->createElement();
        el->mount(nullptr);
        frame();
    }
    ~Window() { OverlayManager::instance().dismissAll(); XApplication::requestFocus(nullptr); }
    void frame() { el->syncState(); (void)el->getRenderNode()->layout({600, 600, 400, 400}); }
    void type(char c) {
        fbx::shared::InputMessage m{};
        m.type_ = fbx::shared::InputEventType::KeyPress;
        m.value_a_ = 30; m.value_b_ = 1; m.char_value_ = static_cast<uint32_t>(c);
        const auto f = XApplication::getFocusedElement();
        (void)(f ? f : el)->handleEvent(m);
    }
};
}  // namespace

TEST(AskedOverTheWindow, TheKeyboardIsItsAndGoesBack) {
    Window w;
    const auto before = XApplication::getFocusedElement();
    ASSERT_TRUE(before);
    w.type('a');
    const auto id = Dialog::confirm("Delete it?", "It's gone then.", "Delete", [] {});
    w.frame();
    EXPECT_FALSE(XApplication::getFocusedElement());
    w.type('b');
    EXPECT_EQ("a", w.field->text()) << "typed behind the question";
    OverlayManager::instance().dismiss(id);
    w.frame();
    EXPECT_EQ(before, XApplication::getFocusedElement());
    w.type('c');
    EXPECT_EQ("ac", w.field->text());
}

TEST(AskedOverTheWindow, OneAfterAnotherAndAFieldInIt) {
    Window w;
    const auto before = XApplication::getFocusedElement();
    const auto first = Dialog::alert("One", "");
    w.frame();
    OverlayManager::instance().dismiss(first);             // its answer asks something else
    auto name = std::make_shared<TextInputWidget>();
    name->setAutofocus(true);
    OverlaySpec s;
    s.content = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{name});
    s.modal = s.centered = true;
    const auto second = OverlayManager::instance().show(std::move(s));
    w.frame();
    w.type('x');
    EXPECT_EQ("x", name->text());
    EXPECT_EQ("", w.field->text());
    const auto third = Dialog::alert("Over it", "");
    w.frame();
    w.type('y');
    EXPECT_EQ("x", name->text());
    OverlayManager::instance().dismiss(third);
    w.frame();
    w.type('z');
    EXPECT_EQ("xz", name->text()) << "back to the one under it";
    OverlayManager::instance().dismiss(second);
    w.frame();
    EXPECT_EQ(before, XApplication::getFocusedElement());
}

// What Enter may press (application.cc): a panel's button, not once the panel is hidden or gone.
TEST(ShownIn, NotHiddenNorTakenOut) {
    auto button = std::make_shared<ButtonWidget>("Lock", [] {});
    auto panel = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{button});
    auto all = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{panel});
    auto el = all->createElement();
    el->mount(nullptr);
    const auto root = el->getRenderNode(), in = root->children().at(0), node = in->children().at(0);
    EXPECT_TRUE(isShownIn(*root, node));
    in->setVisibility(false);
    EXPECT_FALSE(isShownIn(*root, node));
    in->setVisibility(true);
    EXPECT_FALSE(isShownIn(*node, root));
    EXPECT_FALSE(isShownIn(*root, nullptr));
    in->clearChildren();
    EXPECT_FALSE(isShownIn(*root, node));
}

TEST(AskedOverTheWindow, AMenuLeavesItWhereItIs) {
    Window w;
    const auto before = XApplication::getFocusedElement();
    Menu::showAt(10, 10, {{"Open", [] {}}});
    w.frame();
    EXPECT_EQ(before, XApplication::getFocusedElement());
}

TEST(Slider, Keys) {
    Window w;
    float told = -1;
    w.slider->setOnChanged([&](float v) { told = v; });
    const auto on = w.el->getRenderNode()->children().front()->children().at(1)->getOwnerElement();
    ASSERT_TRUE(on);
    XApplication::requestFocus(on);
    auto key = [&](int code, uint32_t mods = 0) {
        fbx::shared::InputMessage m{};
        m.type_ = fbx::shared::InputEventType::KeyPress;
        m.value_a_ = code; m.value_b_ = 1; m.modifiers_ = mods;
        return on->handleEvent(m);
    };
    EXPECT_TRUE(on->takesEnter());
    EXPECT_FALSE(key(28));
    EXPECT_FLOAT_EQ(40, w.slider->value()) << "Enter moved it";
    EXPECT_TRUE(key(106));
    EXPECT_FLOAT_EQ(45, told);
    EXPECT_TRUE(key(108));
    EXPECT_FLOAT_EQ(40, told);
    EXPECT_TRUE(key(107));
    EXPECT_FLOAT_EQ(100, told);
    told = -1;
    EXPECT_TRUE(key(103));
    EXPECT_FLOAT_EQ(-1, told) << "told of nothing new";
    EXPECT_TRUE(key(102));
    EXPECT_FLOAT_EQ(0, w.slider->value());
    EXPECT_FALSE(key(106, 2));
    w.slider->setDisabled(true);
    EXPECT_FALSE(key(106));
    EXPECT_FLOAT_EQ(0, w.slider->value());
}

// ── A menu by the keyboard ────────────────────────────────────────────────────

struct MenuKeys : ::testing::Test {
    Window w;
    bool key(int code, uint32_t mods = 0) {
        fbx::shared::InputMessage m{};
        m.type_ = fbx::shared::InputEventType::KeyPress;
        m.value_a_ = code; m.value_b_ = 1; m.modifiers_ = mods;
        return menuKey(m, *w.el->getRenderNode());
    }
    static constexpr int kEsc = 1, kTab = 15, kEnter = 28, kUp = 103, kDown = 108, kHome = 102, kEnd = 107;
};

TEST_F(MenuKeys, TheArrowsGoThroughItAndEnterChooses) {
    EXPECT_FALSE(key(kDown)) << "no menu: not its keys";
    std::string did;
    auto open = [&] {
        did.clear();
        Menu::showAt(10, 10, {{"Cut", [&] { did += "cut"; }}, {.label = "Copy", .on_tap = [&] { did += "copy"; }, .disabled = true},
                              MenuItem::sep(), {"Paste", [&] { did += "paste"; }}});
        w.frame();
    };
    const auto before = XApplication::getFocusedElement();
    open();
    EXPECT_TRUE(key(kEnter));
    EXPECT_EQ("", did) << "nothing's chosen yet";
    EXPECT_EQ(1u, OverlayManager::instance().count());
    EXPECT_TRUE(key(kDown));
    EXPECT_TRUE(key(kDown));                                       // (over the one that can't be)
    EXPECT_TRUE(key(kEnter));
    EXPECT_EQ("paste", did);
    EXPECT_TRUE(OverlayManager::instance().empty());
    w.frame();
    EXPECT_FALSE(key(kEnter));
    open();
    EXPECT_TRUE(key(kUp));                                         // from below
    EXPECT_TRUE(key(kTab));                                        // round
    EXPECT_TRUE(key(kEnter));
    EXPECT_EQ("cut", did);
    open();
    EXPECT_TRUE(key(kEnd));
    EXPECT_TRUE(key(kTab, 1));
    EXPECT_TRUE(key(57));
    EXPECT_EQ("cut", did);
    open();
    EXPECT_FALSE(key(kDown, 2)) << "Ctrl: a shortcut";
    EXPECT_FALSE(key(30)) << "a letter";
    EXPECT_TRUE(key(kEsc));
    EXPECT_TRUE(OverlayManager::instance().empty());
    EXPECT_EQ("", did);
    EXPECT_EQ(before, XApplication::getFocusedElement());
}

TEST_F(MenuKeys, OtherThingsOverTheWindowKeepTheirs) {
    (void)Dialog::alert("One", "");
    w.frame();
    EXPECT_FALSE(key(kDown));
    EXPECT_FALSE(key(kEsc));
}

TEST_F(MenuKeys, AListGoesOnFromWhatsChosen) {
    int told = -1;
    auto list = std::make_shared<DropdownWidget>(std::vector<std::string>{"One", "Two", "Three"}, 1, [&](int i) { told = i; });
    auto el = std::make_shared<OverlayHostWidget>(std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{list}))->createElement();
    el->mount(nullptr);
    w.el = el;
    w.frame();
    fbx::shared::InputMessage press{};
    press.type_ = fbx::shared::InputEventType::MouseButton;
    press.char_value_ = 1;
    (void)el->getRenderNode()->children().front()->children().front()->getOwnerElement()->handleEvent(press);
    ASSERT_EQ(1u, OverlayManager::instance().count());
    w.frame();
    EXPECT_TRUE(key(kDown));
    EXPECT_TRUE(key(kEnter));
    EXPECT_EQ(2, told);
    EXPECT_EQ(2, list->selected());
    EXPECT_TRUE(OverlayManager::instance().empty());
}

// ── Keys on what has the ring: each control's contract (docs/GUIDE.md, "Keys on controls") ──

namespace {
struct Controls {
    int checks = 0, switches = 0, presses = 0, cancelled = 0;
    std::shared_ptr<CheckboxWidget> check = std::make_shared<CheckboxWidget>(false, [this](bool) { ++checks; });
    std::shared_ptr<SwitchWidget> flip = std::make_shared<SwitchWidget>(false, [this](bool) { ++switches; });
    std::shared_ptr<ButtonWidget> button = std::make_shared<ButtonWidget>("Go", [this] { ++presses; });
    std::shared_ptr<StepperWidget> number = std::make_shared<StepperWidget>(5.0f, 0.0f, 100.0f);
    std::shared_ptr<StepperWidget> fixed = std::make_shared<StepperWidget>(5.0f, 0.0f, 100.0f);
    std::shared_ptr<RadioGroupController> group = RadioGroupController::create();
    std::shared_ptr<RadioButtonWidget> one = std::make_shared<RadioButtonWidget>(group, 0), two = std::make_shared<RadioButtonWidget>(group, 1),
                                       off = std::make_shared<RadioButtonWidget>(group, 2);
    std::shared_ptr<ExpanderWidget> section = std::make_shared<ExpanderWidget>(std::make_shared<TextWidget>("More", 13.0f), std::make_shared<TextWidget>("inside", 13.0f));
    std::shared_ptr<Element> el;
    Controls() {
        OverlayManager::instance().dismissAll();
        XApplication::requestFocus(nullptr);
        fixed->setDisabled(true);
        off->setDisabled(true);
        for (const auto& r : {one, two, off}) r->setFixedSize(20, 20);
        el = std::make_shared<OverlayHostWidget>(std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{check, flip, button, number, fixed, one, two, off, section}))->createElement();
        el->mount(nullptr);
        frame();
    }
    ~Controls() { OverlayManager::instance().dismissAll(); XApplication::requestFocus(nullptr); }
    void frame() { el->syncState(); (void)el->getRenderNode()->layout({600, 600, 600, 600}); }
    void key(int code, int how = 1, uint32_t mods = 0) {      // how: 1 pressed, 2 held, 0 let go
        fbx::shared::InputMessage m{};
        m.type_ = fbx::shared::InputEventType::KeyPress;
        m.value_a_ = code; m.value_b_ = how; m.modifiers_ = mods;
        XApplication::keyForTests(m, el);
        frame();
    }
    // Tab until the keyboard is on `w` (or, `last`, on the last stop inside it); whether it got there.
    bool tabTo(const std::shared_ptr<Widget>& w, bool last = false) {
        const auto inside = [&] {
            const auto f = XApplication::getFocusedElement();
            for (auto n = f ? f->getRenderNode() : nullptr; n; n = n->parent())
                if (const auto o = n->getOwnerElement(); o && o->sourceWidget() == w) return true;
            return false;
        };
        for (int i = 0; i < 40; ++i) {
            key(15);
            if (!inside()) continue;
            if (!last) return true;
            const auto here = XApplication::getFocusedElement();
            key(15);
            if (!inside()) { key(15, 1, 1); return XApplication::getFocusedElement() == here; }
            key(15, 1, 1);
        }
        return false;
    }
    void click(const std::shared_ptr<Element>& on, float along = 0.5f) {
        const auto n = on->getRenderNode();
        fbx::shared::InputMessage m{};
        m.type_ = fbx::shared::InputEventType::MouseButton;
        m.value_a_ = static_cast<int32_t>(n->getAbsoluteOffset().x_ + n->getSize().width_ * along);
        m.value_b_ = static_cast<int32_t>(n->getAbsoluteOffset().y_ + n->getSize().height_ / 2);
        m.modifiers_ = 272u << 16;
        m.char_value_ = 1;
        (void)el->handleEvent(m);
        m.char_value_ = 0;
        (void)el->handleEvent(m);
        frame();
    }
    std::shared_ptr<Element> elementOf(const std::shared_ptr<Widget>& w) const {
        std::shared_ptr<Element> found;
        const std::function<void(const std::shared_ptr<RenderNode>&)> look = [&](const std::shared_ptr<RenderNode>& n) {
            if (const auto o = n->getOwnerElement(); o && o->sourceWidget() == w) found = o;
            for (const auto& c : n->children()) if (!found) look(c);
        };
        look(el->getRenderNode());
        return found;
    }
};
constexpr int kEsc = 1, kEnter = 28, kSpace = 57;
}  // namespace

TEST(KeysOnControls, AHeldKeyFlipsASwitchOnceAndPressesAButtonOnce) {
    Controls c;
    ASSERT_TRUE(c.tabTo(c.check));
    c.key(kSpace);
    for (int i = 0; i < 5; ++i) c.key(kSpace, 2);
    c.key(kSpace, 0);
    EXPECT_EQ(1, c.checks);
    c.key(kSpace);
    EXPECT_EQ(2, c.checks) << "pressed again, it's flipped again";
    ASSERT_TRUE(c.tabTo(c.flip));
    c.key(kEnter);
    for (int i = 0; i < 5; ++i) c.key(kEnter, 2);
    EXPECT_EQ(1, c.switches);
    ASSERT_TRUE(c.tabTo(c.button));
    c.key(kEnter);
    for (int i = 0; i < 5; ++i) c.key(kEnter, 2);
    EXPECT_EQ(1, c.presses);
}

TEST(KeysOnControls, OnlyPlainEnterAndSpacePress) {
    Controls c;
    ASSERT_TRUE(c.tabTo(c.button));
    for (const uint32_t mods : {1u, 2u, 4u, 8u}) {
        c.key(kEnter, 1, mods);
        c.key(kSpace, 1, mods);
    }
    EXPECT_EQ(0, c.presses);
    c.key(kSpace);
    EXPECT_EQ(1, c.presses);
}

TEST(KeysOnControls, ANumbersPlusGoesOnWhileHeldAndADisabledOneStays) {
    Controls c;
    ASSERT_TRUE(c.tabTo(c.number, true));           // its +
    c.key(kEnter);
    c.key(kEnter, 2);
    c.key(kEnter, 2);
    EXPECT_FLOAT_EQ(8.0f, c.number->value());
    const auto fixed = c.elementOf(c.fixed);
    ASSERT_TRUE(fixed);
    c.click(fixed, 0.95f);
    c.click(fixed, 0.05f);
    EXPECT_FLOAT_EQ(5.0f, c.fixed->value());
}

TEST(KeysOnControls, ARadioButtonIsReachedAndChosenWithTheKeyboard) {
    Controls c;
    ASSERT_TRUE(c.tabTo(c.two)) << "Tab never came to it";
    c.key(kSpace);
    EXPECT_EQ(1, c.group->selectedIndex());
    EXPECT_FALSE(c.tabTo(c.off)) << "a disabled one took the keyboard";
    const auto off = c.elementOf(c.off);
    ASSERT_TRUE(off);
    c.click(off);
    EXPECT_EQ(1, c.group->selectedIndex()) << "a disabled one was chosen";
}

TEST(KeysOnControls, ASectionOpensAndShutsWithTheKeyboard) {
    Controls c;
    ASSERT_TRUE(c.tabTo(c.section));
    const auto header = XApplication::getFocusedElement();
    c.key(kEnter);
    EXPECT_TRUE(c.section->expanded());
    EXPECT_EQ(header, XApplication::getFocusedElement()) << "opened, the keyboard isn't on its header any more";
    EXPECT_TRUE(header && isShownIn(*c.el->getRenderNode(), header->getRenderNode())) << "the header that had the keyboard is gone";
    c.key(kSpace);
    EXPECT_FALSE(c.section->expanded());
}

TEST(KeysOnControls, EscIsAQuestionsCancelWhereItHasOne) {
    Controls c;
    int confirmed = 0;
    Dialog::confirm("Delete it?", "It's gone then.", "Delete", [&] { ++confirmed; }, [&] { ++c.cancelled; });
    c.frame();
    ASSERT_TRUE(Dialog::isOpen());
    c.key(kEsc);
    EXPECT_FALSE(Dialog::isOpen());
    EXPECT_EQ(1, c.cancelled);
    EXPECT_EQ(0, confirmed);

    Dialog::alert("Done", "It's gone.");            // no Cancel: it waits for its answer
    c.frame();
    c.key(kEsc);
    EXPECT_TRUE(Dialog::isOpen());
    OverlayManager::instance().dismissAll();
    c.frame();
    Dialog::show("Close without saving?", "", {{"Keep open", nullptr, true}, {"Close anyway", [&] { ++confirmed; }, false}});
    c.frame();
    c.key(kEsc);
    EXPECT_TRUE(Dialog::isOpen());
    EXPECT_EQ(0, confirmed);
}
