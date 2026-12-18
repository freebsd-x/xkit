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

// The user's text replacements (Settings → Text Replacement). In widget.cc.
const std::vector<shared::textreplace::Entry>& textReplacements();
// An image's path, looked for beside the program too. In widget.cc.
std::string resolve_asset_path(const std::string& path);
// A widget's look and layout properties, put on its node. In widget.cc.
void apply_widget_props(std::shared_ptr<RenderNode> node, std::shared_ptr<Widget> widget);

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
    void mountChild(const std::shared_ptr<Widget>& child) noexcept {
        child_element_ = child->createElement();
        child_element_->mount(shared_from_this());
        renderNode_->addChild(child_element_->getRenderNode());
    }
    std::shared_ptr<Widget> hidden_child_;   // not mounted yet
};

} // namespace fbx::xkit
