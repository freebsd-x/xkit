// Pointer work: drag source, gesture detector, drawing surface.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

namespace fbx::xkit {

// ─── DragSourceWidget ─────────────────────────────────────────────────────────

class DragSourceElement : public SingleChildElement {
    bool  watching_{false};      // user pressed; watching for drag threshold
    float press_x_{0};
    float press_y_{0};
    shared::InputMessage press_{};   // the press, held back until it's known to be a click
    static constexpr float kDragThreshold = 8.0f;
public:
    explicit DragSourceElement(std::shared_ptr<DragSourceWidget> w)
        : SingleChildElement(w, std::make_shared<RenderBox>(0, 0)) {
        // Open hand while hovering; the compositor swaps to the closed fist
        // (grabbing) for the duration of an active drag.
        renderNode_->setCursor(CursorShape::Grab);
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        auto widget = std::static_pointer_cast<DragSourceWidget>(widget_);
        auto pos  = renderNode_->getAbsoluteOffset();
        auto size = renderNode_->getSize();

        if (event.type_ == shared::InputEventType::MouseButton) {
            if (event.char_value_ != 0) {  // press
                float mx = static_cast<float>(event.value_a_);
                float my = static_cast<float>(event.value_b_);
                bool in_bounds = mx >= pos.x_ && mx <= pos.x_ + size.width_ &&
                                 my >= pos.y_ && my <= pos.y_ + size.height_;
                const auto button = XApplication::pointerButton(event);
                if (in_bounds && button != XApplication::PointerButton::Right &&
                    button != XApplication::PointerButton::Middle) {
                    press_x_  = mx;
                    press_y_  = my;
                    press_    = event;
                    watching_ = true;
                    // Consume the press so the child doesn't act until we know
                    // whether this becomes a drag.
                    return true;
                }
                watching_ = false;
            } else if (watching_) {  // let go without a drag: a click, which the child gets now
                watching_ = false;
                // (What the click does may replace the child, and this.)
                const auto child = child_element_;
                const shared::InputMessage press = press_;
                const bool took = child && child->handleEvent(press);
                return (child && child->handleEvent(event)) || took;
            }
        }

        if (event.type_ == shared::InputEventType::MouseMove && watching_) {
            float mx = static_cast<float>(event.value_a_);
            float my = static_cast<float>(event.value_b_);
            float dx = mx - press_x_;
            float dy = my - press_y_;
            if (dx * dx + dy * dy > kDragThreshold * kDragThreshold) {
                watching_ = false;
                const auto& provider = widget->dataProvider();
                if (provider) {
                    XApplication::startDrag(widget->mimeType(), provider());
                }
                return true;
            }
        }

        // Below drag threshold: forward to child (tap / normal interaction).
        return child_element_ ? child_element_->handleEvent(event) : false;
    }
};

std::shared_ptr<Element> DragSourceWidget::createElement() noexcept {
    return std::make_shared<DragSourceElement>(
        std::static_pointer_cast<DragSourceWidget>(shared_from_this()));
}

// ─── GestureDetectorElement ───────────────────────────────────────────────────

class GestureDetectorElement : public SingleChildElement {
    // A finger (slot 0) or the mouse's left button, down: a tap, until it's moved.
    bool  pressed_{false}, panning_{false};
    float press_x_{0}, press_y_{0};
    float last_x_{0}, last_y_{0};
    float pinched_{1.0f};   // how far the pinch has gone
    static constexpr float kPanThreshold = 8.0f;

    void press(const shared::InputMessage& ev) noexcept {
        press_x_ = last_x_ = static_cast<float>(ev.value_a_);
        press_y_ = last_y_ = static_cast<float>(ev.value_b_);
        pressed_ = true;
        panning_ = false;
    }
    void move(const shared::InputMessage& ev) {
        const float x = static_cast<float>(ev.value_a_), y = static_cast<float>(ev.value_b_);
        if (!panning_ && std::hypot(x - press_x_, y - press_y_) <= kPanThreshold) return;
        panning_ = true;
        const float dx = x - last_x_, dy = y - last_y_;
        last_x_ = x;
        last_y_ = y;
        const auto w = std::static_pointer_cast<GestureDetectorWidget>(widget_);
        if (w->onPan() && (dx != 0 || dy != 0)) w->onPan()(dx, dy);
    }
    void release() {
        const bool tapped = !panning_;
        pressed_ = panning_ = false;
        const auto w = std::static_pointer_cast<GestureDetectorWidget>(widget_);
        const Offset at = renderNode_->getAbsoluteOffset();
        if (tapped && w->onTap()) w->onTap()(press_x_ - at.x_, press_y_ - at.y_);
    }

public:
    explicit GestureDetectorElement(std::shared_ptr<GestureDetectorWidget> w)
        : SingleChildElement(w, std::make_shared<RenderBox>(0, 0)) {
        if (w->onPan()) renderNode_->setCursor(CursorShape::Grab);
    }
    // (The open hand is for one that pans, given as it's made.)
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto pans = [](const std::shared_ptr<Widget>& w) { return static_cast<bool>(std::static_pointer_cast<GestureDetectorWidget>(w)->onPan()); };
        return pans(widget_) == pans(next) && SingleChildElement::take(next);
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& ev) noexcept override {
        auto w = std::static_pointer_cast<GestureDetectorWidget>(widget_);
        switch (ev.type_) {
        // ── Pinch (compositor-synthesised): its scale is since it began ──────
        case shared::InputEventType::GesturePinchBegin:
        case shared::InputEventType::GesturePinchEnd:
            pinched_ = 1.0f;
            return true;
        case shared::InputEventType::GesturePinchUpdate: {
            const float scale = static_cast<float>(ev.modifiers_) / 1000.0f;
            if (scale <= 0) return true;
            const float by = scale / std::exchange(pinched_, scale);
            if (w->onPinch()) w->onPinch()(by, static_cast<float>(ev.value_a_) / 100.0f, static_cast<float>(ev.value_b_) / 100.0f);
            return true;
        }

        // ── One finger: tap / pan (slot 0 only) ──────────────────────────────
        case shared::InputEventType::TouchDown:
            if (ev.modifiers_ != 0) break;
            press(ev);
            return true;
        case shared::InputEventType::TouchMove:
            if (ev.modifiers_ != 0 || !pressed_) break;
            move(ev);
            return true;
        case shared::InputEventType::TouchUp:
            if (ev.modifiers_ != 0 || !pressed_) break;
            release();
            return true;

        // ── The mouse: what's inside first (a button there) ──────────────────
        case shared::InputEventType::MouseButton:
            if (ev.char_value_ == 0 && pressed_) {
                release();
                return true;   // (the capture goes by itself)
            }
            if (child_element_ && child_element_->handleEvent(ev)) return true;
            if (ev.char_value_ == 0 || (ev.modifiers_ >> 16) != 272 || (!w->onTap() && !w->onPan())) return false;
            press(ev);
            XApplication::capturePointer(shared_from_this());
            return true;
        case shared::InputEventType::MouseMove:
            if (!pressed_) break;
            move(ev);
            return true;
        case shared::InputEventType::MouseWheel: {
            if (child_element_ && child_element_->handleEvent(ev)) return true;
            if (!w->onWheel() || ev.value_b_ == 0) return false;
            float x = 0, y = 0;
            XApplication::cursorPosition(x, y);
            const Offset at = renderNode_->getAbsoluteOffset();
            w->onWheel()(static_cast<float>(ev.value_b_), x - at.x_, y - at.y_);
            return true;
        }
        default: break;
        }
        // All other events fall through to the child.
        return child_element_ ? child_element_->handleEvent(ev) : false;
    }
};

std::shared_ptr<Element> GestureDetectorWidget::createElement() noexcept {
    return std::make_shared<GestureDetectorElement>(
        std::static_pointer_cast<GestureDetectorWidget>(shared_from_this()));
}

// ─── DrawingSurfaceElement ────────────────────────────────────────────────────

class DrawingSurfaceElement : public Element {
    bool stylus_down_{false};
    bool finger_down_{false};
public:
    explicit DrawingSurfaceElement(std::shared_ptr<DrawingSurfaceWidget> w) {
        widget_     = std::static_pointer_cast<Widget>(w);
        renderNode_ = std::make_shared<RenderBox>(0, 0);
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> p) noexcept override {
        parent_ = p; renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> nw) noexcept override { widget_ = std::move(nw); }
    void unmount() noexcept override { parent_.reset(); }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& ev) noexcept override {
        auto w = std::static_pointer_cast<DrawingSurfaceWidget>(widget_);

        // ── Stylus ───────────────────────────────────────────────────────────
        if (ev.type_ == shared::InputEventType::StylusDown ||
            ev.type_ == shared::InputEventType::StylusMove) {
            stylus_down_ = true;
            if (w->onStroke()) {
                float x    = static_cast<float>(ev.value_a_);
                float y    = static_cast<float>(ev.value_b_);
                float prs  = static_cast<float>(ev.modifiers_) / 65535.0f;
                // Decode packed tilt: high-16 = tilt_x*10, low-16 = tilt_y*10
                int16_t raw_tx = static_cast<int16_t>((ev.char_value_ >> 16) & 0xFFFF);
                int16_t raw_ty = static_cast<int16_t>(ev.char_value_ & 0xFFFF);
                float tilt_x = static_cast<float>(raw_tx) / 10.0f;
                float tilt_y = static_cast<float>(raw_ty) / 10.0f;
                w->onStroke()(x, y, prs, tilt_x, tilt_y);
            }
            return true;
        }
        if (ev.type_ == shared::InputEventType::StylusUp) {
            stylus_down_ = false;
            if (w->onLift()) w->onLift()();
            return true;
        }

        // ── Finger drawing (slot 0 only; stylus takes priority) ──────────────
        if (!stylus_down_) {
            if (ev.type_ == shared::InputEventType::TouchDown && ev.modifiers_ == 0) {
                finger_down_ = true;
                if (w->onStroke())
                    w->onStroke()(static_cast<float>(ev.value_a_),
                                  static_cast<float>(ev.value_b_),
                                  0.5f, 0.0f, 0.0f);
                return true;
            }
            if (ev.type_ == shared::InputEventType::TouchMove && ev.modifiers_ == 0 && finger_down_) {
                if (w->onStroke())
                    w->onStroke()(static_cast<float>(ev.value_a_),
                                  static_cast<float>(ev.value_b_),
                                  0.5f, 0.0f, 0.0f);
                return true;
            }
            if (ev.type_ == shared::InputEventType::TouchUp && ev.modifiers_ == 0 && finger_down_) {
                finger_down_ = false;
                if (w->onLift()) w->onLift()();
                return true;
            }
        }

        return false;
    }
};

std::shared_ptr<Element> DrawingSurfaceWidget::createElement() noexcept {
    return std::make_shared<DrawingSurfaceElement>(
        std::static_pointer_cast<DrawingSurfaceWidget>(shared_from_this()));
}

} // namespace fbx::xkit
