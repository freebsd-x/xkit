#pragma once
// One finger on a touchscreen, for widgets made for the mouse.
//
// A widget that handles touch itself (a gesture detector, a drawing surface)
// gets the finger's events as they are. Otherwise:
//   - a tap (lifted without moving) is a click there;
//   - a drag over something scrollable, mostly up or down, scrolls it with the
//     finger, and when the finger lets go it glides on at the finger's speed;
//   - any other drag is a mouse drag (a slider, the scroll bar).
// A touch on a page that's still gliding only stops it: no click.
//
// It is given the events and says what to do through its hooks, so it can be
// tried without a window.
#include "xkit/render_node.h"
#include "shared/protocol.h"
#include <cmath>
#include <functional>
#include <memory>

namespace fbx::xkit {

class TouchRouter {
public:
    struct Hooks {
        // A touch event to the widgets as it is; true if one took it.
        std::function<bool(const shared::InputMessage&)> raw;
        // A mouse event (MouseMove, or MouseButton with the button in modifiers_'s
        // high bits and up/down in char_value_), as the app hands them on.
        std::function<void(const shared::InputMessage&)> pointer;
        // The scroll view under a point of the window, with anything to scroll.
        std::function<RenderScrollView*(Offset)> scrollAt;
        // Something on the screen moved.
        std::function<void()> changed;
    };

    static constexpr float kSlop = 10.0f;            // pixels before a touch is a drag
    static constexpr double kVelocityWindowMs = 100.0;

    explicit TouchRouter(Hooks hooks) : h_(std::move(hooks)) {}

    // A touch event; now_ms from a steady clock. Only the first finger (slot 0)
    // is a tap, drag or scroll: other fingers' events go to the widgets as they are.
    void handle(const shared::InputMessage& ev, double now_ms) {
        using T = shared::InputEventType;
        if (ev.modifiers_ != 0) { (void)h_.raw(ev); return; }
        const Offset at{static_cast<float>(ev.value_a_), static_cast<float>(ev.value_b_)};
        switch (ev.type_) {
            case T::TouchDown: down(ev, at, now_ms); break;
            case T::TouchMove: move(ev, at, now_ms); break;
            case T::TouchUp:   up(ev, now_ms); break;
            default: break;
        }
    }

    [[nodiscard]] bool scrolling() const noexcept { return mode_ == Mode::Scroll; }

private:
    enum class Mode { Idle, Raw, Pending, Scroll, Drag };

    void down(const shared::InputMessage& ev, Offset at, double now) {
        if (h_.raw(ev)) { mode_ = Mode::Raw; return; }
        mode_ = Mode::Pending;
        start_ = last_ = at;
        stopped_glide_ = false;
        view_.reset();
        if (RenderScrollView* v = h_.scrollAt ? h_.scrollAt(at) : nullptr) {
            view_ = std::static_pointer_cast<RenderScrollView>(v->shared_from_this());
            stopped_glide_ = v->fling(0.0f);
        }
        sample(at.y_, now, true);
    }

    void move(const shared::InputMessage& ev, Offset at, double now) {
        switch (mode_) {
            case Mode::Raw: (void)h_.raw(ev); return;
            case Mode::Idle: return;
            case Mode::Pending: {
                const float dx = at.x_ - start_.x_, dy = at.y_ - start_.y_;
                if (std::hypot(dx, dy) < kSlop) return;
                if (view_.lock() && std::abs(dy) >= std::abs(dx)) {
                    mode_ = Mode::Scroll;
                    anchor_y_ = at.y_;            // from here on: no jump of the slop
                    anchor_scroll_ = view_.lock()->getScrollY();
                } else {
                    mode_ = Mode::Drag;
                    pointer(shared::InputEventType::MouseMove, start_, 0);
                    pointer(shared::InputEventType::MouseButton, start_, 1);
                }
                [[fallthrough]];
            }
            case Mode::Scroll:
            case Mode::Drag:
                break;
        }
        last_ = at;
        sample(at.y_, now, false);
        if (mode_ == Mode::Drag) {
            pointer(shared::InputEventType::MouseMove, at, 0);
        } else if (auto v = view_.lock()) {
            v->setScrollY(anchor_scroll_ - (at.y_ - anchor_y_));
            v->applyScroll();
            if (h_.changed) h_.changed();
        }
    }

    void up(const shared::InputMessage& ev, double now) {
        const Mode was = std::exchange(mode_, Mode::Idle);
        switch (was) {
            case Mode::Raw: (void)h_.raw(ev); break;
            case Mode::Pending:
                if (!stopped_glide_) {
                    pointer(shared::InputEventType::MouseMove, start_, 0);
                    pointer(shared::InputEventType::MouseButton, start_, 1);
                    pointer(shared::InputEventType::MouseButton, start_, 0);
                }
                break;
            case Mode::Drag:
                pointer(shared::InputEventType::MouseButton, last_, 0);
                break;
            case Mode::Scroll:
                if (auto v = view_.lock()) {
                    // The finger's speed over its last moments, in pixels a frame;
                    // the page goes the other way.
                    const float per_frame = velocity(now) * (1000.0f / 60.0f);
                    if (std::abs(per_frame) >= 1.0f) (void)v->fling(-per_frame);
                    if (h_.changed) h_.changed();
                }
                break;
            case Mode::Idle: break;
        }
        view_.reset();
    }

    void pointer(shared::InputEventType type, Offset at, int pressed) {
        shared::InputMessage m{};
        m.type_ = type;
        m.value_a_ = static_cast<int32_t>(at.x_);
        m.value_b_ = static_cast<int32_t>(at.y_);
        if (type == shared::InputEventType::MouseButton) {
            m.char_value_ = static_cast<uint32_t>(pressed);
            m.modifiers_ = 272u << 16;              // the left button
        }
        h_.pointer(m);
    }

    // Where the finger was lately, for its speed when it lets go.
    void sample(float y, double now, bool first) {
        if (first) n_ = 0;
        samples_[n_ % kSamples] = {y, now};
        ++n_;
    }
    // Pixels a millisecond, down positive, over the last kVelocityWindowMs.
    float velocity(double now) const {
        if (n_ < 2) return 0.0f;
        const Sample& last = samples_[(n_ - 1) % kSamples];
        if (now - last.t > kVelocityWindowMs) return 0.0f;   // it stopped before letting go
        const Sample* first = &last;
        for (unsigned i = 2; i <= n_ && i <= kSamples; ++i) {
            const Sample& s = samples_[(n_ - i) % kSamples];
            if (last.t - s.t > kVelocityWindowMs) break;
            first = &s;
        }
        const double dt = last.t - first->t;
        return dt > 0 ? static_cast<float>((last.y - first->y) / dt) : 0.0f;
    }

    struct Sample { float y; double t; };
    static constexpr unsigned kSamples = 8;

    Hooks h_;
    Mode mode_ = Mode::Idle;
    Offset start_{}, last_{};
    std::weak_ptr<RenderScrollView> view_;
    bool stopped_glide_ = false;
    float anchor_y_ = 0.0f, anchor_scroll_ = 0.0f;
    Sample samples_[kSamples]{};
    unsigned n_ = 0;
};

} // namespace fbx::xkit
