// The scroll view.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

namespace fbx::xkit {

bool GrowingBar::grow(float ms) noexcept {
    const float to = pointed || held ? 1.0f : 0.0f, by = reduceMotion() ? 1.0f : ms / 100.0f;
    wide = to > wide ? std::min(to, wide + by) : std::max(to, wide - by);
    return wide != to;
}

void growBars(const std::shared_ptr<RenderNode>& node) noexcept {
    XApplication::requestFrame();
    if (!node || !node->growBarsBy(0.0f)) return;
    XApplication::addScroller([weak = std::weak_ptr(node), last = std::chrono::steady_clock::now()]() mutable {
        const auto it = weak.lock();
        if (!it) return false;
        const auto now = std::chrono::steady_clock::now();
        const bool more = it->growBarsBy(std::chrono::duration<float, std::milli>(now - std::exchange(last, now)).count());
        XApplication::requestFrame();
        return more;
    });
}

void RenderScrollView::pointAtBar(const Offset* at) noexcept {
    const bool on = at && overBar(*at);
    if (std::exchange(bar_.pointed, on) != on) growBars(shared_from_this());
}

class ScrollViewElement : public SingleChildElement {
public:
    explicit ScrollViewElement(std::shared_ptr<ScrollViewWidget> widget)
        : SingleChildElement(widget, std::make_shared<RenderScrollView>()) {
        if (const auto w = std::dynamic_pointer_cast<ScrollViewWidget>(widget_)) std::static_pointer_cast<RenderScrollView>(renderNode_)->setFills(w->fills());
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (barEvent(event)) return true;
        // Across, on a touchpad: only for what inside scrolls that way; never up or down.
        if (event.type_ == shared::InputEventType::MouseWheel && event.value_a_ != 0 && event.value_b_ == 0)
            return child_element_ && child_element_->handleEvent(event);
        // Shift+wheel is sideways: for what inside scrolls that way (a table, an
        // unwrapped text), if anything does.
        if (event.type_ == shared::InputEventType::MouseWheel && (event.modifiers_ & 1) &&
            child_element_ && child_element_->handleEvent(event)) return true;
        // Ctrl+wheel is zoom: for what inside zooms (the Browser's page), if anything does.
        if (event.type_ == shared::InputEventType::MouseWheel && (event.modifiers_ & 2) &&
            child_element_ && child_element_->handleEvent(event)) return true;
        if (event.type_ == shared::InputEventType::MouseWheel && !(event.modifiers_ & 3) && child_element_ &&
            std::static_pointer_cast<ScrollViewWidget>(widget_)->wheelInside() && child_element_->handleEvent(event)) return true;
        if (event.type_ == shared::InputEventType::MouseWheel) {
            // An impulse; it runs down by the time gone by (momentum), each frame and,
            // while something keeps the UI thread, in XApplication::breathe.
            // A notch (shared::kWheelNotch) goes kWheelTravel in all. (60 a unit went 500
            // pixels, 7500 a notch: Quick Settings' end at once.)
            velocity_y_ += static_cast<float>(event.value_b_) / shared::kWheelNotch * kWheelTravel * (1.0f - kDecay);
            glide();
            XApplication::requestFrame();
            return true;
        }
        // Forward all other events to the scrollable content.
        if (child_element_ && child_element_->handleEvent(event)) return true;
        return false;
    }

    // Where it's scrolled to is the node's, and stays.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        (void)SingleChildElement::take(next);
        std::static_pointer_cast<RenderScrollView>(renderNode_)->setFills(std::static_pointer_cast<ScrollViewWidget>(widget_)->fills());
        hookWidget();
        return true;
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        SingleChildElement::mount(parent);
        // A finger letting go of the page (TouchRouter): it glides on as after a
        // wheel's turn, from the finger's speed; 0 stops it.
        std::static_pointer_cast<RenderScrollView>(renderNode_)->setFlinger(
            [weak = weak_from_this()](float velocity) {
                auto self = std::static_pointer_cast<ScrollViewElement>(weak.lock());
                return self && self->fling(velocity);
            });
        hookWidget();
    }
    void hookWidget() noexcept {
        const std::weak_ptr<RenderScrollView> node = std::static_pointer_cast<RenderScrollView>(renderNode_);
        std::static_pointer_cast<ScrollViewWidget>(widget_)->setScrollHooks(
            [node] { const auto n = node.lock(); return n ? std::max(0.0f, n->maxScroll() - n->getScrollY()) : 0.0f; },
            [node] { const auto n = node.lock(); return n ? n->getScrollY() : 0.0f; },
            [node] { if (const auto n = node.lock()) { n->setScrollY(0.0f); XApplication::requestFrame(); } });
    }

    void syncState() noexcept override {
        (void)advance();
        SingleChildElement::syncState();
    }

    // True if it was gliding.
    bool fling(float velocity) noexcept {
        const bool was = moving_ && velocity_y_ != 0.0f;
        velocity_y_ = reduceMotion() ? 0.0f : velocity;   // reduce motion: a let-go page stays put
        if (velocity != 0.0f) glide();
        XApplication::requestFrame();
        return was;
    }

private:
    void glide() noexcept {
        if (moving_) return;
        moving_ = true;
        last_ = std::chrono::steady_clock::now() - std::chrono::milliseconds(16);
        XApplication::addScroller([weak = weak_from_this()] {
            auto self = std::static_pointer_cast<ScrollViewElement>(weak.lock());
            return self && self->advance();
        });
    }

    // The scroll bar: a press on the thumb drags it, on the track above or
    // below it moves a page that way. True if it was the bar's.
    bool barEvent(const shared::InputMessage& event) noexcept {
        auto node = std::static_pointer_cast<RenderScrollView>(renderNode_);
        const Offset o = node->getAbsoluteOffset();
        const float lx = static_cast<float>(event.value_a_) - o.x_;
        const float ly = static_cast<float>(event.value_b_) - o.y_;
        if (event.type_ == shared::InputEventType::MouseMove && dragging_) {
            node->setThumbTop(ly - grab_);
            XApplication::requestFrame();
            return true;
        }
        if (event.type_ != shared::InputEventType::MouseButton) return false;
        if (event.char_value_ == 0) {                       // up
            if (!dragging_) return false;
            dragging_ = false;
            node->setBarActive(false);
            growBars(node);
            XApplication::requestFrame();
            return true;
        }
        RenderScrollView::Thumb t;
        if ((event.modifiers_ >> 16) != 272u || !node->thumb(t) || !node->overBar({lx, ly}))
            return false;
        velocity_y_ = 0.0f;                                  // a wheel's glide stops
        if (ly >= t.y && ly <= t.y + t.h) {
            dragging_ = true;
            grab_ = ly - t.y;
            node->setBarActive(true);
            growBars(node);
            XApplication::capturePointer(shared_from_this());
        } else {
            (void)scrollByKey(*node, ly < t.y ? 104 : 109);  // Page Up / Page Down
        }
        XApplication::requestFrame();
        return true;
    }

    // True while it's still moving.
    bool advance() noexcept {
        if (!moving_) return false;
        const auto now = std::chrono::steady_clock::now();
        // In frames of a sixtieth; a long stop doesn't throw it far.
        const float frames = std::min(std::chrono::duration<float>(now - last_).count() * 60.0f, 6.0f);
        last_ = now;
        auto scroll_node = std::static_pointer_cast<RenderScrollView>(renderNode_);
        if (reduceMotion()) {
            // Reduce motion: all the way at once (as far as the glide would have gone).
            scroll_node->setScrollY(scroll_node->getScrollY() + velocity_y_ / (1.0f - kDecay));
            scroll_node->applyScroll();
            velocity_y_ = 0.0f;
            moving_ = false;
            XApplication::requestFrame();
            return false;
        }
        // (The sum of what each frame would have moved it.)
        const float left = std::pow(kDecay, frames);
        scroll_node->setScrollY(scroll_node->getScrollY() + velocity_y_ * (1.0f - left) / (1.0f - kDecay));
        scroll_node->applyScroll();
        velocity_y_ *= left;
        if (std::abs(velocity_y_) < 0.5f || scroll_node->atEnd(velocity_y_)) {
            velocity_y_ = 0.0f;
            moving_ = false;
            XApplication::requestFrame();   // the last of it drawn
            return false;
        }
        XApplication::requestFrame();
        return true;
    }

    bool moving_ = false;
    std::chrono::steady_clock::time_point last_{};
    static constexpr float kDecay = 0.88f;
    static constexpr float kWheelTravel = 120.0f;   // pixels a notch of the wheel scrolls
    bool dragging_ = false;
    float grab_ = 0.0f;   // where on the thumb it was taken
    float velocity_y_{0.0f};
};

std::shared_ptr<Element> ScrollViewWidget::createElement() noexcept { return std::make_shared<ScrollViewElement>(std::static_pointer_cast<ScrollViewWidget>(shared_from_this())); }

} // namespace fbx::xkit
