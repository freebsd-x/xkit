// Things shown: image, card, expander, divider, splitter, list tile, badge.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

namespace fbx::xkit {

class ImageElement : public Element {
public:
    explicit ImageElement(std::shared_ptr<ImageWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        auto img_widget = std::static_pointer_cast<ImageWidget>(widget_);

        if (img_widget->hasPixels()) {
            // Pixel-data path: caller already decoded/rendered to RGBA buffer.
            float disp_w = img_widget->hasFixedSize()
                ? img_widget->fixedWidth()
                : static_cast<float>(img_widget->pixelWidth());
            float disp_h = img_widget->hasFixedSize()
                ? img_widget->fixedHeight()
                : static_cast<float>(img_widget->pixelHeight());
            renderNode_ = std::make_shared<RenderImage>(
                img_widget->pixels(),           // copy — widget may be replaced
                img_widget->pixelWidth(),
                img_widget->pixelHeight(),
                disp_w, disp_h, img_widget->fitMode());
        } else if (img_widget->source()) {
            auto node = std::make_shared<RenderImage>(std::vector<uint8_t>{}, 0, 0, img_widget->fixedWidth(),
                                                      img_widget->fixedHeight(), img_widget->fitMode());
            renderNode_ = node;
            drawAtScale();
        } else {
            uint32_t tw = 64, th = 64;
            if (img_widget->hasFixedSize()) {
                tw = static_cast<uint32_t>(img_widget->fixedWidth());
                th = static_cast<uint32_t>(img_widget->fixedHeight());
            }
            path_ = resolve_asset_path(img_widget->path());
            // A drawing (SVG) has the pixels it's asked for, so as many as the screen will
            // show; a photo has its own.
            const bool drawing = path_.ends_with(".svg") || path_.ends_with(".SVG");
            drawn_scale_ = drawing ? displayScale() : 1.0f;
            tw_ = tw; th_ = th;
            auto image_res = fbx::xrender::ImageDecoder::decode(path_, devicePixels(tw), devicePixels(th));
            if (!drawing || !image_res) path_.clear();
            if (image_res) {
                auto& img_data = image_res.value();
                // Use the widget's fixed size as display size (or the decoded size if no fixed size).
                float disp_w = img_widget->hasFixedSize()
                    ? img_widget->fixedWidth()
                    : static_cast<float>(img_data.width_) / drawn_scale_;
                float disp_h = img_widget->hasFixedSize()
                    ? img_widget->fixedHeight()
                    : static_cast<float>(img_data.height_) / drawn_scale_;
                auto node = std::make_shared<RenderImage>(std::vector<uint8_t>{}, 0, 0, disp_w, disp_h, img_widget->fitMode());
                node->setPixels(std::move(img_data.pixels_), img_data.width_, img_data.height_, drawn_scale_);
                renderNode_ = node;
            } else {
                renderNode_ = std::make_shared<RenderBox>(static_cast<float>(tw), static_cast<float>(th));
            }
        }
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> p) noexcept override { parent_ = p; renderNode_->setOwnerElement(shared_from_this()); }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = w; apply_widget_props(renderNode_, widget_); }
    void unmount() noexcept override { parent_.reset(); }
    // The same picture isn't read or sent to the screen again. Another one, or one the app
    // draws, is made anew. (A file whose picture has changed needs another key.)
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<ImageWidget>(widget_), b = std::static_pointer_cast<ImageWidget>(next);
        if (a->source() || b->source() || a->path() != b->path() || a->fitMode() != b->fitMode() ||
            a->hasFixedSize() != b->hasFixedSize() || a->fixedWidth() != b->fixedWidth() || a->fixedHeight() != b->fixedHeight() ||
            a->pixelWidth() != b->pixelWidth() || a->pixelHeight() != b->pixelHeight() || a->pixels() != b->pixels()) return false;
        update(next);
        return true;
    }
    // The display's scale changed: drawn again at it, or kept as it was if it can't be.
    void syncState() noexcept override {
        Element::syncState();
        if (drawn_scale_ != displayScale() &&
            (!path_.empty() || std::static_pointer_cast<ImageWidget>(widget_)->source())) drawAtScale();
    }

private:
    [[nodiscard]] uint32_t devicePixels(uint32_t logical) const noexcept {
        return std::max(1u, static_cast<uint32_t>(std::lround(static_cast<double>(logical) * drawn_scale_)));
    }
    void drawAtScale() noexcept {
        drawn_scale_ = displayScale();
        const auto node = std::dynamic_pointer_cast<RenderImage>(renderNode_);
        if (!node) return;
        if (const auto& source = std::static_pointer_cast<ImageWidget>(widget_)->source()) {
            std::vector<uint8_t> rgba;
            uint32_t w = 0, h = 0;
            if (source(drawn_scale_, rgba, w, h) && w > 0 && h > 0 && rgba.size() >= std::size_t{w} * h * 4)
                node->setPixels(std::move(rgba), w, h, drawn_scale_);
        } else if (auto img = fbx::xrender::ImageDecoder::decode(path_, devicePixels(tw_), devicePixels(th_))) {
            node->setPixels(std::move(img->pixels_), img->width_, img->height_, drawn_scale_);
        }
    }

    std::string path_;            // a drawing's, which can be drawn at any scale
    uint32_t    tw_{0}, th_{0};
    float       drawn_scale_{1.0f};
};
std::shared_ptr<Element> ImageWidget::createElement() noexcept { return std::make_shared<ImageElement>(std::static_pointer_cast<ImageWidget>(shared_from_this())); }

// ─── CardElement ──────────────────────────────────────────────────────────────

class CardElement : public Element {
public:
    explicit CardElement(std::shared_ptr<CardWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        renderNode_ = std::make_shared<RenderCard>();
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto w = std::static_pointer_cast<CardWidget>(widget_);
        if (w->child()) {
            child_element_ = w->child()->createElement();
            child_element_->mount(shared_from_this());
            renderNode_->addChild(child_element_->getRenderNode());
        }
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        if (child_element_) child_element_->unmount();
        renderNode_->clearChildren();
        child_element_.reset();
        mount(parent_.lock());
    }
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        widget_ = next;
        apply_widget_props(renderNode_, widget_);
        child_element_ = reconcile(std::move(child_element_), std::static_pointer_cast<CardWidget>(widget_)->child(), shared_from_this());
        renderNode_->clearChildren();
        if (child_element_) renderNode_->addChild(child_element_->getRenderNode());
        return true;
    }
    void unmount() noexcept override {
        if (child_element_) child_element_->unmount();
        renderNode_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme& theme) noexcept override {
        (void)theme;
        if (child_element_) child_element_->onThemeChanged(theme);
    }
    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        if (child_element_) child_element_->syncState();
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (child_element_ && child_element_->handleEvent(event)) return true;
        return false;
    }
private:
    std::shared_ptr<Element> child_element_;
};

std::shared_ptr<Element> CardWidget::createElement() noexcept {
    return std::make_shared<CardElement>(std::static_pointer_cast<CardWidget>(shared_from_this()));
}

// ─── ExpanderElement ────────────────────────────────────────────────────────────
// A FlexColumn whose children are [header-row] when collapsed and
// [header-row, content] when expanded. Toggling rebuilds the child list so the
// column's measured height reflects the state (collapse actually removes the
// content from layout, it is not merely hidden). The header row is a FlexRow of
// a disclosure caret + the user's header widget; a press anywhere inside it
// toggles.
class ExpanderElement : public Element {
public:
    explicit ExpanderElement(std::shared_ptr<ExpanderWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        given_ = widget->expanded();
        auto col = std::make_shared<RenderFlexColumn>();
        col->setGap(widget->contentGap());
        renderNode_ = col;
        apply_widget_props(renderNode_, widget_);
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        rebuild();
    }

    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        rebuild();
    }

    // Its title and what's in it go on. Open or not: as a switch's value, the app's if it's
    // told (onToggle), else what the user left it at.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<ExpanderWidget>(widget_), b = std::static_pointer_cast<ExpanderWidget>(next);
        const bool given = b->expanded();
        if (!b->onToggle() && given == given_) b->setExpanded(a->expanded());
        given_ = given;
        widget_ = next;
        apply_widget_props(renderNode_, widget_);
        rebuild(/*keep=*/true);
        return true;
    }

    void unmount() noexcept override {
        teardownChildren();
        parent_.reset();
    }

    void onThemeChanged(const Theme& theme) noexcept override {
        if (header_element_)  header_element_->onThemeChanged(theme);
        if (content_element_) content_element_->onThemeChanged(theme);
    }

    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        if (header_element_)  header_element_->syncState();
        if (content_element_) content_element_->syncState();
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        // A press inside the header row toggles the section.
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0
            && header_element_) {
            auto hn  = header_element_->getRenderNode();
            auto pos = hn->getAbsoluteOffset();
            auto sz  = hn->getSize();
            float mx = static_cast<float>(event.value_a_);
            float my = static_cast<float>(event.value_b_);
            if (mx >= pos.x_ && mx <= pos.x_ + sz.width_ &&
                my >= pos.y_ && my <= pos.y_ + sz.height_) {
                auto w = std::static_pointer_cast<ExpanderWidget>(widget_);
                w->toggle();
                rebuild(true);          // (its header goes on as it is: the keyboard may be on it)
                if (w->onToggle()) w->onToggle()(w->expanded());
                return true;
            }
        }
        // Otherwise let an expanded content subtree handle it (interactive children).
        if (content_element_ && content_element_->handleEvent(event)) return true;
        return false;
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto w   = std::static_pointer_cast<ExpanderWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        SemanticNode node{
            .id      = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role    = w->accessibilityRole().empty() ? "Disclosure" : w->accessibilityRole(),
            .label   = w->accessibilityLabel(),
            .value   = w->expanded() ? "expanded" : "collapsed",
            .focused = false,
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_,
            .children = {}
        };
        if (header_element_) node.children.push_back(header_element_->getSemanticTree());
        if (w->expanded() && content_element_)
            node.children.push_back(content_element_->getSemanticTree());
        return node;
    }

private:
    void teardownChildren() noexcept {
        if (header_element_)  header_element_->unmount();
        if (content_element_) content_element_->unmount();
        header_element_.reset();
        content_element_.reset();
        renderNode_->clearChildren();
    }

    // (Re)build the header row, and the content below it when expanded.
    // `keep`: what's there goes on as the new ones (take).
    void rebuild(bool keep = false) noexcept {
        if (!keep) teardownChildren();
        auto w = std::static_pointer_cast<ExpanderWidget>(widget_);

        // Header row = caret + the user's header widget; the whole row is clickable.
        auto caret = std::make_shared<TextWidget>(
            w->expanded() ? std::string(ICON_SMALL_DOWN)   // ▾
                          : std::string(ICON_SMALL_RIGHT),   // ▸
            textSize(TextRole::Body));
        std::vector<std::shared_ptr<Widget>> row_children{caret};
        if (w->header()) row_children.push_back(w->header());
        auto headerRow = std::make_shared<FlexRow>(std::move(row_children));
        headerRow->setGap(6.0f);
        headerRow->setCrossAxisAlignment(CrossAxisAlignment::Center);
        headerRow->setCursor(CursorShape::Pointer);

        const auto self = shared_from_this();
        header_element_ = reconcile(std::move(header_element_), headerRow, self);
        content_element_ = reconcile(std::move(content_element_), w->expanded() ? w->content() : nullptr, self);
        renderNode_->clearChildren();
        renderNode_->addChild(header_element_->getRenderNode());
        if (content_element_) renderNode_->addChild(content_element_->getRenderNode());
    }

    std::shared_ptr<Element> header_element_;
    std::shared_ptr<Element> content_element_;
    bool given_;   // open or not, as its widget came (take)
};

std::shared_ptr<Element> ExpanderWidget::createElement() noexcept {
    return std::make_shared<ExpanderElement>(std::static_pointer_cast<ExpanderWidget>(shared_from_this()));
}

// ─── DividerElement ───────────────────────────────────────────────────────────

class DividerElement : public Element {
public:
    explicit DividerElement(std::shared_ptr<DividerWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        renderNode_ = std::make_shared<RenderDivider>(widget->thickness());
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        apply_widget_props(renderNode_, widget_);
    }
    void unmount() noexcept override { parent_.reset(); }
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        if (std::static_pointer_cast<DividerWidget>(widget_)->thickness() != std::static_pointer_cast<DividerWidget>(next)->thickness()) return false;
        update(next);
        return true;
    }
};

std::shared_ptr<Element> DividerWidget::createElement() noexcept {
    return std::make_shared<DividerElement>(std::static_pointer_cast<DividerWidget>(shared_from_this()));
}

// ─── SplitterElement ──────────────────────────────────────────────────────────

class SplitterElement : public Element {
    bool vertical_{true};
    bool dragging_{false};
public:
    explicit SplitterElement(std::shared_ptr<SplitterWidget> widget) {
        vertical_ = widget->orientation() == SplitterWidget::Orientation::Vertical;
        widget_ = std::static_pointer_cast<Widget>(widget);
        renderNode_ = std::make_shared<RenderSplitter>(vertical_, widget->thickness());
        // A vertical bar resizes left/right (col-resize ↔); a horizontal bar
        // resizes top/bottom (row-resize ↕).
        renderNode_->setCursor(vertical_ ? CursorShape::ColResize
                                         : CursorShape::RowResize);
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        apply_widget_props(renderNode_, widget_);
    }
    // (A drag goes on: each move of it may have the screen built again.)
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<SplitterWidget>(widget_), b = std::static_pointer_cast<SplitterWidget>(next);
        if (a->orientation() != b->orientation() || a->thickness() != b->thickness()) return false;
        update(next);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& ev) noexcept override {
        if (ev.type_ == shared::InputEventType::MouseButton) {
            if (ev.char_value_ != 0) {           // button down → begin drag
                dragging_ = true;
                XApplication::capturePointer(shared_from_this());
                reportRatio(ev);
            } else {                              // button up → end drag
                dragging_ = false;               // capture auto-released by the app
            }
            return true;
        }
        if (ev.type_ == shared::InputEventType::MouseMove && dragging_) {
            reportRatio(ev);
            return true;
        }
        return Element::handleEvent(ev);
    }

private:
    // Express the cursor's position along the split axis as a fraction of the
    // container and hand it to the host's onDrag callback.
    void reportRatio(const shared::InputMessage& ev) noexcept {
        auto w = std::static_pointer_cast<SplitterWidget>(widget_);
        const auto& cb = w->onDragCallback();
        if (!cb) return;
        Size   psize = renderNode_->parentSize();
        Offset poff  = renderNode_->parentAbsoluteOffset();
        float ratio;
        if (vertical_) {
            if (psize.width_ <= 1.0f) return;
            ratio = (static_cast<float>(ev.value_a_) - poff.x_) / psize.width_;
        } else {
            if (psize.height_ <= 1.0f) return;
            ratio = (static_cast<float>(ev.value_b_) - poff.y_) / psize.height_;
        }
        ratio = ratio < 0.1f ? 0.1f : (ratio > 0.9f ? 0.9f : ratio);
        cb(ratio);
    }
};

std::shared_ptr<Element> SplitterWidget::createElement() noexcept {
    return std::make_shared<SplitterElement>(std::static_pointer_cast<SplitterWidget>(shared_from_this()));
}

// ─── ListTileElement ──────────────────────────────────────────────────────────

class ListTileElement : public Element {
public:
    explicit ListTileElement(std::shared_ptr<ListTileWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        auto node = std::make_shared<RenderListTile>();
        auto w = std::static_pointer_cast<ListTileWidget>(widget_);
        node->setHasLeading(w->leading() != nullptr);
        node->setHasTitle(w->title() != nullptr);
        node->setHasSubtitle(w->subtitle() != nullptr);
        node->setHasTrailing(w->trailing() != nullptr);
        renderNode_ = node;
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto w = std::static_pointer_cast<ListTileWidget>(widget_);
        nameControls(*w);
        // Order: leading, title, subtitle, trailing
        for (auto* sw : {&w->leading(), &w->title(), &w->subtitle(), &w->trailing()}) {
            if (*sw) {
                auto el = (*sw)->createElement();
                el->mount(shared_from_this());
                child_elements_.push_back(el);
                renderNode_->addChild(el->getRenderNode());
            }
        }
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        for (auto& el : child_elements_) el->unmount();
        child_elements_.clear();
        renderNode_->clearChildren();
        mount(parent_.lock());
    }
    // Each part goes on as the same part of the new row.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto parts = [](const ListTileWidget& t) { return std::array<std::shared_ptr<Widget>, 4>{t.leading(), t.title(), t.subtitle(), t.trailing()}; };
        const auto was = parts(*std::static_pointer_cast<ListTileWidget>(widget_));
        widget_ = next;
        const auto w = std::static_pointer_cast<ListTileWidget>(widget_);
        const auto now = parts(*w);
        const auto node = std::static_pointer_cast<RenderListTile>(renderNode_);
        node->setHasLeading(now[0] != nullptr);
        node->setHasTitle(now[1] != nullptr);
        node->setHasSubtitle(now[2] != nullptr);
        node->setHasTrailing(now[3] != nullptr);
        apply_widget_props(renderNode_, widget_);
        nameControls(*w);
        std::vector<std::shared_ptr<Element>> had;
        had.swap(child_elements_);
        renderNode_->clearChildren();
        for (size_t i = 0; i < now.size(); ++i) {
            const auto it = std::find_if(had.begin(), had.end(), [&](const auto& e) { return e && was[i] && e->sourceWidget() == was[i]; });
            auto e = reconcile(it != had.end() ? std::exchange(*it, nullptr) : nullptr, now[i], shared_from_this());
            if (!e) continue;
            renderNode_->addChild(e->getRenderNode());
            child_elements_.push_back(std::move(e));
        }
        for (const auto& e : had) dropElement(e);
        return true;
    }
    // A switch or slider in a row is what the row's title says, to a screen reader.
    static void nameControls(const ListTileWidget& w) {
        if (const auto title = std::dynamic_pointer_cast<TextWidget>(w.title()))
            for (Widget* c : {w.leading().get(), w.subtitle().get(), w.trailing().get()})
                if (c && c->accessibilityLabel().empty() &&
                    (dynamic_cast<SwitchWidget*>(c) || dynamic_cast<SliderWidget*>(c) || dynamic_cast<CheckboxWidget*>(c)))
                    c->setAccessibilityLabel(title->text());
    }
    void unmount() noexcept override {
        for (auto& el : child_elements_) el->unmount();
        child_elements_.clear();
        renderNode_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme& theme) noexcept override {
        for (auto& el : child_elements_) el->onThemeChanged(theme);
    }
    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        for (auto& el : child_elements_) el->syncState();
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        // Route mouse events to the specific child element under the cursor first
        // (e.g. a SwitchWidget in the trailing slot should receive the click, not just onTap).
        if (event.type_ == shared::InputEventType::MouseMove ||
            event.type_ == shared::InputEventType::MouseButton) {
            float mx = static_cast<float>(event.value_a_);
            float my = static_cast<float>(event.value_b_);
            for (auto& child : child_elements_) {
                auto node = child->getRenderNode();
                auto off  = node->getAbsoluteOffset();
                auto sz   = node->getSize();
                if (mx >= off.x_ && mx < off.x_ + sz.width_ &&
                    my >= off.y_ && my < off.y_ + sz.height_) {
                    if (child->handleEvent(event)) return true;
                }
            }
        }
        // Tile-level press / tap fallback.
        if (event.type_ == shared::InputEventType::MouseButton) {
            auto node = std::static_pointer_cast<RenderListTile>(renderNode_);
            if (event.char_value_ != 0) {
                node->setPressed(true);
                auto w = std::static_pointer_cast<ListTileWidget>(widget_);
                if (w->onTap()) w->onTap()();
                return true;
            } else {
                node->setPressed(false);
                return true;
            }
        }
        return false;
    }
private:
    std::vector<std::shared_ptr<Element>> child_elements_;
};

std::shared_ptr<Element> ListTileWidget::createElement() noexcept {
    return std::make_shared<ListTileElement>(std::static_pointer_cast<ListTileWidget>(shared_from_this()));
}

// ─── BadgeElement ─────────────────────────────────────────────────────────────

class BadgeElement : public Element {
public:
    explicit BadgeElement(std::shared_ptr<BadgeWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        auto node = std::make_shared<RenderBadge>(widget->count());
        renderNode_ = node;
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto w = std::static_pointer_cast<BadgeWidget>(widget_);
        if (w->child()) {
            child_element_ = w->child()->createElement();
            child_element_->mount(shared_from_this());
            renderNode_->addChild(child_element_->getRenderNode());
        }
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        auto w = std::static_pointer_cast<BadgeWidget>(widget_);
        std::static_pointer_cast<RenderBadge>(renderNode_)->setCount(w->count());
        if (child_element_) child_element_->unmount();
        renderNode_->clearChildren();
        child_element_.reset();
        mount(parent_.lock());
    }
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        widget_ = next;
        const auto w = std::static_pointer_cast<BadgeWidget>(widget_);
        std::static_pointer_cast<RenderBadge>(renderNode_)->setCount(w->count());
        apply_widget_props(renderNode_, widget_);
        child_element_ = reconcile(std::move(child_element_), w->child(), shared_from_this());
        renderNode_->clearChildren();
        if (child_element_) renderNode_->addChild(child_element_->getRenderNode());
        return true;
    }
    void unmount() noexcept override {
        if (child_element_) child_element_->unmount();
        renderNode_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme& theme) noexcept override {
        if (child_element_) child_element_->onThemeChanged(theme);
    }
    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        if (child_element_) child_element_->syncState();
    }
private:
    std::shared_ptr<Element> child_element_;
};

std::shared_ptr<Element> BadgeWidget::createElement() noexcept {
    return std::make_shared<BadgeElement>(std::static_pointer_cast<BadgeWidget>(shared_from_this()));
}

} // namespace fbx::xkit
