// A component's element (xkit/component.h), and how what's on the screen takes a new tree.
#include "widget_internal.h"
#include "xkit/component.h"

#include <algorithm>
#include <typeinfo>

namespace fbx::xkit {

namespace {

// Whether `e` (the focused element, the one with the pointer) is in `top`, or is it.
bool within(const std::shared_ptr<Element>& e, const Element& top) {
    if (!e) return false;
    const auto end = top.getRenderNode();
    for (auto n = e->getRenderNode(); n; n = n->parent())
        if (n == end) return true;
    return false;
}

// The component whose build() is running.
Component* g_building = nullptr;

}  // namespace

void ValueReaders::read() const {
    if (!g_building) return;
    const auto who = g_building->weak_from_this();
    std::erase_if(readers_, [](const auto& r) { return r.expired(); });
    if (std::none_of(readers_.begin(), readers_.end(), [&](const auto& r) { return !r.owner_before(who) && !who.owner_before(r); }))
        readers_.push_back(who);
}
void ValueReaders::changed() const {
    // (Each reads it again when it's built, if it still does.)
    for (const auto& r : std::exchange(readers_, {}))
        if (const auto w = r.lock()) static_cast<Component&>(*w).rebuild();
}

// Off the screen: the keyboard and the pointer aren't left with it.
void dropElement(const std::shared_ptr<Element>& e) noexcept {
    if (!e) return;
    if (within(XApplication::getPointerCapture(), *e)) XApplication::releasePointer();
    if (within(XApplication::getFocusedElement(), *e)) XApplication::requestFocus(nullptr);
    e->unmount();
}

bool sameKind(const Element& e, const Widget& next) noexcept {
    const auto now = e.sourceWidget();
    if (!now) return false;
    const Widget& w = *now;
    return typeid(w) == typeid(next) && w.key() == next.key();
}

std::shared_ptr<Element> reconcile(std::shared_ptr<Element> old, const std::shared_ptr<Widget>& next,
                                   const std::shared_ptr<Element>& parent) noexcept {
    if (old && next && old->sourceWidget() == next) return old;   // (kept by the app: its own to change)
    if (old && next && sameKind(*old, *next)) {
        const auto was = old->sourceWidget();
        // What apply_widget_props only ever sets, taken off again. (A pointer's shape can't be:
        // the element's own is gone under it.)
        const bool shape = was->cursor() != CursorShape::Inherit && next->cursor() == CursorShape::Inherit;
        if (!shape && old->take(next)) {
            if (was->hasBackground() && !next->hasBackground()) old->getRenderNode()->clearBackground();
            if (was->hasFixedSize() && !next->hasFixedSize()) old->getRenderNode()->clearFixedSize();
            return old;
        }
    }
    dropElement(old);
    if (!next) return nullptr;
    auto e = next->createElement();
    if (e) e->mount(parent);
    return e;
}

// The box round what build() returned: as large as it is, and no more to see than the
// component's own background, if it has one.
class ComponentElement : public Element {
public:
    explicit ComponentElement(std::shared_ptr<Component> component) : component_(std::move(component)) {
        widget_ = component_;
        renderNode_ = std::make_shared<RenderBox>(0, 0);
        apply_widget_props(renderNode_, widget_);
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        build();
    }
    void update(std::shared_ptr<Widget> next) noexcept override {
        if (take(next)) return;
        dropElement(std::exchange(child_, nullptr));
        renderNode_->clearChildren();
        component_ = std::static_pointer_cast<Component>(next);
        widget_ = std::move(next);
        apply_widget_props(renderNode_, widget_);
        build();
    }
    // The one with the state goes on; the parent's children are the new ones (sourceWidget).
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        if (!component_->takeInputs(static_cast<Component&>(*next))) return false;
        widget_ = next;
        component_->dirty_ = true;
        apply_widget_props(renderNode_, widget_);
        return true;
    }
    void unmount() noexcept override {
        if (child_) child_->unmount();
        child_.reset();
        renderNode_->clearChildren();
        parent_.reset();
    }
    // (build() may have read the theme's colours.)
    void onThemeChanged(const Theme& theme) noexcept override {
        component_->dirty_ = true;
        if (child_) child_->onThemeChanged(theme);
    }
    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        apply_widget_props(renderNode_, widget_);
        if (component_->dirty_) build();
        if (child_) child_->syncState();
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        return child_ && child_->handleEvent(event);
    }
    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        SemanticNode node = Element::getSemanticTree();
        if (child_) node.children.push_back(child_->getSemanticTree());
        return node;
    }

private:
    void build() noexcept {
        component_->dirty_ = false;   // (first: a change made meanwhile isn't lost)
        Component* const outer = std::exchange(g_building, component_.get());
        const auto next = component_->build();
        g_building = outer;
        child_ = reconcile(std::move(child_), next, shared_from_this());
        renderNode_->clearChildren();
        if (child_) renderNode_->addChild(child_->getRenderNode());
    }

    std::shared_ptr<Component> component_;   // the one whose state it is
    std::shared_ptr<Element> child_;
};

std::shared_ptr<Element> Component::createElement() noexcept {
    return std::make_shared<ComponentElement>(std::static_pointer_cast<Component>(shared_from_this()));
}

}  // namespace fbx::xkit
