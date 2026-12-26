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
// On the UI's thread only: from another, XApplication::post.
#pragma once

#include "xkit/application.h"
#include "xkit/widget.h"
#include <memory>
#include <utility>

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

private:
    friend class ComponentElement;
    bool dirty_{true};
};

}  // namespace fbx::xkit
