#pragma once
#include <atomic>

#include "xkit/layout.h"
#include "xkit/translator.h"
#include "xkit/theme.h"
#include "xkit/cursor.h"
#include "xkit/overlay_layout.h"
#include "xrender/display_list.h"
#include "xrender/font_manager.h"
#include "shared/protocol.h"
#include <string_view>
#include <vector>
#include <memory>
#include <optional>
#include <iostream>
#include <algorithm>
#include <functional>
#include <span>
#include <cstring>
#include <cmath>
#include <utility>

namespace fbx::xkit {

class Element;

// ── The user's accessibility preferences ─────────────────────────────────────
// Set by XApplication from the desktop's settings (com.freebsdx.Accessibility
// Preferences), live. Text: every text node, field and editor draws and lays
// out at its size times textScale(). Motion: nothing glides or springs.
namespace prefs {
inline float g_text_scale = 1.0f;
inline bool  g_reduce_motion = false;
}  // namespace prefs
[[nodiscard]] inline float textScale() noexcept { return prefs::g_text_scale; }
[[nodiscard]] inline bool reduceMotion() noexcept { return prefs::g_reduce_motion; }
// The display's scale this window is drawn at (2 = 200%), set as it starts and when it
// changes. Layout is in logical pixels; only what makes its own pixels needs to know.
namespace prefs { inline float g_display_scale = 1.0f; }
[[nodiscard]] inline float displayScale() noexcept { return prefs::g_display_scale; }
// The text size setting (0 small, 1 normal, 2 large, 3 larger) as a factor.
[[nodiscard]] inline float textScaleFor(uint32_t size) noexcept {
    constexpr float kScales[] = {0.875f, 1.0f, 1.25f, 1.5f};
    return kScales[size > 3 ? 1 : size];
}

// ── Readable text ────────────────────────────────────────────────────────────
// WCAG relative luminance / contrast ratio, and the rule unstyled text follows:
// the theme's text colour when it reads on the fill actually behind it (4.5:1),
// otherwise near-white or near-black, whichever reads better. Without it, the
// light theme's black text landed on every dark panel and button that apps
// paint themselves (and the dark window background) — unreadable.
inline float luminance(const Color& c) noexcept {
    auto ch = [](float v) { return v <= 0.03928f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * ch(c.r) + 0.7152f * ch(c.g) + 0.0722f * ch(c.b);
}
inline float contrastRatio(const Color& a, const Color& b) noexcept {
    const float l1 = luminance(a), l2 = luminance(b);
    return (std::max(l1, l2) + 0.05f) / (std::min(l1, l2) + 0.05f);
}
inline Color composite(const Color& top, const Color& under) noexcept {   // `top` over opaque `under`
    const float a = std::clamp(top.a, 0.0f, 1.0f);
    return {top.r * a + under.r * (1 - a), top.g * a + under.g * (1 - a), top.b * a + under.b * (1 - a), 1.0f};
}
// ── Light-theme adaptation of hard-coded colours ─────────────────────────────
// Many apps hard-code a dark design (dark grey / navy panels and buttons,
// white / light grey text). In the light theme xkit adapts those: a dark
// *neutral* fill becomes its light counterpart (lightness flipped, slight tint
// kept: navy → pale blue, not yellow) — one direction only, so colours already
// designed light, like the theme's own surfaces, are never flipped twice.
// Coloured fills (accent, red, green) and translucent shadows stay. An app's
// text colour is then made readable on whatever ends up behind it
// (ensureContrast, below). A subtree marked keepColors (video, image canvas,
// camera, map) is left exactly as painted.
namespace adapt {
inline bool& active() noexcept { static bool on = false; return on; }   // set per paint
inline bool neutral(float r, float g, float b) noexcept {
    return std::max({r, g, b}) - std::min({r, g, b}) <= 0.14f;
}
inline void flip(float& r, float& g, float& b) noexcept {
    const float l = (r + g + b) / 3.0f, shift = (1.04f - l) - l;
    r = std::clamp(r + shift, 0.0f, 1.0f); g = std::clamp(g + shift, 0.0f, 1.0f); b = std::clamp(b + shift, 0.0f, 1.0f);
}
inline void fill(float& r, float& g, float& b, float a) noexcept {   // a fill: dark → light
    if (active() && a >= 0.4f && neutral(r, g, b) && (r + g + b) / 3.0f < 0.5f) flip(r, g, b);
}
inline Color fill(Color c) noexcept { fill(c.r, c.g, c.b, c.a); return c; }
}  // namespace adapt

inline Color readableOn(const Color& wanted, const Color& backdrop) noexcept {
    if (contrastRatio(composite(wanted, backdrop), backdrop) >= 4.5f) return wanted;
    const Color light{0.95f, 0.95f, 0.97f, 1.0f}, dark{0.08f, 0.08f, 0.10f, 1.0f};
    return contrastRatio(light, backdrop) >= contrastRatio(dark, backdrop) ? light : dark;
}

// An app's own text colour in the light theme, made readable on what is
// actually behind it: unchanged if it already reads (4.5:1); otherwise moved
// toward black or white — whichever side the backdrop needs — keeping its
// hue, just far enough to read (white on a dark-red key stays white; a pale
// blue path label designed for a dark panel becomes a deeper blue).
inline Color ensureContrast(Color c, const Color& backdrop, float target = 4.5f) noexcept {
    const Color seen = composite(c, backdrop);
    if (contrastRatio(seen, backdrop) >= target) return c;
    const float toward = luminance(backdrop) > 0.18f ? 0.0f : 1.0f;
    for (float t = 0.1f; t <= 1.0f; t += 0.1f) {
        Color m{c.r + (toward - c.r) * t, c.g + (toward - c.g) * t, c.b + (toward - c.b) * t, c.a};
        if (contrastRatio(composite(m, backdrop), backdrop) >= target) return m;
    }
    return {toward, toward, toward, c.a};
}

enum class ImageFitMode : uint8_t {
    Stretch, // fill display area, ignore aspect ratio
    Cover,   // scale to fill, crop excess from center
    Contain, // scale to fit within area, letterbox/pillarbox
    Center,  // natural size, no scaling
};

// As long as it likes: what a scroll view offers its content. (At 100,000 a list
// ended at its 2,500th row, and a text at some 5,000 lines.) 50,000 and more is taken
// to mean this.
inline constexpr float kUnbounded = 1e7f;

// One scroll bar's look: 6 pixels wide, and 10 under the pointer or while it's held. It grows
// over what it's beside, which stays where it is.
struct GrowingBar {
    bool pointed = false, held = false;
    float wide = 0.0f;                                           // 0: thin; 1: wide
    // `ms` more of its growing, or getting thin again (a tenth of a second in all). True while there's more to come.
    bool grow(float ms) noexcept;
    [[nodiscard]] float width() const noexcept { return 6.0f + 4.0f * wide; }
};

class RenderNode : public std::enable_shared_from_this<RenderNode> {
public:
    virtual ~RenderNode() noexcept = default;

    [[nodiscard]] Size layout(const Constraints& constraints) noexcept {
        if (hasFixedSize_ && (fixedWidth_ > 0.0f) != (fixedHeight_ > 0.0f)) {
            // One axis fixed, the other 0: "size to content on that axis"
            // (setFixedSize(0, 26) = auto width, 26 px tall). Taken literally,
            // a 0-wide toolbar or button collapsed and its contents piled up.
            Constraints c = constraints;
            if (fixedWidth_ > 0.0f) {
                c.min_width_ = c.max_width_ = std::clamp(fixedWidth_, constraints.min_width_, constraints.max_width_);
            } else {
                c.min_height_ = c.max_height_ = std::clamp(fixedHeight_, constraints.min_height_, constraints.max_height_);
            }
            size_ = c.clamp(performLayout(c));
        } else if (hasFixedSize_) {
            // Both fixed (setFixedSize(0, 0) collapses a hidden panel on purpose).
            size_ = constraints.clamp({fixedWidth_, fixedHeight_});
            // Fixed size already decided; performLayout runs for its side effects
            // (laying out children), so its returned size is intentionally dropped.
            (void)performLayout(Constraints::tight(size_));
        } else {
            size_ = performLayout(constraints);
        }
        return size_;
    }

    // layout(), but while hidden the size it last had in the same space stands: the
    // desktop shell's hundred-odd closed popups were laid out every frame, nearly all
    // it spent its time on. (Shown again, it's laid out before it's drawn.)
    [[nodiscard]] Size layoutIfShown(const Constraints& constraints) noexcept {
        if (!visible_ && hidden_in_ && *hidden_in_ == constraints) return size_;
        hidden_in_.reset();
        if (!visible_) hidden_in_ = constraints;
        return layout(constraints);
    }

    [[nodiscard]] virtual Size performLayout(const Constraints& constraints) noexcept = 0;

    // The opaque colour painted so far behind the node being painted: the
    // window's clear colour (set by the engine per frame) with every ancestor
    // fill composited over it. Unstyled text reads its colour against this.
    static Color& paintBackdrop() noexcept {
        static Color backdrop{0.05f, 0.05f, 0.10f, 1.0f};
        return backdrop;
    }
    // Composites this node's fill (if any) over the backdrop while its subtree
    // paints, and restores it after.
    struct BackdropScope {
        Color saved;
        explicit BackdropScope(const RenderNode& n) noexcept : saved(paintBackdrop()) {
            Color fill;
            if (n.fillColor(fbx::xkit::ThemeManager::getInstance().getCurrentTheme(), fill))
                paintBackdrop() = composite(fill, saved);
        }
        ~BackdropScope() { paintBackdrop() = saved; }
    };

    // Leave this subtree's colours exactly as painted in the light theme
    // (media: video, an image canvas, a camera view, a map).
    void setKeepColors(bool keep) noexcept { keep_colors_ = keep; }
    [[nodiscard]] bool keepColors() const noexcept { return keep_colors_; }

    // The text this node shows on screen, if any (labels, and a field's
    // displayed — for passwords, masked — contents). For FBX_UI_DUMP.
    [[nodiscard]] virtual std::string visibleText() const { return {}; }
    // A node that draws several lines itself (the multi-line field): each
    // line it shows now, with its place from the node's top-left. For FBX_UI_DUMP.
    struct TextLine { Offset at; std::string text; };
    [[nodiscard]] virtual std::vector<TextLine> visibleLines() const { return {}; }
    struct AdaptScope {
        bool saved;
        explicit AdaptScope(const RenderNode& n) noexcept : saved(adapt::active()) {
            if (n.keep_colors_) adapt::active() = false;
        }
        ~AdaptScope() { adapt::active() = saved; }
    };

    virtual void paint(fbx::xrender::DisplayList& displayList, Offset parentOffset = {0,0}) noexcept {
        if (!visible_) return;
        Offset globalOffset = {parentOffset.x_ + offset_.x_, parentOffset.y_ + offset_.y_};
        if (fieldFill_) {
            // A field's box: the surface colour, unless what's behind it is that colour
            // already (a card, a panel, a bar), and then the window's, so it still shows.
            const auto& th = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
            const Color b = paintBackdrop();
            const bool same = std::fabs(b.r - th.surface.r) < 0.03f && std::fabs(b.g - th.surface.g) < 0.03f &&
                              std::fabs(b.b - th.surface.b) < 0.03f;
            backgroundColor_ = same ? th.background : th.surface;
        }
        AdaptScope adapting(*this);
        BackdropScope backdrop(*this);

        // Group opacity: remember where this subtree's commands begin so their
        // alpha can be scaled down together once painted (e.g. dimming a
        // disabled control, including its children).
        const size_t opacity_start = displayList.commandCount();

        if (hasBackground_ && raised_) {
            // Its edge, one pixel out, with the shadow under it (setRaised).
            const auto& tm = fbx::xkit::ThemeManager::getInstance();
            const Color e = tm.getCurrentTheme().border;
            fbx::shared::RectData edge = {
                .x_ = globalOffset.x_ - 1.0f, .y_ = globalOffset.y_ - 1.0f,
                .width_ = size_.width_ + 2.0f, .height_ = size_.height_ + 2.0f,
                .r_ = e.r, .g_ = e.g, .b_ = e.b, .a_ = e.a,
                .border_radius_ = borderRadius_ + 1.0f, .shadow_blur_ = 16.0f,
                .shadow_alpha_ = tm.isDarkMode() ? 0.45f : 0.18f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&edge), sizeof(edge)});
        }
        if (hasBackground_) {
            fbx::shared::RectData bg = {
                .x_ = globalOffset.x_, .y_ = globalOffset.y_,
                .width_ = size_.width_, .height_ = size_.height_,
                .r_ = background().r, .g_ = background().g, .b_ = background().b, .a_ = background().a,
                .border_radius_ = fillRadius(), .shadow_blur_ = 0, .shadow_alpha_ = 0
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&bg), sizeof(bg)});
        }

        paintSelf(displayList, globalOffset);
        // This node's own fills (background + paintSelf), adapted to the theme.
        if (adapt::active())
            displayList.transformRectColors(opacity_start, displayList.commandCount(), adapt::fill);
        for (const auto& child : children_) {
            child->paint(displayList, globalOffset);
        }
        if (focus_ring_) paintFocusRing(displayList, globalOffset);

        if (opacity_ < 1.0f) {
            displayList.scaleAlphaFrom(opacity_start, opacity_);
        }
    }

    virtual void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept = 0;
    // How round the background's corners are.
    [[nodiscard]] virtual float fillRadius() const noexcept { return borderRadius_; }

    // For one that draws scroll bars: is `at` (its own coordinates) where a press would be a
    // bar's; the pointer's there now (null: it's elsewhere); and its bars' next `ms` of growing,
    // true while there's more to come (see growBars below).
    [[nodiscard]] virtual bool overBar(Offset) const noexcept { return false; }
    virtual void pointAtBar(const Offset*) noexcept {}
    virtual bool growBarsBy(float) noexcept { return false; }

    [[nodiscard]] virtual std::shared_ptr<RenderNode> hitTest(Offset localPosition) noexcept {
        // A hidden node keeps the size it last had: it's under no point. (A hidden full-screen
        // overlay, the screenshot area's, was found under the taskbar, and its + was the cursor.)
        if (!visible_) return nullptr;
        if (localPosition.x_ < 0 || localPosition.x_ > size_.width_ ||
            localPosition.y_ < 0 || localPosition.y_ > size_.height_) {
            return nullptr;
        }
        for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
            auto& child = *it;
            Offset childLocal = {localPosition.x_ - child->getOffset().x_, localPosition.y_ - child->getOffset().y_};
            if (auto hit = child->hitTest(childLocal)) return hit;
        }
        return shared_from_this();
    }

    void addChild(std::shared_ptr<RenderNode> child) noexcept {
        child->parent_ = shared_from_this();
        children_.push_back(std::move(child));
    }
    void clearChildren() noexcept { children_.clear(); }
    [[nodiscard]] const std::vector<std::shared_ptr<RenderNode>>& children() const noexcept { return children_; }

    constexpr void setOffset(Offset offset) noexcept { offset_ = offset; }
    [[nodiscard]] constexpr Offset getOffset() const noexcept { return offset_; }
    [[nodiscard]] constexpr Size getSize() const noexcept { return size_; }

    [[nodiscard]] Offset getAbsoluteOffset() const noexcept {
        Offset abs = offset_;
        auto p = parent_.lock();
        while (p) {
            abs.x_ += p->offset_.x_;
            abs.y_ += p->offset_.y_;
            p = p->parent_.lock();
        }
        return abs;
    }

    // Geometry of the parent (the flex container this node sits in). Used by a
    // splitter to express the drag position as a fraction of its container.
    [[nodiscard]] Size parentSize() const noexcept {
        auto p = parent_.lock();
        return p ? p->size_ : Size{0, 0};
    }
    [[nodiscard]] Offset parentAbsoluteOffset() const noexcept {
        auto p = parent_.lock();
        return p ? p->getAbsoluteOffset() : Offset{0, 0};
    }

    [[nodiscard]] std::shared_ptr<RenderNode> parent() const noexcept { return parent_.lock(); }
    void setOwnerElement(std::weak_ptr<Element> element) noexcept { ownerElement_ = element; }
    [[nodiscard]] std::shared_ptr<Element> getOwnerElement() const noexcept { return ownerElement_.lock(); }

    // ── Cursor shape ────────────────────────────────────────────────────────────
    // A node may declare the cursor shown while the pointer hovers it (or any
    // descendant that doesn't override it). Unset nodes inherit from their parent.
    // Keyboard focus ring (set for the element Tab moved to; cleared by a click).
    void setFocusRing(bool on) noexcept { focus_ring_ = on; }
    // What it goes around: the node, or the part of it the keys are on.
    [[nodiscard]] virtual std::pair<Offset, Size> ringArea() const noexcept { return {{0.0f, 0.0f}, size_}; }
    void paintFocusRing(fbx::xrender::DisplayList& dl, Offset go) const noexcept {
        auto a = fbx::xkit::ThemeManager::getInstance().getCurrentTheme().accent;
        constexpr float t = 2.0f, gap = 2.0f;   // a 2 px ring, 2 px outside the control
        const auto [at, size] = ringArea();
        const float x = go.x_ + at.x_ - gap - t, y = go.y_ + at.y_ - gap - t;
        const float w = size.width_ + 2 * (gap + t), h = size.height_ + 2 * (gap + t);
        const float edges[4][4] = {{x, y, w, t}, {x, y + h - t, w, t}, {x, y, t, h}, {x + w - t, y, t, h}};
        for (const auto& e : edges) {
            fbx::shared::RectData r{
                .x_ = e[0], .y_ = e[1], .width_ = e[2], .height_ = e[3],
                .r_ = a.r, .g_ = a.g, .b_ = a.b, .a_ = 1.0f,
                .border_radius_ = 0.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f};
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
        }
    }
    void setCursor(CursorShape c) noexcept { cursor_ = c; }
    [[nodiscard]] CursorShape cursor() const noexcept { return cursor_; }

    // Group opacity in [0,1]; scales the alpha of everything this node and its
    // children paint. 1.0 = fully opaque (the default, no effect).
    void setOpacity(float o) noexcept { opacity_ = o < 0.0f ? 0.0f : (o > 1.0f ? 1.0f : o); }
    [[nodiscard]] float opacity() const noexcept { return opacity_; }

    // Resolve the effective cursor at a local position: hit-test to the deepest
    // node under the point, then walk up to the nearest ancestor that set a real
    // shape. Returns CursorShape::Default (arrow) if none did.
    [[nodiscard]] CursorShape resolveCursorAt(Offset localPosition) noexcept {
        auto hit = hitTest(localPosition);
        for (RenderNode* n = hit.get(); n; n = n->parent_.lock().get()) {
            if (n->cursor_ != CursorShape::Inherit) return n->cursor_;
        }
        return CursorShape::Default;
    }

    void setPadding(float p) noexcept { padding_ = p; }
    [[nodiscard]] float padding() const noexcept { return padding_; }
    void setBackgroundColor(Color c) noexcept { backgroundColor_ = c; hasBackground_ = true; bgRole_ = fbx::xkit::ThemeRole::None; fieldFill_ = false; }
    // A text field's own box, when the app gave it no colour: see paint().
    void setFieldFill() noexcept { hasBackground_ = true; bgRole_ = fbx::xkit::ThemeRole::None; fieldFill_ = true; }
    // A fill by its role: the current theme's colour each time it's read, at `alpha`.
    void setBackgroundRole(fbx::xkit::ThemeRole role, float alpha = 1.0f) noexcept {
        bgRole_ = role; bgAlpha_ = alpha; hasBackground_ = role != fbx::xkit::ThemeRole::None;
    }
    // The fill: its role's colour in the current theme, or the colour it was given.
    [[nodiscard]] Color background() const noexcept {
        if (bgRole_ == fbx::xkit::ThemeRole::None) return backgroundColor_;
        return fbx::xkit::tinted(fbx::xkit::ThemeManager::getInstance().colorOf(bgRole_), bgAlpha_);
    }
    void setFixedSize(float w, float h) noexcept { fixedWidth_ = w; fixedHeight_ = h; hasFixedSize_ = true; }
    // As if never given one.
    void clearFixedSize() noexcept { fixedWidth_ = fixedHeight_ = 0; hasFixedSize_ = false; }
    void clearBackground() noexcept { backgroundColor_ = {}; hasBackground_ = false; bgRole_ = fbx::xkit::ThemeRole::None; fieldFill_ = false; }
    // The size to use given a node's `natural` (content) size: the fixed size,
    // except that a 0 axis next to a set one means "auto" — it takes the
    // natural size (setFixedSize(0, 26) = content width, 26 tall). (0, 0)
    // stays a deliberate collapse. Nodes that size themselves in performLayout
    // must use this rather than the raw fixed size, or "auto" comes out 0 px
    // (buttons with setFixedSize(0, h) laid out 0 wide — invisible).
    [[nodiscard]] Size fixedOr(Size natural) const noexcept {
        if (!hasFixedSize_) return natural;
        if (fixedWidth_ <= 0.0f && fixedHeight_ <= 0.0f) return {0.0f, 0.0f};
        return {fixedWidth_  > 0.0f ? fixedWidth_  : natural.width_,
                fixedHeight_ > 0.0f ? fixedHeight_ : natural.height_};
    }
    void setBorderRadius(float r) noexcept { borderRadius_ = r; }
    void setRaised(bool r) noexcept { raised_ = r; }
    void setAlignment(Alignment a) noexcept { alignment_ = a; }
    void setStackAnchor(StackAnchor a) noexcept { stack_anchor_ = a; }
    [[nodiscard]] StackAnchor stackAnchor() const noexcept { return stack_anchor_; }
    // Has it stops for Tab of its own (a web page's links)? Its element's tabInto is asked.
    [[nodiscard]] virtual bool holdsStops() const noexcept { return false; }
    // Widget::setArrowKeys and setChosen; and the row the keyboard was on last.
    void setArrowKeys(bool on, bool chosen) noexcept { arrow_keys_ = on; chosen_ = chosen; }
    [[nodiscard]] bool arrowKeys() const noexcept { return arrow_keys_; }
    [[nodiscard]] bool isChosen() const noexcept { return chosen_; }
    void setLastRow(std::weak_ptr<RenderNode> row) noexcept { last_row_ = std::move(row); }
    [[nodiscard]] std::shared_ptr<RenderNode> lastRow() const noexcept { return last_row_.lock(); }
    void setMinTouchSize(float px) noexcept { min_touch_ = px; }
    [[nodiscard]] float minTouchSize() const noexcept { return min_touch_; }
    void setVisibility(bool v) noexcept { visible_ = v; }
    [[nodiscard]] bool isVisible() const noexcept { return visible_; }
    // The desktop shell: this layer gets the pointer wherever it is, over the apps too,
    // though it's as large as the screen and paints no background.
    void setTakesPointer(bool t) noexcept { takes_pointer_ = t; }
    [[nodiscard]] bool takesPointer() const noexcept { return takes_pointer_; }
    [[nodiscard]] bool paintsBackground() const noexcept { return hasBackground_ && background().a > 0.0f; }
    // The fill this node paints behind its content, if any (for the contrast audit).
    [[nodiscard]] virtual bool fillColor(const fbx::xkit::Theme&, Color& out) const noexcept {
        if (!paintsBackground()) return false;
        out = adapt::fill(background());
        return true;
    }

    // ── Flex container properties (used by RenderFlexColumn / RenderFlexRow) ──
    void setGap(float g) noexcept { gap_ = g; }
    void setMainAxisAlignment(MainAxisAlignment a) noexcept { main_axis_alignment_ = a; }
    void setCrossAxisAlignment(CrossAxisAlignment a) noexcept { cross_axis_alignment_ = a; }
    [[nodiscard]] float gap() const noexcept { return gap_; }
    [[nodiscard]] MainAxisAlignment mainAxisAlignment() const noexcept { return main_axis_alignment_; }
    [[nodiscard]] CrossAxisAlignment crossAxisAlignment() const noexcept { return cross_axis_alignment_; }

    // ── Flex child properties (set on child nodes; read by flex containers) ──
    void setFlexGrow(float g) noexcept { flex_grow_ = g; }
    void setFlexShrink(float s) noexcept { flex_shrink_ = s; }
    void setFlexBasis(float b) noexcept { flex_basis_ = b; }
    [[nodiscard]] float flexGrow()   const noexcept { return flex_grow_; }
    [[nodiscard]] float flexShrink() const noexcept { return flex_shrink_; }
    [[nodiscard]] float flexBasis()  const noexcept { return flex_basis_; }

    // ── Margin (space outside this node, consumed by the flex container) ──
    void setMargin(float top, float right, float bottom, float left) noexcept {
        margin_top_ = top; margin_right_ = right;
        margin_bottom_ = bottom; margin_left_ = left;
    }
    void setMarginAll(float m) noexcept { setMargin(m, m, m, m); }
    void setMarginSymmetric(float vertical, float horizontal) noexcept {
        setMargin(vertical, horizontal, vertical, horizontal);
    }
    [[nodiscard]] float marginTop()    const noexcept { return margin_top_; }
    [[nodiscard]] float marginRight()  const noexcept { return margin_right_; }
    [[nodiscard]] float marginBottom() const noexcept { return margin_bottom_; }
    [[nodiscard]] float marginLeft()   const noexcept { return margin_left_; }

    // ── Accessibility ─────────────────────────────────────────────────────────
    void setAccessibilityLabel(const std::string& l) noexcept { accessibility_label_ = l; }
    void setAccessibilityRole(const std::string& r)  noexcept { accessibility_role_  = r; }
    [[nodiscard]] const std::string& accessibilityLabel() const noexcept { return accessibility_label_; }
    [[nodiscard]] const std::string& accessibilityRole()  const noexcept { return accessibility_role_;  }

    // flex_grow_ > 0 → this node participates in free-space distribution.
    [[nodiscard]] virtual bool isFlexible() const noexcept { return flex_grow_ > 0.0f; }

    std::vector<std::shared_ptr<RenderNode>> children_;

protected:
    std::weak_ptr<RenderNode> parent_;
    Size size_{0, 0};
    Offset offset_{0, 0};
    std::weak_ptr<Element> ownerElement_;

    CursorShape cursor_{CursorShape::Inherit};
    bool focus_ring_ = false;
    bool arrow_keys_ = false, chosen_ = false;
    std::weak_ptr<RenderNode> last_row_;
    float opacity_{1.0f};

    float padding_{0};
    Color backgroundColor_{0,0,0,0};
    fbx::xkit::ThemeRole bgRole_{fbx::xkit::ThemeRole::None};
    float bgAlpha_{1.0f};
    bool hasBackground_{false};
    bool fieldFill_{false};      // setFieldFill
    bool keep_colors_{false};
    bool takes_pointer_{false};
    float fixedWidth_{0}, fixedHeight_{0};
    bool hasFixedSize_{false};
    float borderRadius_{0};
    bool raised_{false};
    Alignment alignment_{Alignment::Start};
    StackAnchor stack_anchor_{StackAnchor::Inherit};
    float min_touch_{0.0f};
    bool visible_{true};
    std::optional<Constraints> hidden_in_;   // laid out in this since it was hidden

    // Flex container properties
    float gap_{0.0f};
    MainAxisAlignment  main_axis_alignment_{MainAxisAlignment::Start};
    CrossAxisAlignment cross_axis_alignment_{CrossAxisAlignment::Start};

    // Flex child properties
    float flex_grow_{0.0f};
    float flex_shrink_{1.0f};
    float flex_basis_{-1.0f}; // -1 = auto

    // Accessibility
    std::string accessibility_label_;
    std::string accessibility_role_;

    // Margin (CSS box model — space outside the border, inside the flex gap)
    float margin_top_{0.0f};
    float margin_right_{0.0f};
    float margin_bottom_{0.0f};
    float margin_left_{0.0f};

    // ── Shared flexbox layout engine ──────────────────────────────────────────
    // axis == 0 → Row  (main = X, cross = Y)
    // axis == 1 → Column (main = Y, cross = X)
    static Size flexLayout(
        std::vector<std::shared_ptr<RenderNode>>& children,
        const Constraints& constraints,
        int   axis,
        float padding,
        float gap,
        MainAxisAlignment  main_align,
        CrossAxisAlignment cross_align
    ) noexcept {
        // A hidden child takes no room, nor a gap: the row or column is laid out as
        // if it weren't there (it was laid out at its size, so hiding a card left an
        // empty band where it had been). It keeps the size it had; shown, it's laid
        // out again.
        if (std::any_of(children.begin(), children.end(), [](const auto& c) { return !c->isVisible(); })) {
            std::vector<std::shared_ptr<RenderNode>> shown;
            shown.reserve(children.size());
            for (const auto& c : children) if (c->isVisible()) shown.push_back(c);
            return flexLayout(shown, constraints, axis, padding, gap, main_align, cross_align);
        }

        float max_main  = axis == 0 ? constraints.max_width_  : constraints.max_height_;
        float max_cross = axis == 0 ? constraints.max_height_ : constraints.max_width_;
        float avail_main  = max_main  - padding * 2.0f;
        float avail_cross = max_cross - padding * 2.0f;

        const int n = static_cast<int>(children.size());
        if (n == 0) {
            if (axis == 0) return constraints.clamp({padding * 2.0f, padding * 2.0f});
            else           return constraints.clamp({padding * 2.0f, padding * 2.0f});
        }

        // Accessors for main/cross axis values per-child
        auto mainOf  = [axis](const Size& s) { return axis == 0 ? s.width_  : s.height_; };
        auto crossOf = [axis](const Size& s) { return axis == 0 ? s.height_ : s.width_;  };
        auto mms  = [axis](const RenderNode* c) { return axis == 0 ? c->margin_left_   : c->margin_top_;    };
        auto mme  = [axis](const RenderNode* c) { return axis == 0 ? c->margin_right_  : c->margin_bottom_; };
        auto mcs  = [axis](const RenderNode* c) { return axis == 0 ? c->margin_top_    : c->margin_left_;   };
        auto mce  = [axis](const RenderNode* c) { return axis == 0 ? c->margin_bottom_ : c->margin_right_;  };

        if (cross_align == CrossAxisAlignment::Widest) {
            // Stretched, to what the widest of them needs. (One that would fill whatever
            // it's given, a divider, has no say.)
            float widest = 0.0f;
            for (const auto& c : children) {
                const float own = crossOf(c->layout({0.0f, kUnbounded, 0.0f, kUnbounded})) + mcs(c.get()) + mce(c.get());
                if (own < 50000.0f) widest = std::max(widest, own);
            }
            avail_cross = std::min(avail_cross, widest);
            cross_align = CrossAxisAlignment::Stretch;
        }

        // ── Pass 1: layout non-flexible children ─────────────────────────────
        float total_flex_grow = 0.0f;
        float total_static_main = 0.0f; // sum of non-flexible main sizes + all margins
        std::vector<Size> sizes(n);
        // Children that filled the unbounded main axis they were measured with
        // (a slider, divider or progress bar in a row): they want to fill, so
        // they share the free space like flex_grow 1 — instead of 100000 px
        // that pushed their siblings (a "100%" label, a button) off-screen.
        // Only when this container's own main axis is bounded.
        std::vector<char> auto_flex(n, 0);
        const bool main_bounded = avail_main < 50000.0f;

        for (int i = 0; i < n; ++i) {
            auto* c = children[i].get();
            if (c->flex_grow_ > 0.0f) {
                total_flex_grow += c->flex_grow_;
                // Reserve space for its margins and the size it starts from (pass 2 adds
                // that back); content measured in pass 2
                total_static_main += mms(c) + mme(c) + std::max(0.0f, c->flex_basis_);
            } else {
                // The cross axis is bounded by the container's own extent: a
                // child may be narrower, never wider. (It used to get 100000
                // unless the container stretched, so a row holding a flexible
                // spacer grew to 100000 px and everything right of the spacer —
                // toggles, values, buttons — was laid out off-screen.)
                float cross_max = std::max(0.0f, avail_cross - mcs(c) - mce(c));
                // Stretch fills the cross axis (a tight constraint); it used to
                // only cap it, so a "stretched" sidebar stayed 0 px tall. Only
                // when the cross axis is bounded.
                float cross_min = (cross_align == CrossAxisAlignment::Stretch && avail_cross < 50000.0f)
                                ? cross_max : 0.0f;
                Constraints cc;
                if (c->flex_basis_ >= 0.0f) {
                    float b = c->flex_basis_;
                    cc = (axis == 0)
                       ? Constraints{b, b, cross_min, cross_max}
                       : Constraints{cross_min, cross_max, b, b};
                } else {
                    cc = (axis == 0)
                       ? Constraints{0.0f, kUnbounded, cross_min, cross_max}
                       : Constraints{cross_min, cross_max, 0.0f, kUnbounded};
                }
                sizes[i] = c->layout(cc);
                if (main_bounded && c->flex_basis_ < 0.0f && mainOf(sizes[i]) >= 50000.0f) {
                    auto_flex[i] = 1;
                    total_flex_grow += 1.0f;
                    total_static_main += mms(c) + mme(c);
                } else {
                    total_static_main += mainOf(sizes[i]) + mms(c) + mme(c);
                }
            }
        }

        // ── Pass 2: distribute free space to flexible children ────────────────
        float gaps_total = gap * static_cast<float>(n - 1);
        float free_space = std::max(0.0f, avail_main - gaps_total - total_static_main);

        for (int i = 0; i < n; ++i) {
            auto* c = children[i].get();
            const float grow = auto_flex[i] ? 1.0f : c->flex_grow_;
            if (grow <= 0.0f) continue;

            float basis = c->flex_basis_ >= 0.0f ? c->flex_basis_ : 0.0f;
            float alloc = basis + (total_flex_grow > 0.0f
                ? (free_space / total_flex_grow) * grow
                : 0.0f);
            alloc = std::max(0.0f, alloc);

            float cross_max = std::max(0.0f, avail_cross - mcs(c) - mce(c));   // see pass 1
            float cross_min = (cross_align == CrossAxisAlignment::Stretch && avail_cross < 50000.0f)
                            ? cross_max : 0.0f;

            Constraints cc = (axis == 0)
                ? Constraints{alloc, alloc, cross_min, cross_max}
                : Constraints{cross_min, cross_max, alloc, alloc};
            sizes[i] = c->layout(cc);
        }

        // ── Pass 3: compute total main consumed and justify-content offsets ───
        float total_main_used = gaps_total;
        for (int i = 0; i < n; ++i) {
            auto* c = children[i].get();
            total_main_used += mainOf(sizes[i]) + mms(c) + mme(c);
        }
        float actual_free = std::max(0.0f, avail_main - total_main_used);

        float leading      = padding;
        float between_step = gap;

        switch (main_align) {
            case MainAxisAlignment::Start:
                break; // defaults above
            case MainAxisAlignment::Center:
                leading += actual_free * 0.5f;
                break;
            case MainAxisAlignment::End:
                leading += actual_free;
                break;
            case MainAxisAlignment::SpaceBetween:
                between_step += (n > 1 ? actual_free / static_cast<float>(n - 1) : 0.0f);
                break;
            case MainAxisAlignment::SpaceAround: {
                float per = n > 0 ? actual_free / static_cast<float>(n) : 0.0f;
                leading      += per * 0.5f;
                between_step += per;
                break;
            }
            case MainAxisAlignment::SpaceEvenly: {
                float per = actual_free / static_cast<float>(n + 1);
                leading      += per;
                between_step += per;
                break;
            }
        }

        // Compute max cross extent for sizing the container
        float max_cross_seen = 0.0f;
        for (int i = 0; i < n; ++i) {
            auto* c = children[i].get();
            float cs = crossOf(sizes[i]) + mcs(c) + mce(c);
            max_cross_seen = std::max(max_cross_seen, cs);
        }

        // Center/End must align children within our ACTUAL cross size, not the
        // full available cross. A flex container shrink-wraps its cross extent to
        // its content (max_cross_seen), clamped to the incoming min/max — which is
        // exactly what we return below. Aligning against avail_cross instead
        // double-offsets children whenever we end up narrower than the parent
        // offered (a Center column inside a full-width Stack, or the 100000
        // unbounded-cross sentinel), flinging them toward the far corner.
        const float min_cross = axis == 0 ? constraints.min_height_
                                          : constraints.min_width_;
        const float container_outer =
            std::max(min_cross, std::min(max_cross_seen + padding * 2.0f, max_cross));
        const float align_cross = std::max(0.0f, container_outer - padding * 2.0f);

        // ── Pass 4: assign offsets ────────────────────────────────────────────
        float cur_main = leading;
        for (int i = 0; i < n; ++i) {
            auto* c = children[i].get();
            float child_main  = mainOf(sizes[i]);
            float child_cross = crossOf(sizes[i]);

            float cross_pos;
            switch (cross_align) {
                case CrossAxisAlignment::Start:
                    cross_pos = padding + mcs(c);
                    break;
                case CrossAxisAlignment::Center:
                    cross_pos = padding + (align_cross - child_cross) * 0.5f;
                    break;
                case CrossAxisAlignment::End:
                    cross_pos = padding + align_cross - child_cross - mce(c);
                    break;
                case CrossAxisAlignment::Stretch:
                case CrossAxisAlignment::Widest:
                    cross_pos = padding + mcs(c);
                    break;
            }

            float main_pos = cur_main + mms(c);
            if (axis == 0) c->setOffset({main_pos, cross_pos});
            else           c->setOffset({cross_pos, main_pos});

            cur_main += child_main + mms(c) + mme(c) + between_step;
        }

        // Container size: main = last position − trailing between_step + end padding
        // One that spreads its children out takes all the room it spread them in: ending
        // at the last child, a centred row was narrower than its own centring, and its
        // parent then centred it again, off to the right.
        float final_main  = main_align != MainAxisAlignment::Start && actual_free > 0.0f
                          ? max_main : cur_main - between_step + padding;
        float final_cross = max_cross_seen + padding * 2.0f;

        if (axis == 0) return constraints.clamp({final_main, final_cross});
        else           return constraints.clamp({final_cross, final_main});
    }
};

class RenderBox : public RenderNode {
public:
    RenderBox(float desiredWidth, float desiredHeight) noexcept
        : desiredWidth_(desiredWidth), desiredHeight_(desiredHeight) {}
    // Buttons opt into: shrink-wrap to the child (+padding), centre the child,
    // and skip painting when the fill is fully transparent (so an unstyled
    // "transparent" toolbar button doesn't leave a shadow-pill behind).
    void setButtonLayout(bool b) noexcept { button_layout_ = b; }
    [[nodiscard]] bool isButton() const noexcept { return button_layout_; }
    // Under the pointer: the theme's hover laid over it (application.cc follows the
    // pointer). A dimmed (disabled) button doesn't light up.
    [[nodiscard]] bool hoverable() const noexcept { return button_layout_ && opacity_ >= 1.0f; }
    void setHovered(bool h) noexcept { hovered_ = h; }
    [[nodiscard]] bool hovered() const noexcept { return hovered_; }
    // A button not told how round to be is as round as paintSelf draws it. (Its background
    // was square under that, and showed at the corners.)
    [[nodiscard]] float fillRadius() const noexcept override {
        return button_layout_ && borderRadius_ <= 0.0f ? kButtonRadius : borderRadius_;
    }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (button_layout_) {
            // A plain label in a button you can see keeps off its edges, whether or not
            // the app asked for padding.
            const float side = padding_ > 0.0f || children_.empty() || children_[0]->visibleText().empty() ||
                               (hasBackground_ && background().a <= 0.001f) ? padding_ : kLabelSide;
            // Measure the child inside our padding.
            Size childSize{0.0f, 0.0f};
            if (!children_.empty()) {
                Constraints inner{
                    0.0f, std::max(0.0f, constraints.max_width_  - padding_ * 2.0f),
                    0.0f, std::max(0.0f, constraints.max_height_ - padding_ * 2.0f)};
                childSize = children_[0]->layout(inner);
            }
            // Shrink-wrap to content + padding unless an explicit size was set.
            // desiredHeight_ acts only as a minimum height (tap target); the
            // 100px default width is dropped so icon/clock buttons stay compact.
            // min_touch_ floors BOTH dimensions so a small icon button still
            // presents a comfortable tap target (child stays centred below).
            Size s = fixedOr({std::max(childSize.width_  + side * 2.0f, min_touch_),
                              std::max(std::max(childSize.height_ + padding_ * 2.0f, desiredHeight_), min_touch_)});
            s = constraints.clamp(s);
            if (!children_.empty()) {
                float ox = std::max(padding_, (s.width_  - childSize.width_)  * 0.5f);
                float oy = std::max(padding_, (s.height_ - childSize.height_) * 0.5f);
                children_[0]->setOffset({ox, oy});
            }
            return s;
        }
        // Lay out the children; an axis without a desired size wraps them. The
        // wrapper boxes (Container, GestureDetector, DragSource: RenderBox(0, 0))
        // used to stay 0x0 around their content — it still painted, but the box
        // had no area to click (Mail's folder rows) and painted no background
        // (Weather's card).
        // The padding is inside the box: the children are laid out within it and
        // placed past it, and a box that wraps them grows by it. (It used to be
        // ignored here, so a padded Container's text sat on the window's edge.)
        // Unpadded, children stay wherever they were put, as before.
        const float pad = padding_;
        Constraints inner{
            std::max(0.0f, constraints.min_width_  - pad * 2.0f), std::max(0.0f, constraints.max_width_  - pad * 2.0f),
            std::max(0.0f, constraints.min_height_ - pad * 2.0f), std::max(0.0f, constraints.max_height_ - pad * 2.0f)};
        float child_w = 0.0f, child_h = 0.0f;
        for (auto& child : children_) {
            Size cs = child->layout(pad > 0.0f ? inner : constraints);
            if (pad > 0.0f) child->setOffset({pad, pad});
            child_w = std::max(child_w, cs.width_);
            child_h = std::max(child_h, cs.height_);
        }
        // An explicit setFixedSize() (via apply_widget_props) overrides the
        // constructor's default box size — lets e.g. a wide button opt out of the
        // fixed 100x40 default instead of overflowing its content.
        Size s = fixedOr({desiredWidth_  > 0.0f ? desiredWidth_  : child_w + pad * 2.0f,
                          desiredHeight_ > 0.0f ? desiredHeight_ : child_h + pad * 2.0f});
        return constraints.clamp(s);
    }
    void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept override {
        // Only a button gets a default (theme.surface) fill. Other boxes are
        // wrappers (GestureDetector, DragSource, Container) and paint only an
        // explicit background — once wrappers sized to their content, a default
        // fill put a surface pill (white in the light theme) behind everything
        // they wrapped.
        if (!button_layout_ && !hasBackground_) return;
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        Color c = hasBackground_ ? background() : theme.surface;
        float radius = borderRadius_ > 0.0f ? borderRadius_ : kButtonRadius;
        // A transparent button paints nothing — no fill and, crucially, no shadow
        // (the shadow was the source of the empty "pill" behind toolbar icons).
        if (!(button_layout_ && c.a <= 0.001f)) {
            fbx::shared::RectData rect = {
                .x_ = globalOffset.x_, .y_ = globalOffset.y_, .width_ = size_.width_, .height_ = size_.height_,
                .r_ = c.r, .g_ = c.g, .b_ = c.b, .a_ = c.a,
                .border_radius_ = radius, .shadow_blur_ = 8.0f, .shadow_alpha_ = 0.18f   // a soft lift, not a halo
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&rect), sizeof(rect)});
        }
        // Under the pointer: the theme's hover over it, a transparent one's only fill.
        if (button_layout_ && hovered_) {
            const Color h = theme.hover;
            fbx::shared::RectData over = {
                .x_ = globalOffset.x_, .y_ = globalOffset.y_, .width_ = size_.width_, .height_ = size_.height_,
                .r_ = h.r, .g_ = h.g, .b_ = h.b, .a_ = h.a,
                .border_radius_ = radius, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&over), sizeof(over)});
        }
    }
    void setDesiredSize(float width, float height) noexcept { desiredWidth_ = width; desiredHeight_ = height; }
    [[nodiscard]] bool fillColor(const fbx::xkit::Theme& theme, Color& out) const noexcept override {
        if (hasBackground_) { out = adapt::fill(background()); return out.a > 0.0f; }
        if (!button_layout_) return false;
        out = theme.surface;
        return true;
    }
private:
    static constexpr float kLabelSide = 12.0f;
    static constexpr float kButtonRadius = radius::card;
    float desiredWidth_, desiredHeight_;
    bool  button_layout_{false};
    bool  hovered_{false};
};

class RenderFlexColumn : public RenderNode {
public:
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        return flexLayout(children_, constraints, /*axis=*/1,
                          padding_, gap_,
                          main_axis_alignment_, cross_axis_alignment_);
    }
    void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept override {
        if (hasBackground_) {
            fbx::shared::RectData rect = {
                .x_ = globalOffset.x_, .y_ = globalOffset.y_,
                .width_ = size_.width_, .height_ = size_.height_,
                .r_ = background().r, .g_ = background().g,
                .b_ = background().b, .a_ = background().a,
                .border_radius_ = borderRadius_, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect,
                {reinterpret_cast<const uint8_t*>(&rect), sizeof(rect)});
        }
    }
};

class RenderFlexRow : public RenderNode {
public:
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        return flexLayout(children_, constraints, /*axis=*/0,
                          padding_, gap_,
                          main_axis_alignment_, cross_axis_alignment_);
    }
    void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept override {
        if (hasBackground_) {
            fbx::shared::RectData rect = {
                .x_ = globalOffset.x_, .y_ = globalOffset.y_,
                .width_ = size_.width_, .height_ = size_.height_,
                .r_ = background().r, .g_ = background().g,
                .b_ = background().b, .a_ = background().a,
                .border_radius_ = borderRadius_, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect,
                {reinterpret_cast<const uint8_t*>(&rect), sizeof(rect)});
        }
    }
};

class RenderText : public RenderNode {
public:
    RenderText(std::string text, float fontSize) noexcept
        : text_(std::move(text)), fontSize_(fontSize) {}

    // ── Setters ────────────────────────────────────────────────────────────
    void setText(const std::string& text)  noexcept { text_    = text; }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    void setFontSize(float size)           noexcept { fontSize_ = size; }
    void setColor(Color c)                           { customColor_ = c; hasCustomColor_ = true; colorRole_ = fbx::xkit::ThemeRole::None; }
    void setColorRole(fbx::xkit::ThemeRole role) noexcept { colorRole_ = role; hasCustomColor_ = role != fbx::xkit::ThemeRole::None; }
    void clearColor() noexcept                       { hasCustomColor_ = false; colorRole_ = fbx::xkit::ThemeRole::None; }
    // The colour this text paints in over `backdrop`: its own, if it set one;
    // otherwise the theme's, made readable on what is behind it.
    [[nodiscard]] std::string visibleText() const override { return text(); }
    [[nodiscard]] Color effectiveColor(const fbx::xkit::Theme& theme, const Color& backdrop) const noexcept {
        if (!hasCustomColor_) return readableOn(theme.text, backdrop);
        const Color own = colorRole_ == fbx::xkit::ThemeRole::None ? customColor_ : theme.get(colorRole_);
        return adapt::active() ? ensureContrast(own, backdrop) : own;
    }
    void setFontWeight(fbx::xrender::FontWeight w)   noexcept { font_weight_ = w; }
    void setFontStyle(fbx::xrender::FontStyle   s)   noexcept { font_style_  = s; }
    void setFontFamily(std::string family)            noexcept { font_family_ = std::move(family); }

    // Broken into lines that fit the width it's given (at spaces; a word longer than a
    // line, between its letters), not one line running past its box. Off by default.
    void setWrap(bool b) noexcept { wrap_ = b; }
    [[nodiscard]] bool wraps() const noexcept { return wrap_; }
    // The lines it's drawn in: one, unless it wraps and doesn't fit.
    [[nodiscard]] const std::vector<std::string>& lines() const noexcept { return lines_; }

    // ── Layout ────────────────────────────────────────────────────────────
    // As wide as it is drawn (its widest line); its box can be narrower.
    [[nodiscard]] float drawnWidth() const noexcept {
        if (lines_.size() > 1) return widest_;
        return measure(text_);
    }
        // Hangul fills the whole em square, where Latin letters leave room above and below:
    // a line with Korean in it is a quarter taller, the text in its middle, or it touches
    // the line under it. (Latin lines stay as they were.)
    [[nodiscard]] float koreanRoom() const noexcept {
        return fbx::xrender::FontManager::hasHangul(text_) ? fontSize_ * textScale() * 0.25f : 0.0f;
    }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        const float fs = fontSize_ * textScale();
        breakLines(constraints.max_width_ - padding_ * 2.0f);
        const float textWidth = drawnWidth();
        const float lines = static_cast<float>(std::max<size_t>(1, lines_.size()));   // (none kept: the one line)
        return constraints.clamp({textWidth + padding_ * 2.0f,
                                  fs + koreanRoom() + (lines - 1.0f) * lineStep() + padding_ * 2.0f});
    }

    // ── Paint ─────────────────────────────────────────────────────────────
    void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept override {
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        Color c = effectiveColor(theme, paintBackdrop());

        fbx::shared::TextData td{};
        td.x_             = globalOffset.x_ + padding_;
                td.y_             = globalOffset.y_ + padding_ + koreanRoom() * 0.5f;
        td.font_size_     = fontSize_ * textScale();
        td.r_             = c.r;  td.g_ = c.g;  td.b_ = c.b;  td.a_ = c.a;
        td.string_length_ = static_cast<uint32_t>(text_.size());
        td.font_weight_   = static_cast<uint16_t>(font_weight_);
        td.font_style_    = static_cast<uint8_t>(font_style_);
        // Copy family name (null-terminated, truncated to 31 chars).
        if (!font_family_.empty()) {
            std::size_t n = std::min(font_family_.size(), std::size_t(31));
            std::memcpy(td.font_family_, font_family_.c_str(), n);
            td.font_family_[n] = '\0';
        }

        const float top = td.y_;
        for (size_t i = 0; i < lines_.size() || i == 0; ++i) {
            const std::string& line = lines_.size() > 1 ? lines_[i] : text_;
            td.y_ = top + static_cast<float>(i) * lineStep();
            td.string_length_ = static_cast<uint32_t>(line.size());
            std::vector<uint8_t> payload(sizeof(td) + td.string_length_);
            std::memcpy(payload.data(), &td, sizeof(td));
            std::memcpy(payload.data() + sizeof(td), line.data(), td.string_length_);
            displayList.addCommand(fbx::shared::CommandType::DrawText, payload);
            if (lines_.size() <= 1) break;
        }
    }

private:
    [[nodiscard]] float measure(std::string_view s) const noexcept {
        return fbx::xrender::FontManager::measureText(std::string(s), fontSize_ * textScale(), font_family_, font_weight_, font_style_);
    }
    // From one line's top to the next's.
    [[nodiscard]] float lineStep() const noexcept { return fontSize_ * textScale() * 1.35f + koreanRoom(); }

    // lines_ for a line `room` wide: greedy, at spaces (Korean too: it spaces its words);
    // a word that alone is wider, cut between letters. Kept while text, size and room are.
    void breakLines(float room) noexcept {
        const float fs = fontSize_ * textScale();
        if (!wrap_ || room <= fs || room >= 1.0e6f) {
            lines_.clear();
            return;
        }
        if (text_ == broken_text_ && room == broken_room_ && fs == broken_size_) return;
        broken_text_ = text_;
        broken_room_ = room;
        broken_size_ = fs;
        lines_.clear();
        widest_ = 0.0f;
        if (measure(text_) <= room) return;
        const auto put = [&](std::string line) {
            widest_ = std::max(widest_, measure(line));
            lines_.push_back(std::move(line));
        };
        std::string line;
        size_t at = 0;
        while (at < text_.size()) {
            size_t end = text_.find(' ', at);
            if (end == std::string::npos) end = text_.size();
            std::string word = text_.substr(at, end - at);
            at = end + 1;
            const std::string tried = line.empty() ? word : line + " " + word;
            if (measure(tried) <= room) {
                line = tried;
                continue;
            }
            if (!line.empty()) put(std::move(line));
            line.clear();
            // Alone too wide: as many letters as fit (whole UTF-8 sequences), and on.
            while (!word.empty() && measure(word) > room) {
                size_t cut = 0;
                for (size_t i = 1; i <= word.size(); ++i) {
                    if (i < word.size() && (static_cast<unsigned char>(word[i]) & 0xC0) == 0x80) continue;
                    if (measure(std::string_view(word).substr(0, i)) > room) break;
                    cut = i;
                }
                if (cut == 0) {   // not even one letter: it goes on a line of its own
                    cut = 1;
                    while (cut < word.size() && (static_cast<unsigned char>(word[cut]) & 0xC0) == 0x80) ++cut;
                }
                put(word.substr(0, cut));
                word.erase(0, cut);
            }
            line = std::move(word);
        }
        if (!line.empty()) put(std::move(line));
        if (lines_.size() <= 1) lines_.clear();
    }

    std::string text_;
    float       fontSize_;
    bool        wrap_{false};
    std::vector<std::string> lines_;   // (empty: the one line, text_)
    float       widest_{0.0f};
    std::string broken_text_;
    float       broken_room_{-1.0f}, broken_size_{-1.0f};
    Color       customColor_{1, 1, 1, 1};
    fbx::xkit::ThemeRole colorRole_{fbx::xkit::ThemeRole::None};
    bool        hasCustomColor_{false};
    fbx::xrender::FontWeight font_weight_{fbx::xrender::FontWeight::Regular};
    fbx::xrender::FontStyle  font_style_ {fbx::xrender::FontStyle::Normal};
    std::string              font_family_;
};

// While it lives, what's drawn stays within `area`. The engine only has "set" and
// "reset": one inside another is set to what both leave, and puts the outer one
// back (a reset there let the rest of a scrolled panel out over the taskbar).
class ClipScope {
public:
    ClipScope(fbx::xrender::DisplayList& dl, fbx::shared::ScissorData area) noexcept : dl_(dl), outer_(current()), clip_(area) {
        if (outer_) {
            const auto& o = outer_->clip_;
            const float r = std::min(area.x_ + area.width_, o.x_ + o.width_), b = std::min(area.y_ + area.height_, o.y_ + o.height_);
            clip_.x_ = std::max(area.x_, o.x_);
            clip_.y_ = std::max(area.y_, o.y_);
            clip_.width_ = std::max(0.0f, r - clip_.x_);
            clip_.height_ = std::max(0.0f, b - clip_.y_);
        }
        current() = this;
        set(clip_);
    }
    ~ClipScope() {
        current() = outer_;
        if (outer_) set(outer_->clip_);
        else dl_.addCommand(fbx::shared::CommandType::ResetScissor, {});
    }
    ClipScope(const ClipScope&) = delete;
    ClipScope& operator=(const ClipScope&) = delete;
private:
    static ClipScope*& current() noexcept { static thread_local ClipScope* c = nullptr; return c; }
    void set(const fbx::shared::ScissorData& c) noexcept {
        dl_.addCommand(fbx::shared::CommandType::SetScissor, {reinterpret_cast<const uint8_t*>(&c), sizeof(c)});
    }
    fbx::xrender::DisplayList& dl_;
    ClipScope* outer_;
    fbx::shared::ScissorData clip_;
};

class RenderScrollView : public RenderNode {
public:
    // What's inside is at least as tall as the view (an editor: all of it is the text's).
    void setFills(bool b) noexcept { fills_ = b; }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (children_.empty()) return {0, 0};
        // Honor an explicit setFixedSize: lay the content out at that width (so
        // wrap/flow children get a real bound to work within) and clamp our own
        // box to it. Without this the scroll view balloons to its content's
        // natural width, and the declared size is silently ignored.
        const bool fixed_w = hasFixedSize_ && fixedWidth_ > 0.0f;
        float child_max_w = fixed_w ? fixedWidth_ : constraints.max_width_;
        Size childSize = children_[0]->layout({fixed_w ? fixedWidth_ : constraints.min_width_,
                                               child_max_w, fills_ && constraints.max_height_ < 50000.0f ? constraints.max_height_ : 0.0f, kUnbounded});
        Size ourSize = fixedOr(constraints.clamp(childSize));
        // Clamp scroll so we never show empty space below content.
        max_scroll_ = std::max(0.0f, childSize.height_ - ourSize.height_);
        max_scroll_x_ = std::max(0.0f, childSize.width_ - ourSize.width_);
        applyScroll();
        return ourSize;
    }

    // Override paint() to bracket children with a scissor rect, then reset it.
    void paint(fbx::xrender::DisplayList& displayList, Offset parentOffset = {0,0}) noexcept override {
        if (!visible_) return;
        Offset go = {parentOffset.x_ + offset_.x_, parentOffset.y_ + offset_.y_};
        AdaptScope adapting(*this);
        BackdropScope backdrop(*this);
        const size_t own_start = displayList.commandCount();

        // Draw our own background panel (rounded if requested) before clipping
        // and painting the scrolling content. The base paint() we override would
        // normally do this via paintSelf, so a scroll view with a background
        // color would otherwise be invisible.
        if (hasBackground_) {
            fbx::shared::RectData bg = {
                .x_ = go.x_, .y_ = go.y_, .width_ = size_.width_, .height_ = size_.height_,
                .r_ = background().r, .g_ = background().g,
                .b_ = background().b, .a_ = background().a,
                .border_radius_ = borderRadius_, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect,
                {reinterpret_cast<const uint8_t*>(&bg), sizeof(bg)});
        }
        if (adapt::active())
            displayList.transformRectColors(own_start, displayList.commandCount(), adapt::fill);

        {
            ClipScope clip(displayList, {go.x_, go.y_, size_.width_, size_.height_});
            for (const auto& child : children_) child->paint(displayList, go);
        }

        // The scroll bar: where the page is, and how much of it shows.
        if (Thumb t; thumb(t)) {
            if (bar_.wide > 0.0f) {                              // (over what it's beside: nothing moves for it)
                fbx::shared::RectData track = {
                    .x_ = go.x_ + size_.width_ - kBarZone, .y_ = go.y_, .width_ = kBarZone, .height_ = size_.height_,
                    .r_ = 0.5f, .g_ = 0.5f, .b_ = 0.5f, .a_ = 0.15f * bar_.wide,
                    .border_radius_ = 0.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
                };
                displayList.addCommand(fbx::shared::CommandType::DrawRect,
                    {reinterpret_cast<const uint8_t*>(&track), sizeof(track)});
            }
            fbx::shared::RectData bar = {
                .x_ = go.x_ + t.x, .y_ = go.y_ + t.y, .width_ = t.w, .height_ = t.h,
                .r_ = 0.5f, .g_ = 0.5f, .b_ = 0.5f, .a_ = bar_.held ? 0.75f : 0.45f + 0.15f * bar_.wide,
                .border_radius_ = t.w / 2.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect,
                {reinterpret_cast<const uint8_t*>(&bar), sizeof(bar)});
        }
    }

    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}

    // The scroll bar's thumb, in the view's own coordinates (track: the
    // right edge, 2 in from top and bottom). False with nothing to scroll.
    struct Thumb { float x, y, w, h, track_top, track_len; };
    static constexpr float kBarZone = 14.0f;   // the strip at the right a press grabs
    [[nodiscard]] bool thumb(Thumb& t) const noexcept {
        if (max_scroll_ <= 0.0f || children_.empty()) return false;
        const float h = size_.height_;
        const float content = std::max(h, children_[0]->getSize().height_);
        t.track_top = 2.0f;
        t.track_len = std::max(0.0f, h - 4.0f);
        t.h = std::min(t.track_len, std::max(24.0f, t.track_len * h / content));
        t.y = t.track_top + (scroll_y_ / max_scroll_) * (t.track_len - t.h);
        t.w = bar_.width();
        t.x = size_.width_ - 2.0f - t.w;
        return true;
    }
    // Scrolled so the thumb's top is at `y` (a drag).
    void setThumbTop(float y) noexcept {
        Thumb t;
        if (!thumb(t) || t.track_len <= t.h) return;
        setScrollY((y - t.track_top) / (t.track_len - t.h) * max_scroll_);
        applyScroll();
    }
    void setBarActive(bool on) noexcept { bar_.held = on; }
    [[nodiscard]] bool overBar(Offset at) const noexcept override {
        Thumb t;
        return at.x_ >= size_.width_ - kBarZone && at.x_ <= size_.width_ && at.y_ >= 0.0f && at.y_ <= size_.height_ && thumb(t);
    }
    void pointAtBar(const Offset* at) noexcept override;
    bool growBarsBy(float ms) noexcept override { return bar_.grow(ms); }
    [[nodiscard]] bool barHeld() const noexcept { return bar_.held; }   // its thumb is being dragged

    void setScrollY(float y) noexcept { scroll_y_ = std::max(0.0f, y); }
    // Its content moved to where it's scrolled, as far as it was last laid out to go.
    void applyScroll() noexcept {
        scroll_y_ = std::min(scroll_y_, max_scroll_);
        // On whole pixel rows, but at the end: what's drawn can then be moved instead of
        // drawn again, and is the same as drawn there (see VulkanEngine::findScrolled).
        const float at = scroll_y_ >= max_scroll_ ? scroll_y_ : std::round(scroll_y_);
        scroll_x_ = std::min(scroll_x_, max_scroll_x_);
        if (!children_.empty()) children_[0]->setOffset({0.0f - std::round(scroll_x_), -at});
    }
    [[nodiscard]] bool atEnd(float direction) const noexcept { return direction < 0 ? scroll_y_ <= 0 : scroll_y_ >= max_scroll_; }
    [[nodiscard]] float getScrollY() const noexcept { return scroll_y_; }
    [[nodiscard]] float maxScroll() const noexcept { return max_scroll_; }
    // Across, where what's inside is wider than the view (a web page): only by whoever has the
    // view, which draws a bar for it and hears the wheel and the keys itself.
    void setScrollX(float x) noexcept { scroll_x_ = std::max(0.0f, x); }
    [[nodiscard]] float getScrollX() const noexcept { return scroll_x_; }
    [[nodiscard]] float maxScrollX() const noexcept { return max_scroll_x_; }
    // A finger let go of it at `velocity` (pixels a frame, a sixtieth of a second;
    // 0 stops it): glide on as a wheel's turn does. True if it was gliding. Its
    // element sets how (it owns the glide).
    using Flinger = std::function<bool(float velocity)>;
    void setFlinger(Flinger f) noexcept { flinger_ = std::move(f); }
    bool fling(float velocity) noexcept { return flinger_ ? flinger_(velocity) : false; }
private:
    float scroll_y_{0.0f};
    float max_scroll_{0.0f};
    float scroll_x_{0.0f}, max_scroll_x_{0.0f};
    bool fills_{false};
    GrowingBar bar_;
    Flinger flinger_;
};

// What has a scroll bar at `at` (the root's coordinates), the outermost: a press there is its.
[[nodiscard]] inline std::shared_ptr<RenderNode> scrollBarAt(RenderNode& root, Offset at) noexcept {
    std::shared_ptr<RenderNode> found;
    for (auto n = root.hitTest(at); n; n = n->parent()) {
        const Offset o = n->getAbsoluteOffset();
        if (n->overBar({at.x_ - o.x_, at.y_ - o.y_})) found = n;
    }
    return found;
}
// One of its bars is pointed at or held, or no longer is: they grow, or get thin, a bit a frame.
void growBars(const std::shared_ptr<RenderNode>& node) noexcept;

// Scrolls each scroll view `node` sits in just far enough that the node
// shows, `margin` clear of the edge where there's room for that: innermost
// first, so nested ones work. A node taller than the view shows its top.
// For keyboard focus, which could land on a control below the fold and
// stay out of sight. True if anything moved.
inline bool revealInScrollViews(const RenderNode& node, float margin = 16.0f) noexcept {
    bool moved = false;
    for (auto p = node.parent(); p; p = p->parent()) {
        auto* view = dynamic_cast<RenderScrollView*>(p.get());
        if (!view) continue;
        const float view_top = view->getAbsoluteOffset().y_;
        const float view_h = view->getSize().height_;
        const float top = node.getAbsoluteOffset().y_;
        const float h = node.getSize().height_;
        const float m = std::min(margin, std::max(0.0f, (view_h - h) / 2.0f));
        float delta = 0.0f;
        if (top < view_top + m)
            delta = top - (view_top + m);                       // above: up to it
        else if (top + h > view_top + view_h - m)
            delta = std::min(top + h - (view_top + view_h - m),  // below: down to its bottom,
                             top - (view_top + m));              // but never past its top
        if (delta == 0.0f) continue;
        const float before = view->getScrollY();
        view->setScrollY(before + delta);
        view->applyScroll();
        moved = moved || view->getScrollY() != before;
    }
    return moved;
}

// The innermost scroll view around `node` that has anything to scroll.
inline RenderScrollView* scrollViewAround(const RenderNode* node) noexcept {
    for (auto p = node ? node->parent() : nullptr; p; p = p->parent())
        if (auto* view = dynamic_cast<RenderScrollView*>(p.get()); view && view->maxScroll() > 0.0f) return view;
    return nullptr;
}

// The biggest (by area) visible scroll view under `root` with anything to
// scroll: the window's page, where nothing says which one.
inline RenderScrollView* mainScrollView(RenderNode& root) noexcept {
    RenderScrollView* best = nullptr;
    float best_area = 0.0f;
    std::function<void(RenderNode&)> walk = [&](RenderNode& n) {
        if (!n.isVisible()) return;
        if (auto* view = dynamic_cast<RenderScrollView*>(&n); view && view->maxScroll() > 0.0f) {
            const float area = view->getSize().width_ * view->getSize().height_;
            if (area > best_area) { best = view; best_area = area; }
        }
        for (const auto& c : n.children()) walk(*c);
    };
    walk(root);
    return best;
}

// The scroll view (with anything to scroll) a point of the window is over:
// the innermost, or none.
inline RenderScrollView* scrollViewAt(RenderNode& root, Offset point) noexcept {
    auto hit = root.hitTest(point);
    if (!hit) return nullptr;
    if (auto* view = dynamic_cast<RenderScrollView*>(hit.get()); view && view->maxScroll() > 0.0f) return view;
    return scrollViewAround(hit.get());
}

// Page Up / Page Down (a view's height, less 40 so the last lines stay in
// sight) and Home / End (top / bottom), as Linux keycodes. True if `key` is
// one of them and the view moved.
inline bool scrollByKey(RenderScrollView& view, int key) noexcept {
    constexpr int kHome = 102, kPageUp = 104, kEnd = 107, kPageDown = 109;
    const float page = std::max(40.0f, view.getSize().height_ - 40.0f);
    const float before = view.getScrollY();
    float to;
    switch (key) {
        case kPageUp:   to = before - page; break;
        case kPageDown: to = before + page; break;
        case kHome:     to = 0.0f; break;
        case kEnd:      to = view.maxScroll(); break;
        default:        return false;
    }
    view.setScrollY(to);
    view.applyScroll();
    return view.getScrollY() != before;
}

// Horizontal counterpart of RenderScrollView: lays its single child out at its
// natural (unbounded) width, clamps its own box to the available width, and
// translates the child by -scroll_x_ (scissor-clipped). Height passes through so
// an outer vertical scroll still works. Used by TableWidget for wide tables.
class RenderHScroll : public RenderNode {
public:
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (children_.empty()) return {0, 0};
        // Content that can grow (setFillFrom) fills a pane wider than it needs.
        const float fill = fill_from_ > 0.0f && constraints.max_width_ < 50000.0f
                         ? std::max(fill_from_, constraints.max_width_) : 0.0f;
        Size childSize = children_[0]->layout({fill, fill > 0.0f ? fill : kUnbounded,
                                               constraints.min_height_, constraints.max_height_});
        Size ourSize{constraints.max_width_, childSize.height_};
        ourSize = constraints.clamp(ourSize);
        float max_scroll = std::max(0.0f, childSize.width_ - ourSize.width_);
        scroll_x_ = std::min(scroll_x_, max_scroll);
        children_[0]->setOffset({-scroll_x_, 0.0f});
        return ourSize;
    }

    void paint(fbx::xrender::DisplayList& displayList, Offset parentOffset = {0,0}) noexcept override {
        if (!visible_) return;
        Offset go = {parentOffset.x_ + offset_.x_, parentOffset.y_ + offset_.y_};
        AdaptScope adapting(*this);
        BackdropScope backdrop(*this);
        ClipScope clip(displayList, {go.x_, go.y_, size_.width_, size_.height_});
        for (const auto& child : children_) child->paint(displayList, go);
    }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}

    void setScrollX(float x) noexcept { scroll_x_ = std::max(0.0f, x); }
    [[nodiscard]] float getScrollX() const noexcept { return scroll_x_; }
    // The least width its growing content needs; 0 = it doesn't grow.
    void setFillFrom(float w) noexcept { fill_from_ = w; }
private:
    float scroll_x_{0.0f};
    float fill_from_{0.0f};
};

// A new id for image content (ImageData::texture_id_): the engine caches each
// uploaded texture by it, so new pixels never reuse a stale texture — even when
// malloc hands the new buffer the old one's address. Never 0.
inline uint32_t nextImageId() noexcept {
    static std::atomic<uint32_t> next{1};
    uint32_t id = next.fetch_add(1);
    return id ? id : next.fetch_add(1);
}

// One that won't be drawn again (a video's or a canvas's last frame): its texture takes
// the next one's pixels.
void retireImageId(uint32_t id);

class RenderImage : public RenderNode {
public:
    RenderImage(std::vector<uint8_t> pixels, uint32_t pw, uint32_t ph, float width, float height,
                fbx::xkit::ImageFitMode fit = fbx::xkit::ImageFitMode::Stretch) noexcept
        : pixels_(std::move(pixels)), pixelWidth_(pw), pixelHeight_(ph),
          width_(width), height_(height), fitMode_(fit), imageId_(nextImageId()) {}

    // The same picture in other pixels (drawn again for the display's scale), `density`
    // of them to a logical one. It's shown as large as before.
    void setPixels(std::vector<uint8_t> pixels, uint32_t pw, uint32_t ph, float density) noexcept {
        pixels_ = std::move(pixels);
        pixelWidth_ = pw;
        pixelHeight_ = ph;
        density_ = density > 0.0f ? density : 1.0f;
        retireImageId(std::exchange(imageId_, nextImageId()));
    }

    ~RenderImage() override { retireImageId(imageId_); }

    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (fitMode_ == fbx::xkit::ImageFitMode::Contain && pixelWidth_ > 0 && pixelHeight_ > 0) {
            // Scale to fit within constraints, preserving aspect ratio
            float scale = std::min(constraints.max_width_ / pixelWidth_,
                                   constraints.max_height_ / pixelHeight_);
            return constraints.clamp({pixelWidth_ * scale, pixelHeight_ * scale});
        }
        if (fitMode_ == fbx::xkit::ImageFitMode::Center && pixelWidth_ > 0) {
            return constraints.clamp({static_cast<float>(pixelWidth_) / density_,
                                      static_cast<float>(pixelHeight_) / density_});
        }
        return constraints.clamp({width_, height_});
    }

    void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept override {
        float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
        if (fitMode_ == fbx::xkit::ImageFitMode::Cover &&
                pixelWidth_ > 0 && pixelHeight_ > 0 &&
                size_.width_ > 0 && size_.height_ > 0) {
            float img_asp  = static_cast<float>(pixelWidth_) / pixelHeight_;
            float disp_asp = size_.width_ / size_.height_;
            if (img_asp > disp_asp) {
                // Image wider than display — crop left/right
                float crop = disp_asp / img_asp;
                u0 = (1.0f - crop) * 0.5f;
                u1 = 1.0f - u0;
            } else {
                // Image taller than display — crop top/bottom
                float crop = img_asp / disp_asp;
                v0 = (1.0f - crop) * 0.5f;
                v1 = 1.0f - v0;
            }
        }
        // Its padding too is in the display list, which is compared byte for byte
        // with the last frame's: left as the stack had it, an unchanged image was a
        // new frame every time (the shell sent a screenful at every wakeup).
        fbx::shared::ImageData imgData;
        std::memset(&imgData, 0, sizeof(imgData));
        imgData.x_ = globalOffset.x_;
        imgData.y_ = globalOffset.y_;
        imgData.width_ = size_.width_;
        imgData.height_ = size_.height_;
        imgData.texture_id_ = imageId_;
        imgData.pixel_ptr_ = pixels_.data();
        imgData.pixel_width_ = pixelWidth_;
        imgData.pixel_height_ = pixelHeight_;
        imgData.uv_x0_ = u0;
        imgData.uv_y0_ = v0;
        imgData.uv_x1_ = u1;
        imgData.uv_y1_ = v1;
        imgData.opacity_ = 1.0f;
        displayList.addCommand(fbx::shared::CommandType::DrawImage,
            {reinterpret_cast<const uint8_t*>(&imgData), sizeof(imgData)});
    }
    const std::vector<uint8_t>& getPixels() const { return pixels_; }
    uint32_t getPixelWidth() const { return pixelWidth_; }
    uint32_t getPixelHeight() const { return pixelHeight_; }
private:
    std::vector<uint8_t>    pixels_;
    uint32_t                pixelWidth_, pixelHeight_;
    float                   width_, height_;
    float                   density_{1.0f};
    fbx::xkit::ImageFitMode fitMode_;
    uint32_t                imageId_;
};

class RenderWrapRow : public RenderNode {
public:
    void setCentred(bool b) noexcept { centred_ = b; }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        const float avail = constraints.max_width_;
        // Phase 1 — measure every child and break them into rows, tracking the
        // content width each row actually uses.
        std::vector<Size> sizes(children_.size());
        std::vector<size_t> rowStarts;   // index of first child in each row
        std::vector<float>  rowWidths;   // content width (no leading/trailing pad)
        std::vector<float>  rowHeights;
        float currentX = padding_, maxRowHeight = 0.0f;
        size_t rowStart = 0;
        for (size_t i = 0; i < children_.size(); ++i) {
            Size cs = children_[i]->layout({0, avail - (padding_ * 2), 0, constraints.max_height_});
            sizes[i] = cs;
            if (currentX + cs.width_ > avail - padding_ && currentX > padding_) {
                rowStarts.push_back(rowStart);
                rowWidths.push_back(currentX - padding_ - padding_); // strip trailing gap + leading pad
                rowHeights.push_back(maxRowHeight);
                rowStart = i;
                currentX = padding_;
                maxRowHeight = 0.0f;
            }
            currentX += cs.width_ + padding_;
            maxRowHeight = std::max(maxRowHeight, cs.height_);
        }
        rowStarts.push_back(rowStart);
        rowWidths.push_back(currentX - padding_ - padding_);
        rowHeights.push_back(maxRowHeight);

        // Phase 2 — place children, centering each row within the available width.
        float currentY = padding_;
        for (size_t r = 0; r < rowStarts.size(); ++r) {
            size_t begin = rowStarts[r];
            size_t end   = (r + 1 < rowStarts.size()) ? rowStarts[r + 1] : children_.size();
            float slack  = std::max(0.0f, (avail - padding_ * 2) - rowWidths[r]);
            float x = padding_ + (centred_ ? slack * 0.5f : 0.0f);
            for (size_t i = begin; i < end; ++i) {
                children_[i]->setOffset({x, currentY});
                x += sizes[i].width_ + padding_;
            }
            currentY += rowHeights[r] + padding_;
        }
        return constraints.clamp({avail, currentY + padding_});
    }
private:
    bool centred_{true};
public:
    void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept override {
        if (hasBackground_) {
            fbx::shared::RectData rect = {
                .x_ = globalOffset.x_, .y_ = globalOffset.y_, .width_ = size_.width_, .height_ = size_.height_,
                .r_ = background().r, .g_ = background().g, .b_ = background().b, .a_ = background().a,
                .border_radius_ = borderRadius_, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&rect), sizeof(rect)});
        }
    }
};

class RenderSpacer : public RenderNode {
public:
    // flex=true → participate in flex free-space distribution (flex_grow=1)
    RenderSpacer(float w, float h, bool flex = false) : w_(w), h_(h) {
        if (flex) flex_grow_ = 1.0f;
    }
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override { return c.clamp({w_, h_}); }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}
private:
    float w_, h_;
};

class RenderStack : public RenderNode {
public:
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        Size maxSize = {0, 0};
        // Pass LOOSE constraints to children (min 0). Tight constraints would
        // clamp a fixed-size child UP to the stack's full size (see
        // RenderNode::layout), forcing menus/panels/the launcher to fill the
        // screen instead of keeping their declared size. Flexible children (the
        // desktop) still expand to the max and fill as before.
        Constraints childC{0.0f, constraints.max_width_, 0.0f, constraints.max_height_};
        for (auto& child : children_) {
            Size s = child->layoutIfShown(childC);
            maxSize.width_ = std::max(maxSize.width_, s.width_);
            maxSize.height_ = std::max(maxSize.height_, s.height_);

            // Resolve this child's anchor: an explicit StackAnchor wins; otherwise
            // inherit the stack's alignment (Center → centred, else top-left).
            StackAnchor anchor = child->stackAnchor();
            if (anchor == StackAnchor::Inherit)
                anchor = (alignment_ == Alignment::Center) ? StackAnchor::Center
                                                           : StackAnchor::TopLeft;
            const float freeW = constraints.max_width_  - s.width_;
            const float freeH = constraints.max_height_ - s.height_;
            // Corner anchors inset by the child's margin so panels can float clear
            // of the screen edge (matching the taskbar's inset); Center ignores it.
            const float ml = child->marginLeft(),  mr = child->marginRight();
            const float mt = child->marginTop(),   mb = child->marginBottom();
            float xOff = 0, yOff = 0;
            switch (anchor) {
                case StackAnchor::Center:      xOff = freeW / 2.0f;  yOff = freeH / 2.0f;  break;
                case StackAnchor::TopRight:    xOff = freeW - mr;    yOff = mt;            break;
                case StackAnchor::TopCenter:   xOff = freeW / 2.0f;  yOff = mt;            break;
                case StackAnchor::BottomLeft:  xOff = ml;            yOff = freeH - mb;    break;
                case StackAnchor::BottomRight: xOff = freeW - mr;    yOff = freeH - mb;    break;
                case StackAnchor::TopLeft:
                case StackAnchor::Inherit:     xOff = ml;            yOff = mt;            break;
            }
            child->setOffset({xOff, yOff});
        }
        return constraints.clamp(maxSize);
    }
    void paintSelf(fbx::xrender::DisplayList& displayList, Offset globalOffset) noexcept override {
        if (hasBackground_) {
            fbx::shared::RectData rect = {
                .x_ = globalOffset.x_, .y_ = globalOffset.y_, .width_ = size_.width_, .height_ = size_.height_,
                .r_ = background().r, .g_ = background().g, .b_ = background().b, .a_ = background().a,
                .border_radius_ = borderRadius_, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            displayList.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&rect), sizeof(rect)});
        }
    }
};

// RenderAdaptive — picks ONE child by available width (responsive layout). The
// child with the largest min-width <= the constraint width is laid out, sized,
// painted, hit-tested and sent events; the rest are collapsed to 0×0 and hidden,
// so the base paint/hitTest/spatial-event machinery skips them automatically.
class RenderAdaptive : public RenderNode {
public:
    void setMinWidths(std::vector<float> mw) noexcept { min_widths_ = std::move(mw); }
    [[nodiscard]] int activeIndex() const noexcept { return active_; }

    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (children_.empty()) return {0, 0};
        active_ = pickActive(constraints.max_width_);
        Size result{0, 0};
        for (size_t i = 0; i < children_.size(); ++i) {
            if (static_cast<int>(i) == active_) {
                children_[i]->setVisibility(true);
                children_[i]->setOffset({0, 0});
                result = children_[i]->layout(constraints);
            } else {
                children_[i]->setVisibility(false);
                (void)children_[i]->layout(Constraints::tight({0, 0}));  // collapse
            }
        }
        return result;
    }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}

private:
    [[nodiscard]] int pickActive(float avail) const noexcept {
        int best = 0; float best_mw = -1.0f;
        for (size_t i = 0; i < min_widths_.size() && i < children_.size(); ++i) {
            if (min_widths_[i] <= avail && min_widths_[i] >= best_mw) {
                best_mw = min_widths_[i]; best = static_cast<int>(i);
            }
        }
        return best;
    }
    std::vector<float> min_widths_;
    int active_{0};
};

// Root overlay layer: child[0] is the app content (laid out to fill the
// viewport); children[1..] are popups/menus/dialogs placed above it at
// anchor-relative positions. The element sets one `Placement` per overlay child
// each frame; performLayout measures each overlay then positions it via
// overlay::placePopup and records the resolved bounds for hit-testing.
class RenderOverlayHost : public RenderNode {
public:
    struct Placement { overlay::Rect anchor; overlay::Side side; bool centered; bool bottom; bool modal; };
    std::vector<Placement>     placement_;   // one per overlay child (children_[1..])
    std::vector<overlay::Rect> resolved_;     // resolved bounds, read back by element

    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        Size vp{c.max_width_, c.max_height_};
        resolved_.clear();
        if (!children_.empty()) {
            (void)children_[0]->layout(Constraints::tight(vp));  // content fills viewport
            children_[0]->setOffset({0.0f, 0.0f});
        }
        for (size_t i = 1; i < children_.size(); ++i) {
            Size sz = children_[i]->layout({0.0f, vp.width_, 0.0f, vp.height_});  // loose
            Placement pl{};
            pl.side = overlay::Side::Below;
            if (i - 1 < placement_.size()) pl = placement_[i - 1];
            float x, y;
            if (pl.centered) {   // dialogs: centre in the viewport, ignore anchor
                x = overlay::clampf((vp.width_  - sz.width_)  * 0.5f, 0.0f, vp.width_  - sz.width_);
                y = overlay::clampf((vp.height_ - sz.height_) * 0.5f, 0.0f, vp.height_ - sz.height_);
            } else if (pl.bottom) {   // toasts: bottom-centre with a small margin
                constexpr float kMargin = 24.0f;
                x = overlay::clampf((vp.width_ - sz.width_) * 0.5f, 0.0f, vp.width_ - sz.width_);
                y = overlay::clampf(vp.height_ - sz.height_ - kMargin, 0.0f, vp.height_ - sz.height_);
            } else {
                auto p = overlay::placePopup(pl.anchor, sz.width_, sz.height_, vp.width_, vp.height_, pl.side);
                x = p.x; y = p.y;
            }
            children_[i]->setOffset({x, y});
            resolved_.push_back({x, y, sz.width_, sz.height_});
        }
        return c.clamp(vp);
    }

    // Paint content, then a dim scrim under any modal overlay, then the overlays.
    void paint(fbx::xrender::DisplayList& dl, Offset parentOffset = {0, 0}) noexcept override {
        if (!visible_) return;
        Offset go{parentOffset.x_ + offset_.x_, parentOffset.y_ + offset_.y_};
        if (!children_.empty()) children_[0]->paint(dl, go);   // app content

        bool modal = false;
        for (const auto& pl : placement_) modal = modal || pl.modal;
        if (modal) {
            fbx::shared::RectData scrim = {
                .x_ = go.x_, .y_ = go.y_, .width_ = size_.width_, .height_ = size_.height_,
                .r_ = 0.0f, .g_ = 0.0f, .b_ = 0.0f, .a_ = 0.45f,
                .border_radius_ = 0.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            dl.addCommand(fbx::shared::CommandType::DrawRect,
                          {reinterpret_cast<const uint8_t*>(&scrim), sizeof(scrim)});
        }
        for (size_t i = 1; i < children_.size(); ++i) children_[i]->paint(dl, go);
    }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}
};

// Transparent single-child node that carries flex child properties.
// The parent flex container reads flexGrow() / flexBasis() from this node
// and allocates the appropriate main-axis space; the inner child fills it.
class RenderFlexible : public RenderNode {
public:
    explicit RenderFlexible(float grow = 1.0f,
                            float shrink = 1.0f,
                            float basis  = -1.0f) noexcept {
        flex_grow_   = grow;
        flex_shrink_ = shrink;
        flex_basis_  = basis;
    }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (children_.empty()) return constraints.clamp({0.0f, 0.0f});
        Size s = children_[0]->layout(constraints);
        children_[0]->setOffset({0.0f, 0.0f});
        return s;
    }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}
};

class RenderCheckbox : public RenderNode {
public:
    RenderCheckbox() noexcept { setFixedSize(20.0f, 20.0f); }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        return constraints.clamp({20.0f, 20.0f});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        // Outer border rect
        fbx::shared::RectData border = {
            .x_ = go.x_, .y_ = go.y_,
            .width_ = 20.0f, .height_ = 20.0f,
            .r_ = theme.text.r, .g_ = theme.text.g, .b_ = theme.text.b, .a_ = theme.text.a,
            .border_radius_ = 4.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&border), sizeof(border)});
        // Inner surface (clear the interior)
        fbx::shared::RectData inner_bg = {
            .x_ = go.x_ + 3.0f, .y_ = go.y_ + 3.0f,
            .width_ = 14.0f, .height_ = 14.0f,
            .r_ = theme.surface.r, .g_ = theme.surface.g, .b_ = theme.surface.b, .a_ = theme.surface.a,
            .border_radius_ = 2.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&inner_bg), sizeof(inner_bg)});
        if (checked_) {
            fbx::shared::RectData fill = {
                .x_ = go.x_ + 4.0f, .y_ = go.y_ + 4.0f,
                .width_ = 12.0f, .height_ = 12.0f,
                .r_ = theme.accent.r, .g_ = theme.accent.g, .b_ = theme.accent.b, .a_ = theme.accent.a,
                .border_radius_ = 2.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&fill), sizeof(fill)});
        }
    }
    void setChecked(bool c) noexcept { checked_ = c; }
    bool checked() const noexcept { return checked_; }
private:
    bool checked_{false};
};

class RenderSwitch : public RenderNode {
public:
    RenderSwitch(bool value) noexcept : value_(value), thumb_x_(value ? 22.0f : 2.0f) {
        setFixedSize(44.0f, 24.0f);
    }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        return constraints.clamp({44.0f, 24.0f});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        // Animate thumb_x_ toward target
        float target = value_ ? 22.0f : 2.0f;
        thumb_x_ = reduceMotion() ? target : thumb_x_ + (target - thumb_x_) * 0.3f;

        // Track. Off, it's dark enough for the white thumb to show on it, under
        // high contrast too (a light grey turned as white as the thumb).
        Color track_color = value_ ? theme.accent : Color{0.45f, 0.45f, 0.45f, 1.0f};
        fbx::shared::RectData track = {
            .x_ = go.x_, .y_ = go.y_,
            .width_ = 44.0f, .height_ = 24.0f,
            .r_ = track_color.r, .g_ = track_color.g, .b_ = track_color.b, .a_ = track_color.a,
            .border_radius_ = 12.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&track), sizeof(track)});
        // Thumb
        fbx::shared::RectData thumb = {
            .x_ = go.x_ + thumb_x_, .y_ = go.y_ + 2.0f,
            .width_ = 20.0f, .height_ = 20.0f,
            .r_ = 1.0f, .g_ = 1.0f, .b_ = 1.0f, .a_ = 1.0f,
            .border_radius_ = 10.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&thumb), sizeof(thumb)});
    }
    void toggle() noexcept { value_ = !value_; }
    void setValue(bool v) noexcept { value_ = v; }
    bool value() const noexcept { return value_; }
private:
    bool value_;
    mutable float thumb_x_;
};

class RenderSlider : public RenderNode {
public:
    RenderSlider(float value, float min_val, float max_val) noexcept
        : value_(value), min_val_(min_val), max_val_(max_val) {}
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        width_ = constraints.max_width_;
        return constraints.clamp({width_, 28.0f});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        float track_left = go.x_ + 14.0f;
        float track_width = width_ - 28.0f;
        float track_y = go.y_ + 12.0f;
        float range = max_val_ - min_val_;
        float t = (range > 0.0f) ? (value_ - min_val_) / range : 0.0f;
        float thumb_cx = track_left + t * track_width;

        // Background track
        fbx::shared::RectData bg = {
            .x_ = track_left, .y_ = track_y,
            .width_ = track_width, .height_ = 4.0f,
            // The track: the theme's text, faint (light grey on dark, darker on light).
            .r_ = theme.text.r, .g_ = theme.text.g, .b_ = theme.text.b, .a_ = 0.22f,
            .border_radius_ = 2.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&bg), sizeof(bg)});
        // Fill
        if (thumb_cx > track_left) {
            fbx::shared::RectData fill = {
                .x_ = track_left, .y_ = track_y,
                .width_ = thumb_cx - track_left, .height_ = 4.0f,
                .r_ = theme.accent.r, .g_ = theme.accent.g, .b_ = theme.accent.b, .a_ = theme.accent.a,
                .border_radius_ = 2.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&fill), sizeof(fill)});
        }
        // Thumb
        fbx::shared::RectData thumb = {
            .x_ = thumb_cx - 10.0f, .y_ = go.y_ + 4.0f,
            .width_ = 20.0f, .height_ = 20.0f,
            .r_ = 1.0f, .g_ = 1.0f, .b_ = 1.0f, .a_ = 1.0f,
            .border_radius_ = 10.0f, .shadow_blur_ = 4.0f, .shadow_alpha_ = 0.3f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&thumb), sizeof(thumb)});
    }
    void setValue(float v) noexcept { value_ = std::clamp(v, min_val_, max_val_); }
    float value() const noexcept { return value_; }
    float minVal() const noexcept { return min_val_; }
    float maxVal() const noexcept { return max_val_; }
    float width() const noexcept { return width_; }
    void startDrag() noexcept { dragging_ = true; }
    void endDrag() noexcept { dragging_ = false; }
    bool dragging() const noexcept { return dragging_; }
    float computeValue(float x) const noexcept {
        float track_left = 14.0f;
        float track_width = width_ - 28.0f;
        float t = (track_width > 0.0f) ? (x - track_left) / track_width : 0.0f;
        return std::clamp(min_val_ + t * (max_val_ - min_val_), min_val_, max_val_);
    }
private:
    float value_, min_val_, max_val_;
    float width_{200.0f};
    bool dragging_{false};
};

class RenderProgressBar : public RenderNode {
public:
    explicit RenderProgressBar(float value) noexcept : value_(value) {}
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        return constraints.clamp({constraints.max_width_, 6.0f});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        float w = size_.width_;
        // Background track
        fbx::shared::RectData bg = {
            .x_ = go.x_, .y_ = go.y_,
            .width_ = w, .height_ = 6.0f,
            .r_ = theme.text.r, .g_ = theme.text.g, .b_ = theme.text.b, .a_ = 0.22f,
            .border_radius_ = 3.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&bg), sizeof(bg)});
        // Fill
        float fill_w = w * value_;
        if (fill_w > 0.0f) {
            fbx::shared::RectData fill = {
                .x_ = go.x_, .y_ = go.y_,
                .width_ = fill_w, .height_ = 6.0f,
                .r_ = theme.accent.r, .g_ = theme.accent.g, .b_ = theme.accent.b, .a_ = theme.accent.a,
                .border_radius_ = 3.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&fill), sizeof(fill)});
        }
    }
    void setValue(float v) noexcept { value_ = std::clamp(v, 0.0f, 1.0f); }
    float value() const noexcept { return value_; }
private:
    float value_;
};

// An indeterminate activity spinner: `count` dots arranged in a ring, each
// faded by how far a rotating "head" has moved past it (a comet tail). phase_ is
// the head position in [0,count) and is advanced from wall-clock time by
// SpinnerElement each frame. No rotation transform — per-dot opacity is a pure
// function of phase, so the look is fully determined by phase_ and testable.
class RenderSpinner : public RenderNode {
public:
    RenderSpinner(float diameter, int count, Color color) noexcept
        : diameter_(diameter), count_(count < 1 ? 1 : count), color_(color) {}

    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        return c.clamp({diameter_, diameter_});
    }

    void  setPhase(float p) noexcept { phase_ = p; }
    [[nodiscard]] float phase()    const noexcept { return phase_; }
    void  setColor(Color c) noexcept { color_ = c; }
    [[nodiscard]] int   dotCount() const noexcept { return count_; }

    // Brightness of dot i for a continuous head position in [0,count). The head
    // dot is brightest (→1.0); dots fade toward minA the farther the head is
    // *ahead* of them, so the bright comet tail trails behind the head. Pure.
    static float dotAlpha(int i, float head, int count, float minA = kMinAlpha) noexcept {
        if (count < 1) return 1.0f;
        float n    = static_cast<float>(count);
        float lead = std::fmod((head - static_cast<float>(i)) + n, n);   // 0..count
        float t    = 1.0f - lead / n;                                    // 1 at head → ~0 ahead
        return minA + (1.0f - minA) * t;
    }

    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        const float cx    = go.x_ + size_.width_  * 0.5f;
        const float cy    = go.y_ + size_.height_ * 0.5f;
        const float dotR  = diameter_ * 0.11f;
        const float ringR = size_.width_ * 0.5f - dotR;
        constexpr float kPi = 3.14159265358979323846f;
        for (int i = 0; i < count_; ++i) {
            float ang = -kPi * 0.5f + 2.0f * kPi * static_cast<float>(i) / static_cast<float>(count_);
            float dx  = cx + ringR * std::cos(ang);
            float dy  = cy + ringR * std::sin(ang);
            fbx::shared::RectData dot = {
                .x_ = dx - dotR, .y_ = dy - dotR,
                .width_ = dotR * 2.0f, .height_ = dotR * 2.0f,
                .r_ = color_.r, .g_ = color_.g, .b_ = color_.b,
                .a_ = color_.a * dotAlpha(i, phase_, count_),
                .border_radius_ = dotR, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            dl.addCommand(fbx::shared::CommandType::DrawRect,
                {reinterpret_cast<const uint8_t*>(&dot), sizeof(dot)});
        }
    }

private:
    static constexpr float kMinAlpha = 0.15f;
    float diameter_;
    int   count_;
    Color color_;
    float phase_{0.0f};
};

class RenderRadioButton : public RenderNode {
public:
    RenderRadioButton() noexcept { setFixedSize(20.0f, 20.0f); }
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        return constraints.clamp({20.0f, 20.0f});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        // Outer circle border
        fbx::shared::RectData outer = {
            .x_ = go.x_, .y_ = go.y_,
            .width_ = 20.0f, .height_ = 20.0f,
            .r_ = theme.text.r, .g_ = theme.text.g, .b_ = theme.text.b, .a_ = theme.text.a,
            .border_radius_ = 10.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&outer), sizeof(outer)});
        // Inner surface (clears the border interior)
        fbx::shared::RectData inner_bg = {
            .x_ = go.x_ + 2.0f, .y_ = go.y_ + 2.0f,
            .width_ = 16.0f, .height_ = 16.0f,
            .r_ = theme.surface.r, .g_ = theme.surface.g, .b_ = theme.surface.b, .a_ = theme.surface.a,
            .border_radius_ = 8.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&inner_bg), sizeof(inner_bg)});
        if (selected_) {
            fbx::shared::RectData dot = {
                .x_ = go.x_ + 5.0f, .y_ = go.y_ + 5.0f,
                .width_ = 10.0f, .height_ = 10.0f,
                .r_ = theme.accent.r, .g_ = theme.accent.g, .b_ = theme.accent.b, .a_ = theme.accent.a,
                .border_radius_ = 5.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&dot), sizeof(dot)});
        }
    }
    void setSelected(bool s) noexcept { selected_ = s; }
    bool selected() const noexcept { return selected_; }
private:
    bool selected_{false};
};

class RenderCard : public RenderNode {
public:
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (!children_.empty()) {
            float pad = 16.0f;
            Constraints child_c = {
                0.0f, std::max(0.0f, constraints.max_width_ - pad * 2.0f),
                0.0f, std::max(0.0f, constraints.max_height_ - pad * 2.0f)
            };
            Size child_size = children_[0]->layout(child_c);
            children_[0]->setOffset({pad, pad});
            Size desired = {child_size.width_ + pad * 2.0f, child_size.height_ + pad * 2.0f};
            return constraints.clamp(desired);
        }
        return constraints.clamp({0.0f, 0.0f});
    }
    // The card's own surface is what its content sits on (painted below, not
    // via setBackgroundColor) — report it, or text inside a card was judged
    // against the window behind the card.
    [[nodiscard]] bool fillColor(const fbx::xkit::Theme& theme, Color& out) const noexcept override {
        out = theme.surface;
        return true;
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        // Shadow
        fbx::shared::RectData shadow = {
            .x_ = go.x_ + 2.0f, .y_ = go.y_ + 4.0f,
            .width_ = size_.width_, .height_ = size_.height_,
            .r_ = 0.0f, .g_ = 0.0f, .b_ = 0.0f, .a_ = 0.15f,
            .border_radius_ = 12.0f, .shadow_blur_ = 8.0f, .shadow_alpha_ = 0.15f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&shadow), sizeof(shadow)});
        // Surface
        fbx::shared::RectData card = {
            .x_ = go.x_, .y_ = go.y_,
            .width_ = size_.width_, .height_ = size_.height_,
            .r_ = theme.surface.r, .g_ = theme.surface.g, .b_ = theme.surface.b, .a_ = theme.surface.a,
            .border_radius_ = 12.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&card), sizeof(card)});
    }
};

// A splitter handle between two flex panes: a bar that fills the cross axis and
// is `thickness` px along the main axis. `vertical` = a vertical bar between
// left/right panes; otherwise a horizontal bar between top/bottom panes.
class RenderSplitter : public RenderNode {
public:
    RenderSplitter(bool vertical, float thickness) noexcept
        : vertical_(vertical), thickness_(thickness) {}
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        return vertical_ ? c.clamp({thickness_, c.max_height_})
                         : c.clamp({c.max_width_, thickness_});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto col = fbx::xkit::ThemeManager::getInstance().getCurrentTheme().text;
        fbx::shared::RectData r = {
            .x_ = go.x_, .y_ = go.y_,
            .width_ = size_.width_, .height_ = size_.height_,
            .r_ = col.r, .g_ = col.g, .b_ = col.b, .a_ = 0.18f,
            .border_radius_ = 0.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
    }
private:
    bool vertical_;
    float thickness_;
};

class RenderDivider : public RenderNode {
public:
    explicit RenderDivider(float thickness) noexcept : thickness_(thickness) {}
    // Horizontal in a column. A divider placed in a row is measured with an
    // unbounded width — it separates columns, so it's a vertical line there
    // (as tall as the row lets it be) instead of a horizontal one that ate
    // half the row.
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        vertical_ = constraints.max_width_ >= 50000.0f;
        if (vertical_) {
            float h = constraints.max_height_ < 50000.0f ? constraints.max_height_ : constraints.min_height_;
            return constraints.clamp({thickness_, h});
        }
        return constraints.clamp({constraints.max_width_, thickness_});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        auto c = fbx::xkit::ThemeManager::getInstance().getCurrentTheme().text;
        fbx::shared::RectData rect = {
            .x_ = go.x_, .y_ = go.y_,
            .width_ = vertical_ ? thickness_ : size_.width_,
            .height_ = vertical_ ? size_.height_ : thickness_,
            .r_ = c.r, .g_ = c.g, .b_ = c.b, .a_ = 0.12f, // subtle tint of text color
            .border_radius_ = 0.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&rect), sizeof(rect)});
    }
private:
    float thickness_;
    bool  vertical_ = false;
};

class RenderListTile : public RenderNode {
public:
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        float w = constraints.max_width_;
        float content_x_start = has_leading_ ? 72.0f : 16.0f;
        // What is on the right takes the room it needs (at least 40, at most half the
        // row): a 40 px slot cut off every button wider than that.
        float trail_w = 40.0f;
        if (has_trailing_ && !children_.empty()) {
            const float most = std::max(40.0f, w * 0.5f);
            Size s = children_.back()->layout({0.0f, most, 0.0f, 40.0f});
            if (s.width_ >= most) s = children_.back()->layout({0.0f, 40.0f, 0.0f, 40.0f});   // one that fills
            trail_w = std::max(40.0f, s.width_);
        }
        float content_width = w - content_x_start - (has_trailing_ ? trail_w + 16.0f + (trail_w > 40.0f ? 12.0f : 0.0f) : 16.0f);

        float title_h = 0.0f, subtitle_h = 0.0f;
        int ci = 0;
        if (has_leading_ && ci < static_cast<int>(children_.size())) {
            (void)children_[ci]->layout({0.0f, 40.0f, 0.0f, 40.0f});
            ci++;
        }
        if (has_title_ && ci < static_cast<int>(children_.size())) {
            Size s = children_[ci]->layout({0.0f, content_width, 0.0f, 40.0f});
            title_h = s.height_;
            ci++;
        }
        if (has_subtitle_ && ci < static_cast<int>(children_.size())) {
            // Any widget may be a subtitle (a segmented control, a field), not
            // just a 12 px line: a 30 px cap squeezed a 40 px control into a
            // slot it overflowed, drawing it over the title.
            // A list (of networks, of devices) is as long as it is; what fills whatever it's
            // given gets kFill.
            constexpr float kFill = 400.0f, kEnough = 100000.0f;
            Size s = children_[ci]->layout({0.0f, content_width, 0.0f, kFill});
            if (s.height_ >= kFill) s = children_[ci]->layout({0.0f, content_width, 0.0f, kEnough});
            if (s.height_ >= kEnough) s = children_[ci]->layout({0.0f, content_width, 0.0f, kFill});
            subtitle_h = s.height_;
            ci++;
        }

        float text_block_h = title_h + subtitle_h;
        float total_h = std::max(56.0f, text_block_h + 16.0f);
        float text_start_y = (total_h - text_block_h) / 2.0f;

        ci = 0;
        if (has_leading_ && ci < static_cast<int>(children_.size())) {
            float lh = children_[ci]->getSize().height_;
            children_[ci]->setOffset({16.0f, (total_h - lh) / 2.0f});
            ci++;
        }
        if (has_title_ && ci < static_cast<int>(children_.size())) {
            children_[ci]->setOffset({content_x_start, text_start_y});
            ci++;
        }
        if (has_subtitle_ && ci < static_cast<int>(children_.size())) {
            children_[ci]->setOffset({content_x_start, text_start_y + title_h});
            ci++;
        }
        if (has_trailing_ && ci < static_cast<int>(children_.size())) {
            float th = children_[ci]->getSize().height_;
            // In the middle; beside a list, at its top, by the title, and not halfway down it.
            constexpr float kTall = 160.0f;
            children_[ci]->setOffset({w - 16.0f - trail_w, total_h > kTall ? 8.0f : (total_h - th) / 2.0f});
            ci++;
        }
        return constraints.clamp({w, total_h});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        if (pressed_) {
            const Color p = fbx::xkit::ThemeManager::getInstance().getCurrentTheme().pressed;
            fbx::shared::RectData highlight = {
                .x_ = go.x_, .y_ = go.y_,
                .width_ = size_.width_, .height_ = size_.height_,
                .r_ = p.r, .g_ = p.g, .b_ = p.b, .a_ = p.a,
                .border_radius_ = 0.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
            };
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&highlight), sizeof(highlight)});
        }
    }
    void setHasLeading(bool v) noexcept { has_leading_ = v; }
    void setHasTitle(bool v) noexcept { has_title_ = v; }
    void setHasSubtitle(bool v) noexcept { has_subtitle_ = v; }
    void setHasTrailing(bool v) noexcept { has_trailing_ = v; }
    void setPressed(bool v) noexcept { pressed_ = v; }
    bool pressed() const noexcept { return pressed_; }
private:
    bool has_leading_{false}, has_title_{false}, has_subtitle_{false}, has_trailing_{false};
    bool pressed_{false};
};

class RenderBadge : public RenderNode {
public:
    explicit RenderBadge(int count) noexcept : count_(count) {}
    [[nodiscard]] Size performLayout(const Constraints& constraints) noexcept override {
        if (!children_.empty()) {
            Size s = children_[0]->layout(constraints);
            children_[0]->setOffset({0.0f, 0.0f});
            return constraints.clamp(s);
        }
        return constraints.clamp({0.0f, 0.0f});
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset go) noexcept override {
        if (count_ <= 0) return;
        auto theme = fbx::xkit::ThemeManager::getInstance().getCurrentTheme();
        float bx = go.x_ + size_.width_ - 14.0f;
        float by = go.y_ - 4.0f;
        // Badge circle
        fbx::shared::RectData badge = {
            .x_ = bx, .y_ = by,
            .width_ = 18.0f, .height_ = 18.0f,
            .r_ = theme.accent.r, .g_ = theme.accent.g, .b_ = theme.accent.b, .a_ = theme.accent.a,
            .border_radius_ = 9.0f, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f
        };
        dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&badge), sizeof(badge)});
        // Count text
        std::string count_str = std::to_string(count_);
        fbx::shared::TextData td = {
            .x_ = bx + 3.0f, .y_ = by + 2.0f,
            .font_size_ = 11.0f,
            .r_ = 1.0f, .g_ = 1.0f, .b_ = 1.0f, .a_ = 1.0f,
            .string_length_ = static_cast<uint32_t>(count_str.length())
        };
        std::vector<uint8_t> payload(sizeof(td) + td.string_length_);
        std::memcpy(payload.data(), &td, sizeof(td));
        std::memcpy(payload.data() + sizeof(td), count_str.data(), td.string_length_);
        dl.addCommand(fbx::shared::CommandType::DrawText, payload);
    }
    void setCount(int c) noexcept { count_ = c; }
    int count() const noexcept { return count_; }
private:
    int count_;
};

} // namespace fbx::xkit
