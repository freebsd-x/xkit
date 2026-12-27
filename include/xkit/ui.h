// xkit/ui.h: a short way to write what's on the screen, as Flutter's is.
//
//     using namespace fbx::xkit::ui;
//
//     std::shared_ptr<Widget> build() override {
//         return Column{
//             Text("Hello, " + name_, TextRole::Title),
//             Row{ Field(name_, [this](const std::string& t) { setState([&] { name_ = t; }); }).grow(),
//                  Button("Clear", [this] { setState([this] { name_.clear(); }); }).enabled(!name_.empty()) }.gap(8),
//             when(name_.empty(), Text("Type your name", TextRole::Caption)),
//             each(friends_, [](const std::string& f) { return Text(f).key(f); }),
//         }.padding(16).gap(12);
//     }
//
// Each of these makes the same widget as before (Column a FlexColumn, Text a TextWidget) and
// is one wherever a std::shared_ptr<Widget> is asked for, so it mixes with trees written
// the long way and with every widget that has no short name here: wrap those with ui::of().
// Best in a Component's build() (xkit/component.h), which says the screen again from its
// state; the toolkit keeps what's shown by each widget's type and key.
#pragma once

#include "xkit/theme.h"
#include "xkit/widget.h"

#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fbx::xkit::ui {

// A widget being described: the widget itself, with what every widget can be told written
// after it (.padding(16).grow()). W is its real type, reached with -> for the rest.
template <class W>
class Node {
public:
    explicit Node(std::shared_ptr<W> widget) noexcept : w_(std::move(widget)) {}

    operator std::shared_ptr<Widget>() const noexcept { return w_; }   // NOLINT(google-explicit-constructor): that's the point
    operator std::shared_ptr<W>() const noexcept requires(!std::same_as<W, Widget>) { return w_; }   // NOLINT(google-explicit-constructor)
    [[nodiscard]] const std::shared_ptr<W>& widget() const noexcept { return w_; }
    W* operator->() const noexcept { return w_.get(); }

    // Space inside its edges; between its children (a column's, a row's).
    Node& padding(float all) & noexcept { w_->setPadding(all); return *this; }
    Node&& padding(float all) && noexcept { w_->setPadding(all); return std::move(*this); }
    Node& gap(float between) & noexcept { w_->setGap(between); return *this; }
    Node&& gap(float between) && noexcept { w_->setGap(between); return std::move(*this); }
    Node& margin(float all) & noexcept { w_->setMarginAll(all); return *this; }
    Node&& margin(float all) && noexcept { w_->setMarginAll(all); return std::move(*this); }
    // Takes the room that's left in its row or column (shared by `share` among those that do).
    Node& grow(float share = 1) & noexcept { w_->setFlexGrow(share); return *this; }
    Node&& grow(float share = 1) && noexcept { w_->setFlexGrow(share); return std::move(*this); }
    Node& size(float width, float height) & noexcept { w_->setFixedSize(width, height); return *this; }
    Node&& size(float width, float height) && noexcept { w_->setFixedSize(width, height); return std::move(*this); }
    // Where a row's or column's children go along it, and across it.
    Node& main(MainAxisAlignment a) & noexcept { w_->setMainAxisAlignment(a); return *this; }
    Node&& main(MainAxisAlignment a) && noexcept { w_->setMainAxisAlignment(a); return std::move(*this); }
    Node& cross(CrossAxisAlignment a) & noexcept { w_->setCrossAxisAlignment(a); return *this; }
    Node&& cross(CrossAxisAlignment a) && noexcept { w_->setCrossAxisAlignment(a); return std::move(*this); }
    // What tells it from others of its type among its parent's children, when they come,
    // go or change places: with it, it keeps its focus, caret and scroll position.
    Node& key(std::string k) & noexcept { w_->setKey(std::move(k)); return *this; }
    Node&& key(std::string k) && noexcept { w_->setKey(std::move(k)); return std::move(*this); }
    Node& enabled(bool on) & noexcept { w_->setEnabled(on); return *this; }
    Node&& enabled(bool on) && noexcept { w_->setEnabled(on); return std::move(*this); }
    Node& visible(bool on) & noexcept { w_->setVisibility(on); return *this; }
    Node&& visible(bool on) && noexcept { w_->setVisibility(on); return std::move(*this); }
    // What a screen reader says for it.
    Node& label(std::string says) & noexcept { w_->setAccessibilityLabel(std::move(says)); return *this; }
    Node&& label(std::string says) && noexcept { w_->setAccessibilityLabel(std::move(says)); return std::move(*this); }
    // Anything else the widget can be told: .with([](auto& w) { w.setPlaceholder("Name"); })
    template <class Tell>
    Node& with(Tell&& tell) & { tell(*w_); return *this; }
    template <class Tell>
    Node&& with(Tell&& tell) && { tell(*w_); return std::move(*this); }

private:
    std::shared_ptr<W> w_;
};

// Any widget, to write the same things after it: of(std::make_shared<TableWidget>(…)).grow()
template <class W>
[[nodiscard]] Node<W> of(std::shared_ptr<W> widget) noexcept { return Node<W>(std::move(widget)); }

// What stands in a Column's or Row's braces: a widget, none (when() that didn't hold, a
// nullptr), or several (each()).
class Child {
public:
    template <class W>
    Child(const Node<W>& node) { items_.push_back(node); }                    // NOLINT(google-explicit-constructor)
    template <class W>
        requires std::derived_from<W, Widget>
    Child(std::shared_ptr<W> widget) { items_.push_back(std::move(widget)); }   // NOLINT(google-explicit-constructor)
    Child(std::nullptr_t) { items_.push_back(nullptr); }                      // NOLINT(google-explicit-constructor): its place is kept
    Child(std::vector<std::shared_ptr<Widget>> several) noexcept : items_(std::move(several)) {}   // NOLINT(google-explicit-constructor)
    [[nodiscard]] const std::vector<std::shared_ptr<Widget>>& items() const noexcept { return items_; }

private:
    std::vector<std::shared_ptr<Widget>> items_;
};

[[nodiscard]] inline std::vector<std::shared_ptr<Widget>> flat(std::initializer_list<Child> children) {
    std::vector<std::shared_ptr<Widget>> out;
    for (const Child& c : children) out.insert(out.end(), c.items().begin(), c.items().end());
    return out;
}

// `child` if `holds`, else nothing there: its place is kept, so those after it stay the same ones.
template <class C>
[[nodiscard]] Child when(bool holds, C&& child) { return holds ? Child(std::forward<C>(child)) : Child(nullptr); }

// A child for each of `things`: each(notes_, [](const Note& n) { return Text(n.title).key(n.id); })
// Give each a key; what comes after them in the same column needs one too when their number changes.
template <class Range, class Make>
[[nodiscard]] Child each(const Range& things, Make&& make) {
    std::vector<std::shared_ptr<Widget>> out;
    for (const auto& thing : things) {
        const Child made(make(thing));                   // (named: it must outlive the loop over it)
        out.insert(out.end(), made.items().begin(), made.items().end());
    }
    return Child(std::move(out));
}

// ── Laying out ──

struct Column : Node<FlexColumn> {
    Column(std::initializer_list<Child> children = {}) : Node(std::make_shared<FlexColumn>(flat(children))) {}
};
struct Row : Node<FlexRow> {
    Row(std::initializer_list<Child> children = {}) : Node(std::make_shared<FlexRow>(flat(children))) {}
};
// One over another, the last on top.
struct Stack : Node<StackWidget> {
    Stack(std::initializer_list<Child> children) : Node(std::make_shared<StackWidget>(flat(children))) {}
};
// Scrolls what's too long to show.
template <class C>
[[nodiscard]] Node<ScrollViewWidget> Scroll(C&& child) { return of(std::make_shared<ScrollViewWidget>(std::shared_ptr<Widget>(std::forward<C>(child)))); }
// Empty room of a size; Fill(): as much as is left, pushing what follows to the end.
[[nodiscard]] inline Node<Spacer> Space(float width, float height) { return of(std::make_shared<Spacer>(width, height)); }
[[nodiscard]] inline Node<Spacer> Fill() { return of(std::make_shared<Spacer>(0.0f, 0.0f, true)); }

// ── Showing and asking ──

[[nodiscard]] inline Node<TextWidget> Text(std::string text, TextRole role = TextRole::Body) {
    return of(std::make_shared<TextWidget>(std::move(text), role));
}
[[nodiscard]] inline Node<ButtonWidget> Button(std::string label, std::function<void()> pressed = nullptr) {
    return of(std::make_shared<ButtonWidget>(std::move(label), std::move(pressed)));
}
// A button that shows something else than a word: Button(Row{ icon, Text("Open") }, open)
template <class C>
    requires(!std::convertible_to<C, std::string>)
[[nodiscard]] Node<ButtonWidget> Button(C&& shows, std::function<void()> pressed = nullptr) {
    return of(std::make_shared<ButtonWidget>(std::shared_ptr<Widget>(std::forward<C>(shows)), std::move(pressed)));
}
// A line to type in: it shows `text`, and tells each change.
[[nodiscard]] inline Node<TextInputWidget> Field(std::string text, std::function<void(const std::string&)> changed = nullptr) {
    auto w = std::make_shared<TextInputWidget>(std::move(text));
    if (changed) w->setOnChanged(std::move(changed));
    return of(std::move(w));
}
[[nodiscard]] inline Node<SwitchWidget> Switch(bool on, std::function<void(bool)> changed = nullptr) {
    return of(std::make_shared<SwitchWidget>(on, std::move(changed)));
}
[[nodiscard]] inline Node<CheckboxWidget> Checkbox(bool checked, std::function<void(bool)> changed = nullptr) {
    return of(std::make_shared<CheckboxWidget>(checked, std::move(changed)));
}
[[nodiscard]] inline Node<SliderWidget> Slider(float value, float least, float most, std::function<void(float)> changed = nullptr) {
    return of(std::make_shared<SliderWidget>(value, least, most, std::move(changed)));
}
[[nodiscard]] inline Node<ImageWidget> Image(std::string path) { return of(std::make_shared<ImageWidget>(std::move(path))); }

}  // namespace fbx::xkit::ui
