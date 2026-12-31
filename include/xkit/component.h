// A part of the screen described from its state: build() says what it is now, and setState()
// changes the state and has it said again before the next frame.
//
//     class Counter : public Component {
//         int n_{0};
//         std::shared_ptr<Widget> build() override {
//             return std::make_shared<ButtonWidget>(std::to_string(n_), [this] { setState([this] { ++n_; }); });
//         }
//     };
//
// What build() returns is new each time; what's on the screen is kept and takes it: an element
// goes on as the one at its place in the new tree if they are of the same type and key
// (Widget::setKey), with its focus, its caret and half-typed text, how far it's scrolled. So:
//  - Children that come, go or change places among others of their type need keys: without one
//    a field is known by its place, and what was typed in it would be the next one's. A child
//    that's there only sometimes is best left as nullptr when it isn't: the others keep places.
//  - A text field keeps what was typed until build() gives it another text than it gave it
//    before. That can't empty one it has only ever given "": keep the widget itself in a member
//    (below) and setText("") on it, and the keyboard stays there too.
//  - What has a value (a switch, checkbox, slider, stepper, menu, date, segments, a section
//    that opens) shows what build() gives it if it has a callback: put what it tells in the
//    state, or it goes back at the next build() (as it should when a change was refused).
//    Without one it keeps what the user chose. Radio buttons' group is the app's to keep.
//  - A table's order and row stay until build() gives others than before; a list's picks do too,
//    its rows known by their names, wherever they move.
//  - A video, a drawing surface, a canvas (CanvasWidget) and a picture the app draws start
//    afresh at each build(), and a canvas draws everything again: keep the widget in a member.
//  - A widget kept in a member and returned again is left as it is.
// State can also be in Values (below): changing one is enough, without setState().
// On the UI's thread only: from another, XApplication::post.
//
// What's called later (a download's answer, a thread's result, a timer) may come when this
// component is gone, and a lambda that captured `this` is then a crash. Don't give `[this]` to
// anything that outlives the screen: wrap it. whileHere(fn) is fn while this component is
// there and nothing after; fromAnywhere(fn) is the same and may be called on any thread (fn
// itself runs on the UI's).
//
//     fetch(url, whileHere([this](Answer a) { answer_ = std::move(a); }));
//     std::thread([done = fromAnywhere([this](Found f) { found_ = std::move(f); })] { done(search()); }).detach();
//
// A control's own callback (a button's, a field's) needs none of this: it goes with the screen.
#pragma once

#include "xkit/application.h"
#include "xkit/widget.h"
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace fbx::xkit {

class Component : public Widget {
public:
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept final;

    // Say it again before the next frame (setState, for a change already made).
    void rebuild() noexcept {
        dirty_ = true;
        XApplication::requestFrame();
    }

protected:
    // What's on the screen for the state as it is; nullptr for nothing. It only reads the
    // state: a setState in it would have it said again every frame.
    [[nodiscard]] virtual std::shared_ptr<Widget> build() = 0;

    // Another component's build() made this one anew, `next`, at its place: take from it what it
    // was given (its constructor's arguments, its callbacks) and return true, and this one goes
    // on with its state (setState on it, not on `next`, which is never on the screen). False, as here: `next` takes its place and starts afresh.
    [[nodiscard]] virtual bool takeInputs(Component& next) { (void)next; return false; }

    template <class Change>
    void setState(Change&& change) {
        std::forward<Change>(change)();
        rebuild();
    }

    // `fn` for as long as this component is there: called after that, it does nothing (and
    // what it would have returned isn't: it returns nothing). To be called on the UI's thread.
    template <class Fn>
    [[nodiscard]] auto whileHere(Fn&& fn) const {
        return [here = std::weak_ptr<void>(here_), fn = std::forward<Fn>(fn)](auto&&... with) mutable {
            if (const auto still = here.lock()) fn(std::forward<decltype(with)>(with)...);
        };
    }
    // The same, to be called on any thread: `fn` runs on the UI's (XApplication::post), with
    // copies of what it was called with, if this component is still there then.
    template <class Fn>
    [[nodiscard]] auto fromAnywhere(Fn&& fn) const {
        return [run = std::make_shared<decltype(whileHere(std::forward<Fn>(fn)))>(whileHere(std::forward<Fn>(fn)))](auto&&... with) {
            XApplication::post([run, ... kept = std::decay_t<decltype(with)>(std::forward<decltype(with)>(with))]() mutable { (*run)(std::move(kept)...); });
        };
    }

private:
    friend class ComponentElement;
    bool dirty_{true};
    std::shared_ptr<void> here_ = std::make_shared<char>();   // gone with it: what whileHere() asks
};

// The components that read a value while they said their screen.
class ValueReaders {
public:
    void read() const;      // by the one whose build() is running, if one is
    void changed() const;   // they're said again before the next frame

private:
    mutable std::vector<std::weak_ptr<Widget>> readers_;
};

// A piece of state that has the screen said again by itself: whichever components read it in
// their build() are built again when it changes, and no others.
//
//     class Counter : public Component {
//         Value<int> n_ = 0;
//         std::shared_ptr<Widget> build() override {
//             return Button(std::to_string(n_), [this] { ++n_; });
//         }
//     };
//
// It can be a member, or in something several components share (a std::shared_ptr<Model>).
// Reading it anywhere else is only reading. A number or a text set to what it was is no change.
// What it holds is changed whole, or in place with change(): notes_.change([&](auto& n) { n.push_back(…); }).
// As with setState(), don't change in build() what it reads.
template <class T>
class Value {
public:
    Value() = default;
    Value(T first) : value_(std::move(first)) {}
    Value(const Value&) = delete;              // (its readers are its own: copy what's in it, get())
    Value& operator=(const Value&) = delete;

    [[nodiscard]] const T& get() const { readers_.read(); return value_; }
    operator const T&() const { return get(); }
    const T* operator->() const { return &get(); }

    void set(T next) {
        if constexpr (std::is_scalar_v<T> || std::is_same_v<T, std::string>)
            if (next == value_) return;
        value_ = std::move(next);
        readers_.changed();
    }
    Value& operator=(T next) { set(std::move(next)); return *this; }

    template <class Change>
    void change(Change&& how) {
        std::forward<Change>(how)(value_);
        readers_.changed();
    }
    Value& operator++() requires std::is_arithmetic_v<T> { set(static_cast<T>(value_ + 1)); return *this; }
    Value& operator--() requires std::is_arithmetic_v<T> { set(static_cast<T>(value_ - 1)); return *this; }
    Value& operator+=(const T& more) { change([&](T& v) { v += more; }); return *this; }
    Value& operator-=(const T& less) { change([&](T& v) { v -= less; }); return *this; }

private:
    T value_{};
    ValueReaders readers_;
};

}  // namespace fbx::xkit
