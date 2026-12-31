// Controls: segmented control, button, checkbox, switch, slider, progress bar, radio button, stepper, spinner.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

namespace fbx::xkit {

class SegmentedControlElement : public Element {
public:
    explicit SegmentedControlElement(std::shared_ptr<SegmentedControlWidget> w) : given_(w->selected()) {
        widget_ = std::move(w);
        renderNode_ = std::make_shared<RenderFlexRow>();
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        rebuild();
    }
    void update(std::shared_ptr<Widget> nw) noexcept override { widget_ = std::move(nw); rebuild(); }
    // Its segments go on at their places; which is chosen, as a switch's value (below).
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto was = std::static_pointer_cast<SegmentedControlWidget>(widget_), w = std::static_pointer_cast<SegmentedControlWidget>(next);
        const int given = w->selected();
        if (!w->onChange() && given == given_ && was->segments() == w->segments()) w->setSelected(was->selected());
        given_ = given;
        widget_ = next;
        apply_widget_props(renderNode_, widget_);
        rebuild(/*keep=*/true);
        return true;
    }
    void unmount() noexcept override {
        for (auto& e : segment_elements_) e->unmount();
        segment_elements_.clear();
        renderNode_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme&) noexcept override { rebuild(); }

    void syncState() noexcept override {
        auto w = std::static_pointer_cast<SegmentedControlWidget>(widget_);
        if (w->selected() != shown_selected_ || w->isDisabled() != shown_disabled_) {
            rebuild();
        } else {
            for (auto& e : segment_elements_) e->syncState();
        }
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseMove ||
            event.type_ == shared::InputEventType::MouseButton) {
            float mx = static_cast<float>(event.value_a_);
            float my = static_cast<float>(event.value_b_);
            for (auto& e : segment_elements_) {
                auto n = e->getRenderNode();
                auto o = n->getAbsoluteOffset();
                auto s = n->getSize();
                if (mx >= o.x_ && mx < o.x_ + s.width_ && my >= o.y_ && my < o.y_ + s.height_)
                    return e->handleEvent(event);
            }
            return false;
        }
        for (auto& e : segment_elements_) if (e->handleEvent(event)) return true;
        return false;
    }

private:
    void rebuild(bool keep = false) noexcept {
        std::vector<std::shared_ptr<Element>> had;
        had.swap(segment_elements_);
        if (!keep) {
            for (auto& e : had) e->unmount();
            had.clear();
        }
        renderNode_->clearChildren();

        auto w = std::static_pointer_cast<SegmentedControlWidget>(widget_);
        const Theme& th = ThemeManager::getInstance().getCurrentTheme();
        renderNode_->setBackgroundColor(th.surface);
        renderNode_->setBorderRadius(radius::control);

        auto self = shared_from_this();
        for (int i = 0; i < static_cast<int>(w->segments().size()); ++i) {
            const bool active = (i == w->selected());
            auto on_change = w->onChange();
            auto seg = std::make_shared<ButtonWidget>(
                w->segments()[static_cast<size_t>(i)],
                [w, on_change, i]() {
                    w->setSelected(i);
                    if (on_change) on_change(i);
                });
            seg->setFixedSize(w->segmentWidth(), 28.0f);
            seg->setDisabled(w->isDisabled());
            seg->setFontSize(textSize(TextRole::Body));
            if (active) {
                // The accent's button fill and the text made for it: white on
                // the raw accent is unreadable with Orange (2.1:1).
                seg->setBackgroundColor(th.accentFill);
                seg->setBorderRadius(radius::control);
                seg->setColor(th.onAccent);
            }   // inactive: unstyled, so it follows the theme
            const size_t at = segment_elements_.size();
            auto el = reconcile(at < had.size() ? std::exchange(had[at], nullptr) : nullptr, seg, self);
            renderNode_->addChild(el->getRenderNode());
            segment_elements_.push_back(std::move(el));
        }
        for (const auto& e : had) dropElement(e);
        shown_selected_ = w->selected();
        shown_disabled_ = w->isDisabled();
    }

    std::vector<std::shared_ptr<Element>> segment_elements_;
    int shown_selected_ = -2;
    bool shown_disabled_ = false;
    int given_;   // the choice its widget came with (take)
};

std::shared_ptr<Element> SegmentedControlWidget::createElement() noexcept {
    return std::make_shared<SegmentedControlElement>(
        std::static_pointer_cast<SegmentedControlWidget>(shared_from_this()));
}

// TableElement — a RenderFlexColumn of: a header FlexRow (sortable header cells),
// a divider, then one FlexRow per data row (sorted). Self-managed sort: a header
// tap toggles the sort column/direction on the widget and syncState rebuilds so
// the rows reorder. A data-row tap fires onRowTap with the row's ORIGINAL index.

class ButtonElement : public SingleChildElement {
public:
    explicit ButtonElement(std::shared_ptr<ButtonWidget> widget)
        : SingleChildElement(widget, std::make_shared<RenderBox>(100, 40)) {
        renderNode_->setCursor(CursorShape::Pointer);
        // Shrink-wrap to the label, centre it, and drop the shadow when the
        // button is transparent (see RenderBox::setButtonLayout).
        std::static_pointer_cast<RenderBox>(renderNode_)->setButtonLayout(true);
    }

    void syncState() noexcept override {
        // Reflect the (possibly changed) disabled state into the hover cursor
        // each frame: not-allowed when disabled, the hand otherwise.
        bool disabled = std::static_pointer_cast<ButtonWidget>(widget_)->isDisabled();
        renderNode_->setCursor(disabled ? CursorShape::NotAllowed
                                        : CursorShape::Pointer);
        renderNode_->setOpacity(disabled ? kDisabledOpacity : 1.0f);
        SingleChildElement::syncState();
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        auto button = std::static_pointer_cast<ButtonWidget>(widget_);
        if (event.type_ == shared::InputEventType::MouseMove) {
            auto pos = renderNode_->getAbsoluteOffset();
            auto size = renderNode_->getSize();
            float mx = static_cast<float>(event.value_a_);
            float my = static_cast<float>(event.value_b_);
            if (mx >= pos.x_ && mx <= pos.x_ + size.width_ && my >= pos.y_ && my <= pos.y_ + size.height_) {
                // Tactile feedback logic...
            }
        }
        // Fire once, on press (char_value_ is the real button state; value_b_ holds
        // the injected cursor position for mouse buttons).
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            // A disabled button swallows the press and fires nothing.
            if (button->isDisabled()) return true;
            // Right-click → secondary action (context menu); left/middle/touch →
            // the primary action. An un-encoded button (Unknown) is treated as
            // primary so synthetic presses still activate.
            if (XApplication::pointerButton(event) == XApplication::PointerButton::Right) {
                if (button->onSecondaryPressed()) { button->onSecondaryPressed()(); return true; }
                return false;   // no secondary handler → leave the right-click unconsumed
            }
            if (button->onPressed()) { button->onPressed()(); return true; }
        }
        return Element::handleEvent(event);
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        // Its name: given, or its label's, or all the text in it (a row of a list).
        std::string lbl = renderNode_->accessibilityLabel();
        if (lbl.empty() && child_element_) lbl = child_element_->getSemanticTree().label;
        if (lbl.empty()) {
            const std::function<void(const RenderNode&)> gather = [&](const RenderNode& n) {
                if (!n.isVisible()) return;
                if (const std::string t = n.visibleText(); !t.empty()) lbl += (lbl.empty() ? "" : ", ") + t;
                for (const auto& c : n.children()) gather(*c);
            };
            gather(*renderNode_);
        }
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "Button", .label = lbl,
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }
};

std::shared_ptr<Element> ButtonWidget::createElement() noexcept { return std::make_shared<ButtonElement>(std::static_pointer_cast<ButtonWidget>(shared_from_this())); }

// ─── CheckboxElement ──────────────────────────────────────────────────────────

class CheckboxElement : public Element {
public:
    explicit CheckboxElement(std::shared_ptr<CheckboxWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        given_ = widget->checked();
        auto node = std::make_shared<RenderCheckbox>();
        node->setChecked(widget->checked());
        renderNode_ = node;
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        auto w = std::static_pointer_cast<CheckboxWidget>(widget_);
        std::static_pointer_cast<RenderCheckbox>(renderNode_)->setChecked(w->checked());
        apply_widget_props(renderNode_, widget_);
    }
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<CheckboxWidget>(widget_), b = std::static_pointer_cast<CheckboxWidget>(next);
        if (a->hasFixedSize() && !b->hasFixedSize()) return false;   // (its own size is gone under the one given)
        const auto given = b->checked();
        if (!b->onChanged() && given == given_) b->setChecked(a->checked());   // (nobody was told: what the user chose stays)
        given_ = given;
        update(next);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }
    void syncState() noexcept override {
        bool disabled = widget_->isDisabled();
        renderNode_->setCursor(disabled ? CursorShape::NotAllowed
                                        : CursorShape::Pointer);
        renderNode_->setOpacity(disabled ? kDisabledOpacity : 1.0f);
        Element::syncState();
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            if (widget_->isDisabled()) return true;  // swallow; no toggle
            auto w = std::static_pointer_cast<CheckboxWidget>(widget_);
            w->setChecked(!w->checked());
            std::static_pointer_cast<RenderCheckbox>(renderNode_)->setChecked(w->checked());
            if (w->onChanged()) w->onChanged()(w->checked());
            return true;
        }
        return Element::handleEvent(event);
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto w   = std::static_pointer_cast<const CheckboxWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        std::string lbl = renderNode_->accessibilityLabel().empty()
                              ? "Checkbox" : renderNode_->accessibilityLabel();
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "Checkbox", .label = lbl,
            .value = w->checked() ? "checked" : "unchecked",
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }

private:
    bool given_;   // what its widget came with (take)
};

std::shared_ptr<Element> CheckboxWidget::createElement() noexcept {
    return std::make_shared<CheckboxElement>(std::static_pointer_cast<CheckboxWidget>(shared_from_this()));
}

// ─── SwitchElement ────────────────────────────────────────────────────────────

class SwitchElement : public Element {
public:
    explicit SwitchElement(std::shared_ptr<SwitchWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        given_ = widget->value();
        auto node = std::make_shared<RenderSwitch>(widget->value());
        renderNode_ = node;
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        auto w = std::static_pointer_cast<SwitchWidget>(widget_);
        std::static_pointer_cast<RenderSwitch>(renderNode_)->setValue(w->value());
        apply_widget_props(renderNode_, widget_);
    }
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<SwitchWidget>(widget_), b = std::static_pointer_cast<SwitchWidget>(next);
        if (a->hasFixedSize() && !b->hasFixedSize()) return false;   // (its own size is gone under the one given)
        const auto given = b->value();
        if (!b->onChanged() && given == given_) b->setValue(a->value());   // (nobody was told: what the user chose stays)
        given_ = given;
        update(next);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }
    void syncState() noexcept override {
        // A value set from code (saved settings, a broadcast) reaches the
        // render node; it used to keep the value it was created with.
        std::static_pointer_cast<RenderSwitch>(renderNode_)->setValue(
            std::static_pointer_cast<SwitchWidget>(widget_)->value());
        bool disabled = widget_->isDisabled();
        renderNode_->setCursor(disabled ? CursorShape::NotAllowed
                                        : CursorShape::Pointer);
        renderNode_->setOpacity(disabled ? kDisabledOpacity : 1.0f);
        Element::syncState();
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            if (widget_->isDisabled()) return true;  // swallow; no toggle
            auto w = std::static_pointer_cast<SwitchWidget>(widget_);
            w->setValue(!w->value());
            auto node = std::static_pointer_cast<RenderSwitch>(renderNode_);
            node->toggle();
            if (w->onChanged()) w->onChanged()(w->value());
            return true;
        }
        return Element::handleEvent(event);
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto w   = std::static_pointer_cast<const SwitchWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        std::string lbl = renderNode_->accessibilityLabel().empty()
                              ? "Switch" : renderNode_->accessibilityLabel();
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "Switch", .label = lbl,
            .value = w->value() ? "on" : "off",
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }

private:
    bool given_;   // what its widget came with (take)
};

std::shared_ptr<Element> SwitchWidget::createElement() noexcept {
    return std::make_shared<SwitchElement>(std::static_pointer_cast<SwitchWidget>(shared_from_this()));
}

// ─── SliderElement ────────────────────────────────────────────────────────────

class SliderElement : public Element {
public:
    explicit SliderElement(std::shared_ptr<SliderWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        given_ = widget->value();
        auto node = std::make_shared<RenderSlider>(widget->value(), widget->minVal(), widget->maxVal());
        renderNode_ = node;
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        auto w = std::static_pointer_cast<SliderWidget>(widget_);
        std::static_pointer_cast<RenderSlider>(renderNode_)->setValue(w->value());
        apply_widget_props(renderNode_, widget_);
    }
    bool take(const std::shared_ptr<Widget>& next) noexcept override {   // (its range is the node's from the start)
        const auto a = std::static_pointer_cast<SliderWidget>(widget_), b = std::static_pointer_cast<SliderWidget>(next);
        if (a->minVal() != b->minVal() || a->maxVal() != b->maxVal()) return false;
        const auto given = b->value();
        if (!b->onChanged() && given == given_) b->setValue(a->value());   // (nobody was told: what the user chose stays)
        given_ = given;
        update(next);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }
    void syncState() noexcept override {
        // A value set from code (saved settings, a broadcast) reaches the
        // render node; it used to keep the value it was created with.
        std::static_pointer_cast<RenderSlider>(renderNode_)->setValue(
            std::static_pointer_cast<SliderWidget>(widget_)->value());
        bool disabled = widget_->isDisabled();
        renderNode_->setCursor(disabled ? CursorShape::NotAllowed
                                        : CursorShape::Pointer);
        renderNode_->setOpacity(disabled ? kDisabledOpacity : 1.0f);
        Element::syncState();
    }
    // (Enter, as a click in its middle, set it to half.)
    [[nodiscard]] bool takesEnter() const noexcept override { return true; }
    // The arrows move it a twentieth, Home and End to its ends.
    bool key(const shared::InputMessage& e) {
        if (e.value_b_ == 0 || (e.modifiers_ & (2u | 4u | 8u))) return false;
        auto w = std::static_pointer_cast<SliderWidget>(widget_);
        const float step = (w->maxVal() - w->minVal()) / 20.0f, was = w->value();
        switch (e.value_a_) {
            case 105: case 108: w->setValue(was - step); break;                    // Left, Down
            case 106: case 103: w->setValue(was + step); break;                    // Right, Up
            case 102: w->setValue(w->minVal()); break;                             // Home
            case 107: w->setValue(w->maxVal()); break;                             // End
            default: return false;
        }
        const float now = w->value();
        if (now == was) return true;
        std::static_pointer_cast<RenderSlider>(renderNode_)->setValue(now);
        if (w->onChanged()) w->onChanged()(now);
        XApplication::announce(getSemanticTree().value);
        XApplication::requestFrame();
        return true;
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        auto node = std::static_pointer_cast<RenderSlider>(renderNode_);
        auto w = std::static_pointer_cast<SliderWidget>(widget_);
        if (event.type_ == shared::InputEventType::KeyPress && !widget_->isDisabled() && XApplication::getFocusedElement().get() == this) return key(event);
        if (widget_->isDisabled()) {
            // Swallow presses/drags on a disabled slider; leave it inert.
            if (event.type_ == shared::InputEventType::MouseButton) return true;
            return Element::handleEvent(event);
        }
        if (event.type_ == shared::InputEventType::MouseButton) {
            // Button state is in char_value_ (value_a_/value_b_ hold the cursor).
            if (event.char_value_ != 0) {   // press → grab the pointer for the drag
                XApplication::capturePointer(shared_from_this());
                node->startDrag();
                float local_x = static_cast<float>(event.value_a_) - renderNode_->getAbsoluteOffset().x_;
                float new_val = node->computeValue(local_x);
                node->setValue(new_val);
                w->setValue(new_val);
                if (w->onChanged()) w->onChanged()(new_val);
                return true;
            } else {                        // release → end drag, drop the capture
                node->endDrag();
                XApplication::releasePointer();
                return true;
            }
        }
        if (event.type_ == shared::InputEventType::MouseMove && node->dragging()) {
            float local_x = static_cast<float>(event.value_a_) - renderNode_->getAbsoluteOffset().x_;
            float new_val = node->computeValue(local_x);
            node->setValue(new_val);
            w->setValue(new_val);
            if (w->onChanged()) w->onChanged()(new_val);
            return true;
        }
        return Element::handleEvent(event);
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto w   = std::static_pointer_cast<const SliderWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        std::string lbl = renderNode_->accessibilityLabel().empty()
                              ? "Slider" : renderNode_->accessibilityLabel();
        // Express as percentage when range is sensible.
        std::string val;
        float range = w->maxVal() - w->minVal();
        if (range > 0.0f) {
            int pct = static_cast<int>((w->value() - w->minVal()) / range * 100.0f + 0.5f);
            val = std::to_string(pct) + "%";
        } else {
            val = std::to_string(static_cast<int>(w->value()));
        }
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "Slider", .label = lbl, .value = val,
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }

private:
    float given_;   // what its widget came with (take)
};

std::shared_ptr<Element> SliderWidget::createElement() noexcept {
    return std::make_shared<SliderElement>(std::static_pointer_cast<SliderWidget>(shared_from_this()));
}

// ─── ProgressBarElement ───────────────────────────────────────────────────────

class ProgressBarElement : public Element {
public:
    explicit ProgressBarElement(std::shared_ptr<ProgressBarWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        renderNode_ = std::make_shared<RenderProgressBar>(widget->value());
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        auto w = std::static_pointer_cast<ProgressBarWidget>(widget_);
        std::static_pointer_cast<RenderProgressBar>(renderNode_)->setValue(w->value());
        apply_widget_props(renderNode_, widget_);
    }
    bool take(const std::shared_ptr<Widget>& next) noexcept override { update(next); return true; }
    void syncState() noexcept override {
        // Progress set after mounting reaches the bar (it froze at its first value).
        std::static_pointer_cast<RenderProgressBar>(renderNode_)->setValue(
            std::static_pointer_cast<ProgressBarWidget>(widget_)->value());
        Element::syncState();
    }
    void unmount() noexcept override { parent_.reset(); }
};

std::shared_ptr<Element> ProgressBarWidget::createElement() noexcept {
    return std::make_shared<ProgressBarElement>(std::static_pointer_cast<ProgressBarWidget>(shared_from_this()));
}

// ─── RadioButtonElement ───────────────────────────────────────────────────────

class RadioButtonElement : public Element {
public:
    explicit RadioButtonElement(std::shared_ptr<RadioButtonWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        auto w = std::static_pointer_cast<RadioButtonWidget>(widget_);
        auto node = std::make_shared<RenderRadioButton>();
        node->setSelected(w->group()->selectedIndex() == w->index());
        renderNode_ = node;
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        // Subscribe to group updates
        auto w = std::static_pointer_cast<RadioButtonWidget>(widget_);
        auto node = std::static_pointer_cast<RenderRadioButton>(renderNode_);
        int my_index = w->index();
        w->group()->subscribe([node, my_index](int selected_idx) {
            node->setSelected(selected_idx == my_index);
        });
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        auto w = std::static_pointer_cast<RadioButtonWidget>(widget_);
        std::static_pointer_cast<RenderRadioButton>(renderNode_)->setSelected(
            w->group()->selectedIndex() == w->index());
        apply_widget_props(renderNode_, widget_);
    }
    // (Which is chosen is the group's: an app keeps the group, not makes one in each build.)
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<RadioButtonWidget>(widget_), b = std::static_pointer_cast<RadioButtonWidget>(next);
        if (a->group() != b->group() || a->index() != b->index() || (a->hasFixedSize() && !b->hasFixedSize())) return false;
        update(next);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }
    void syncState() noexcept override {
        // The hand, and with it a place among what Tab goes to; not while it's disabled.
        const bool disabled = widget_->isDisabled();
        renderNode_->setCursor(disabled ? CursorShape::NotAllowed : CursorShape::Pointer);
        renderNode_->setOpacity(disabled ? kDisabledOpacity : 1.0f);
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            auto w = std::static_pointer_cast<RadioButtonWidget>(widget_);
            if (w->isDisabled()) return true;
            w->group()->select(w->index());
            return true;
        }
        return Element::handleEvent(event);
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto w   = std::static_pointer_cast<const RadioButtonWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        std::string lbl = renderNode_->accessibilityLabel().empty()
                              ? "Radio button" : renderNode_->accessibilityLabel();
        bool selected = w->group() && w->group()->selectedIndex() == static_cast<int>(w->index());
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "Radio", .label = lbl,
            .value = selected ? "selected" : "unselected",
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }
};

std::shared_ptr<Element> RadioButtonWidget::createElement() noexcept {
    return std::make_shared<RadioButtonElement>(std::static_pointer_cast<RadioButtonWidget>(shared_from_this()));
}

// ─── StepperElement ─────────────────────────────────────────────────────────────
// A fixed-width RenderFlexRow laid out [− button] value [+ button] with
// SpaceBetween. A press is routed by x-zone against the control's own width
// (deterministic, like SegmentedControl/Table) rather than the buttons' own
// hit-testing: left buttonWidth px → stepDown, right buttonWidth px → stepUp.
// The value label tracks state in syncState (setText on its RenderText), so no
// subtree rebuild is needed on a step — and no element is torn down mid-click.
std::string StepperWidget::formatValue() const {
    if (formatter_) return formatter_(value_);
    char buf[32];
    if (value_ == std::floor(value_)) std::snprintf(buf, sizeof(buf), "%.0f", value_);
    else                              std::snprintf(buf, sizeof(buf), "%g",   value_);
    return buf;
}

class StepperElement : public Element {
    static constexpr float kHeight = 32.0f;
public:
    explicit StepperElement(std::shared_ptr<StepperWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        given_ = widget->value();
        renderNode_ = std::make_shared<RenderFlexRow>();
        applyOwn();
    }
    void applyOwn() noexcept {
        apply_widget_props(renderNode_, widget_);
        // Assert our geometry/alignment AFTER apply_widget_props (which would
        // otherwise reset alignment to the widget's Start defaults).
        renderNode_->setFixedSize(std::static_pointer_cast<StepperWidget>(widget_)->width(), kHeight);
        renderNode_->setCrossAxisAlignment(CrossAxisAlignment::Center);
        renderNode_->setMainAxisAlignment(MainAxisAlignment::SpaceBetween);
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto w = std::static_pointer_cast<StepperWidget>(widget_);

        auto makeBtn = [&](const char* glyph) {
            auto b = std::make_shared<ButtonWidget>(std::string(glyph));
            b->setFixedSize(w->buttonWidth(), kHeight - 4.0f);
            return b;
        };
        auto minusBtn = makeBtn("\xE2\x88\x92");          // U+2212 minus sign
        auto valueTxt = std::make_shared<TextWidget>(w->formatValue(), textSize(TextRole::Subtitle));
        auto plusBtn  = makeBtn("+");

        for (auto& cw : {std::static_pointer_cast<Widget>(minusBtn),
                         std::static_pointer_cast<Widget>(valueTxt),
                         std::static_pointer_cast<Widget>(plusBtn)}) {
            auto el = cw->createElement();
            el->mount(shared_from_this());
            renderNode_->addChild(el->getRenderNode());
            child_elements_.push_back(el);
        }
        value_text_ = valueTxt;   // (syncState says the value in it)
    }

    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        for (auto& e : child_elements_) e->unmount();
        child_elements_.clear();
        renderNode_->clearChildren();
        value_text_.reset();
        mount(parent_.lock());
    }

    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<StepperWidget>(widget_), b = std::static_pointer_cast<StepperWidget>(next);
        if (a->width() != b->width() || a->buttonWidth() != b->buttonWidth() || a->hasFixedSize() != b->hasFixedSize()) return false;
        const float given = b->value();
        if (!b->onChanged() && given == given_) b->setValue(a->value());   // (as a switch's)
        given_ = given;
        widget_ = next;
        applyOwn();
        return true;   // (syncState shows the value)
    }

    void unmount() noexcept override {
        for (auto& e : child_elements_) e->unmount();
        child_elements_.clear();
        renderNode_->clearChildren();
        value_text_.reset();
        parent_.reset();
    }

    void onThemeChanged(const Theme& theme) noexcept override {
        for (auto& e : child_elements_) e->onThemeChanged(theme);
    }

    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        auto w = std::static_pointer_cast<StepperWidget>(widget_);
        if (value_text_) value_text_->setText(w->formatValue());
        for (auto& e : child_elements_) e->syncState();
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            auto w   = std::static_pointer_cast<StepperWidget>(widget_);
            auto pos = renderNode_->getAbsoluteOffset();
            auto sz  = renderNode_->getSize();
            float lx = static_cast<float>(event.value_a_) - pos.x_;
            float ly = static_cast<float>(event.value_b_) - pos.y_;
            if (ly < 0 || ly > sz.height_ || lx < 0 || lx > sz.width_)
                return false;                           // outside the control
            if (w->isDisabled()) return true;           // (there, and not to be changed)
            const float bw = w->buttonWidth();
            bool moved = false;
            if (lx < bw)                 moved = w->stepDown();   // left zone
            else if (lx > sz.width_ - bw) moved = w->stepUp();     // right zone
            else return false;                          // middle (the value) — ignore
            if (moved && w->onChanged()) w->onChanged()(w->value());
            return true;                                // a ± zone consumed the press
        }
        return false;
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto w   = std::static_pointer_cast<StepperWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        return SemanticNode{
            .id      = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role    = w->accessibilityRole().empty() ? "Stepper" : w->accessibilityRole(),
            .label   = w->accessibilityLabel(),
            .value   = w->formatValue(),
            .focused = false,
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_,
            .children = {}
        };
    }

private:
    std::vector<std::shared_ptr<Element>> child_elements_;
    std::shared_ptr<TextWidget> value_text_;
    float given_;   // what its widget came with (take)
};

std::shared_ptr<Element> StepperWidget::createElement() noexcept {
    return std::make_shared<StepperElement>(std::static_pointer_cast<StepperWidget>(shared_from_this()));
}

// ─── SpinnerElement ─────────────────────────────────────────────────────────────
// Drives a RenderSpinner: each syncState (per frame) it advances the ring's head
// position from the wall-clock elapsed since construction. It never "finishes" —
// the scene keeps changing, so the compositor keeps it on screen. No child tree.
class SpinnerElement : public Element {
public:
    explicit SpinnerElement(std::shared_ptr<SpinnerWidget> w) {
        widget_ = std::move(w);
        auto sw = std::static_pointer_cast<SpinnerWidget>(widget_);
        const Theme& th = ThemeManager::getInstance().getCurrentTheme();
        Color c = sw->hasColor() ? sw->color() : th.accent;
        renderNode_ = std::make_shared<RenderSpinner>(sw->diameter(), sw->dotCount(), c);
        apply_widget_props(renderNode_, widget_);
        start_ = std::chrono::steady_clock::now();
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> nw) noexcept override { widget_ = std::move(nw); }
    // (It turns on from where it was.)
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<SpinnerWidget>(widget_), b = std::static_pointer_cast<SpinnerWidget>(next);
        const Color x = a->color(), y = b->color();
        if (a->diameter() != b->diameter() || a->dotCount() != b->dotCount() || a->hasColor() != b->hasColor() ||
            (a->hasColor() && (x.r != y.r || x.g != y.g || x.b != y.b || x.a != y.a))) return false;
        update(next);
        apply_widget_props(renderNode_, widget_);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }
    void onThemeChanged(const Theme& th) noexcept override {
        auto sw = std::static_pointer_cast<SpinnerWidget>(widget_);
        if (!sw->hasColor())
            std::static_pointer_cast<RenderSpinner>(renderNode_)->setColor(th.accent);
    }
    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        auto sw = std::static_pointer_cast<SpinnerWidget>(widget_);
        float elapsed = std::chrono::duration<float>(
            std::chrono::steady_clock::now() - start_).count();
        float head = std::fmod(elapsed / sw->period(), 1.0f) * static_cast<float>(sw->dotCount());
        std::static_pointer_cast<RenderSpinner>(renderNode_)->setPhase(head);
    }
private:
    std::chrono::steady_clock::time_point start_;
};

std::shared_ptr<Element> SpinnerWidget::createElement() noexcept {
    return std::make_shared<SpinnerElement>(std::static_pointer_cast<SpinnerWidget>(shared_from_this()));
}

} // namespace fbx::xkit
