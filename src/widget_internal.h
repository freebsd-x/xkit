// What the widget files (src/widget*.cc) share. Not installed: private to xkit.
#pragma once

#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include "xkit/text_edit.h"
#include "xkit/overlay.h"
#include "xkit/application.h"
#include "xkit/clipboard.h"
#include "xrender/image_decoder.h"
#include "shared/ime_text.h"
#include "shared/text_replace.h"
#include <iostream>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <unistd.h>
#include <climits>
#include <unordered_map>
#include <array>
#include <optional>
#include <utility>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <fcntl.h>
#if defined(__FreeBSD__)
#include <sys/sysctl.h>
#include "shared/icons.h"
#endif

namespace fbx::xkit {

// Alpha multiplier applied to a disabled control's whole subtree so it reads as
// inactive (paired with the not-allowed cursor and swallowed input).
inline constexpr float kDisabledOpacity = 0.45f;

// How far a turn of the wheel goes across (positive: to the right): a touchpad's own, or a
// wheel's with Shift. 0: it isn't across, or isn't a wheel.
inline int32_t turnedAcross(const shared::InputMessage& e) noexcept {
    if (e.type_ != shared::InputEventType::MouseWheel) return 0;
    return e.value_a_ != 0 ? e.value_a_ : (e.modifiers_ & 1u) ? e.value_b_ : 0;
}

// The user's text replacements (Settings → Text Replacement). In widget.cc.
const std::vector<shared::textreplace::Entry>& textReplacements();
// An image's path, looked for beside the program too. In widget.cc.
std::string resolve_asset_path(const std::string& path);
// A widget's look and layout properties, put on its node. In widget.cc.
void apply_widget_props(std::shared_ptr<RenderNode> node, std::shared_ptr<Widget> widget);

// What's on the screen as `old`, for `next` at its place (component.cc): `old` itself if it can
// go on as it, else a new element, mounted, and `old` dropped. Its node is for the caller to put
// in its own. Either may be null.
std::shared_ptr<Element> reconcile(std::shared_ptr<Element> old, const std::shared_ptr<Widget>& next,
                                   const std::shared_ptr<Element>& parent) noexcept;
// Whether `next` is of the type and key of what `e` was made from.
bool sameKind(const Element& e, const Widget& next) noexcept;
// Unmounted, the focus and the pointer not left with it.
void dropElement(const std::shared_ptr<Element>& e) noexcept;

// Keys, and what an input method makes of them, for a field that isn't on screen: with nothing
// chosen the first field hears them, and one chosen may have been hidden since (Start's field
// opened the search with what was typed while a permission question was up).
inline bool keyForHidden(const shared::InputMessage& e, const std::shared_ptr<RenderNode>& node) noexcept {
    using T = shared::InputEventType;
    if (e.type_ != T::KeyPress && e.type_ != T::ImePreedit && e.type_ != T::ImeCommit) return false;
    for (auto n = node; n; n = n->parent()) if (!n->isVisible()) return true;
    return false;
}

// Where the keyboard is, for it to be put back there (application.cc): the ring round it too.
struct KeyboardPlace { std::weak_ptr<Element> at; bool ring = false; };
KeyboardPlace keyboardPlace() noexcept;
// What a widget in the window is drawn by, or null.
std::shared_ptr<RenderNode> nodeOf(const std::shared_ptr<Widget>& widget) noexcept;
void leaveKeyboard() noexcept;                       // nothing has it
void backToKeyboard(const KeyboardPlace& place) noexcept;
// A key while a menu is up, for the row it's on, lit as under the pointer: true if it was the
// menu's. Nothing behind it hears those (what has the keyboard keeps it, for after).
bool menuKey(const shared::InputMessage& in, const RenderNode& root) noexcept;
// Whether `node` is in the tree under `root`, and nothing it's in is hidden. (One taken out still
// knows what it was in.)
bool isShownIn(const RenderNode& root, std::shared_ptr<RenderNode> node) noexcept;

class SingleChildElement : public Element {
public:
    SingleChildElement(std::shared_ptr<Widget> widget, std::shared_ptr<RenderNode> node) {
        widget_ = std::move(widget);
        renderNode_ = std::move(node);
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        
        std::shared_ptr<Widget> child_widget = nullptr;
        if (auto container = std::dynamic_pointer_cast<ContainerWidget>(widget_)) child_widget = container->child();
        else if (auto scroll = std::dynamic_pointer_cast<ScrollViewWidget>(widget_)) child_widget = scroll->child();
        else if (auto button = std::dynamic_pointer_cast<ButtonWidget>(widget_)) child_widget = button->child();
        // These two were missing: their content was never mounted (Maps' map,
        // ImageViewer's image and anything draggable rendered nothing).
        else if (auto gesture = std::dynamic_pointer_cast<GestureDetectorWidget>(widget_)) child_widget = gesture->child();
        else if (auto drag = std::dynamic_pointer_cast<DragSourceWidget>(widget_)) child_widget = drag->child();

        hidden_child_.reset();
        if (child_widget && child_widget->isVisible()) mountChild(child_widget);
        else hidden_child_ = child_widget;
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        if (child_element_) child_element_->unmount();
        mount(parent_.lock());
    }
    void unmount() noexcept override { if (child_element_) child_element_->unmount(); renderNode_->clearChildren(); parent_.reset(); }
    // (Those derived from it hold their state in themselves and read the widget as they need it;
    // the ones that don't say so in a take() of their own.)
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        widget_ = next;
        apply_widget_props(renderNode_, widget_);
        const auto child = childOf(*widget_);
        hidden_child_.reset();
        if (!child_element_ && child && !child->isVisible()) { hidden_child_ = child; return true; }   // (as mount does)
        child_element_ = reconcile(std::move(child_element_), child, shared_from_this());
        renderNode_->clearChildren();
        if (child_element_) renderNode_->addChild(child_element_->getRenderNode());
        return true;
    }

    void onThemeChanged(const Theme& theme) noexcept override {
        if (child_element_) child_element_->onThemeChanged(theme);
    }
    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        // As containers of many do: a button or box given another colour, padding or size
        // while it's on screen kept those it was mounted with.
        apply_widget_props(renderNode_, widget_);
        // Hidden when this was mounted, and shown since: it never appeared (the taskbar's
        // buttons of open windows).
        if (hidden_child_ && hidden_child_->isVisible()) mountChild(std::exchange(hidden_child_, nullptr));
        if (child_element_) child_element_->syncState();
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (child_element_ && child_element_->handleEvent(event)) return true;
        return false;
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        SemanticNode node = Element::getSemanticTree();
        if (child_element_) {
            node.children.push_back(child_element_->getSemanticTree());
        }
        return node;
    }

protected:
    std::shared_ptr<Element> child_element_;

private:
    static std::shared_ptr<Widget> childOf(const Widget& w) noexcept {
        if (const auto* c = dynamic_cast<const ContainerWidget*>(&w)) return c->child();
        if (const auto* c = dynamic_cast<const ScrollViewWidget*>(&w)) return c->child();
        if (const auto* c = dynamic_cast<const ButtonWidget*>(&w)) return c->child();
        if (const auto* c = dynamic_cast<const GestureDetectorWidget*>(&w)) return c->child();
        if (const auto* c = dynamic_cast<const DragSourceWidget*>(&w)) return c->child();
        if (const auto* c = dynamic_cast<const FlexibleWidget*>(&w)) return c->child();
        return nullptr;
    }
    void mountChild(const std::shared_ptr<Widget>& child) noexcept {
        child_element_ = child->createElement();
        child_element_->mount(shared_from_this());
        renderNode_->addChild(child_element_->getRenderNode());
    }
    std::shared_ptr<Widget> hidden_child_;   // not mounted yet
};

} // namespace fbx::xkit
