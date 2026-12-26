// The widgets' base: an element's state, the layout containers (column, row,
// wrap, tabs, stack, adaptive, flexible, spacer) and helpers the rest share.
// The other widgets are in widget_*.cc.
#include "widget_internal.h"
#include "xkit/translator.h"

namespace fbx::xkit {

namespace {

// The folder holding the text replacements file, opened before the sandbox
// starts (application.cc): inside it a path can't be opened, and every
// sandboxed app had silently gone without the user's replacements.
int g_text_replace_dir = -1;

} // namespace

// The user's text replacements (Settings → Text Replacement), re-read when the
// file changes; stat'd at most once a second since this runs per keystroke.
const std::vector<shared::textreplace::Entry>& textReplacements() {
    static std::vector<shared::textreplace::Entry> entries;
    static time_t mtime = -1;
    static auto last_check = std::chrono::steady_clock::time_point{};
    auto now = std::chrono::steady_clock::now();
    if (now - last_check < std::chrono::seconds(1)) return entries;
    last_check = now;
    const char* home = std::getenv("HOME");
    if (!home) return entries;
    const std::string path = shared::textreplace::filePath(home);
    // Through the folder handle when there is one, by path otherwise.
    const int base = g_text_replace_dir >= 0 ? g_text_replace_dir : AT_FDCWD;
    const std::string name = g_text_replace_dir >= 0 ? path.substr(path.rfind('/') + 1) : path;
    struct stat st{};
    if (::fstatat(base, name.c_str(), &st, 0) != 0) { entries.clear(); mtime = -1; return entries; }
    if (st.st_mtime == mtime) return entries;
    mtime = st.st_mtime;
    std::string body;
    if (const int fd = ::openat(base, name.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
        char b[4096];
        ssize_t n;
        while ((n = ::read(fd, b, sizeof(b))) > 0) body.append(b, static_cast<size_t>(n));
        ::close(fd);
    }
    entries = shared::textreplace::parse(body);
    return entries;
}

namespace {

// Directory containing the running executable, or "" if it can't be resolved.
// Mirrors engine.cc's helper so asset lookups don't depend on the cwd — the
// compositor spawns clients with cwd=out/, but a client's own resources live in
// the source tree relative to the build dir, not the cwd.
std::string executable_dir() {
#if defined(__FreeBSD__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    char buf[PATH_MAX];
    size_t len = sizeof(buf);
    if (sysctl(mib, 4, buf, &len, nullptr, 0) == 0 && len > 0) {
        std::string p(buf);
        auto slash = p.find_last_of('/');
        if (slash != std::string::npos) return p.substr(0, slash);
    }
#elif defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::string p(buf);
        auto slash = p.find_last_of('/');
        if (slash != std::string::npos) return p.substr(0, slash);
    }
#endif
    return {};
}

} // namespace

// Resolve an image asset path. Absolute paths and cwd-relative paths that
// already exist are returned unchanged; a relative path that doesn't resolve
// from the cwd is retried against the executable's directory and its parents,
// so bundled resources (e.g. "core/shell/Resources/...") load whether the
// client is launched from the build dir, the source root, or spawned by the
// compositor with an arbitrary cwd. Falls back to the original string so a
// genuinely-missing file still produces the same decode failure as before.
std::string resolve_asset_path(const std::string& path) {
    if (path.empty() || path[0] == '/') return path;          // absolute
    if (access(path.c_str(), R_OK) == 0) return path;         // cwd-relative hit
    const std::string exe = executable_dir();
    if (!exe.empty()) {
        for (const char* prefix : {"/", "/../", "/../../"}) {
            std::string cand = exe + prefix + path;
            if (access(cand.c_str(), R_OK) == 0) return cand;
        }
    }
    return path;
}

void Element::syncState() noexcept {
    if (renderNode_ && widget_) {
        renderNode_->setVisibility(widget_->isVisible());
    }
}

void apply_widget_props(std::shared_ptr<RenderNode> node, std::shared_ptr<Widget> widget) {
    if (widget->hasBackground()) {
        if (widget->backgroundRole() != ThemeRole::None)
            node->setBackgroundRole(widget->backgroundRole(), widget->backgroundRoleAlpha());
        else
            node->setBackgroundColor(widget->backgroundColor());
    }
    node->setBorderRadius(widget->borderRadius());
    node->setRaised(widget->raised());
    node->setPadding(widget->padding());
    if (widget->hasFixedSize()) node->setFixedSize(widget->fixedWidth(), widget->fixedHeight());
    node->setAlignment(widget->alignment());
    node->setStackAnchor(widget->stackAnchor());
    node->setMinTouchSize(widget->minTouchSize());
    node->setKeepColors(widget->keepColors());

    // Flex container properties
    node->setGap(widget->gap());
    node->setMainAxisAlignment(widget->mainAxisAlignment());
    node->setCrossAxisAlignment(widget->crossAxisAlignment());

    // Flex child properties
    node->setFlexGrow(widget->flexGrow());
    node->setFlexShrink(widget->flexShrink());
    node->setFlexBasis(widget->flexBasis());

    // Margin
    node->setMargin(widget->marginTop(), widget->marginRight(),
                    widget->marginBottom(), widget->marginLeft());

    // Accessibility
    node->setAccessibilityLabel(widget->accessibilityLabel());
    node->setAccessibilityRole(widget->accessibilityRole());

    // A widget-level cursor override wins only when explicitly set; otherwise
    // leave whatever the element chose (e.g. TextInput's Text, Button's Pointer).
    if (widget->cursor() != CursorShape::Inherit) node->setCursor(widget->cursor());
}

class MultiChildElement : public Element {
public:
    MultiChildElement(std::shared_ptr<Widget> widget, std::shared_ptr<RenderNode> node) {
        widget_ = std::move(widget);
        renderNode_ = std::move(node);
        apply_widget_props(renderNode_, widget_);
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        
        std::vector<std::shared_ptr<Widget>> children;
        if (auto flex = std::dynamic_pointer_cast<FlexColumn>(widget_)) children = flex->children();
        else if (auto flexR = std::dynamic_pointer_cast<FlexRow>(widget_)) children = flexR->children();
        else if (auto wrap = std::dynamic_pointer_cast<WrapRowWidget>(widget_)) children = wrap->children();
        else if (auto stack = std::dynamic_pointer_cast<StackWidget>(widget_)) children = stack->children();
        else if (auto adapt = std::dynamic_pointer_cast<AdaptiveWidget>(widget_)) children = adapt->children();

        for (const auto& child_widget : children) {
            // Skip null children — containers commonly hold conditional entries
            // (e.g. `cond ? widget : nullptr`); dereferencing one here would
            // crash the whole app during mount.
            if (!child_widget) continue;
            auto child_element = child_widget->createElement();
            if (!child_element) continue;
            child_element->mount(shared_from_this());
            children_elements_.push_back(child_element);
            renderNode_->addChild(child_element->getRenderNode());
        }
    }

    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        unmount();
        mount(parent_.lock());
    }

    // Its children go on as those of `next`: by key wherever they are, the others by place.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto was = childrenOf(*widget_), now = childrenOf(*next);
        // Each old child where it was among its siblings, those left out (null) counted: with
        // as many as before, one that has come or gone moves none of the others.
        std::unordered_map<const Widget*, std::shared_ptr<Element>> by_widget;
        for (const auto& e : children_elements_) by_widget.emplace(e->sourceWidget().get(), e);
        std::vector<std::shared_ptr<Element>> old(was.size());
        std::unordered_map<std::string, std::shared_ptr<Element>> by_key;
        for (size_t i = 0; i < was.size(); ++i) {
            const auto it = was[i] ? by_widget.find(was[i].get()) : by_widget.end();
            if (it == by_widget.end()) continue;
            if (was[i]->key().empty()) old[i] = it->second;
            else by_key.emplace(was[i]->key(), it->second);   // (a key twice: the second is new)
        }
        // Which old one each new one may go on from: the same widget, then the key, then the
        // place, from the front and, with more or fewer than before, from the back too.
        std::vector<std::shared_ptr<Element>> from(now.size());
        std::unordered_map<const Element*, bool> used;
        const auto use = [&](size_t i, const std::shared_ptr<Element>& e) {
            if (e && used.emplace(e.get(), true).second) from[i] = e;
        };
        for (size_t i = 0; i < now.size(); ++i) {
            if (!now[i]) continue;
            if (const auto it = by_widget.find(now[i].get()); it != by_widget.end()) use(i, it->second);
            else if (!now[i]->key().empty()) { if (const auto k = by_key.find(now[i]->key()); k != by_key.end()) use(i, k->second); }
        }
        const auto fits = [&](size_t o, size_t n) { return old[o] && now[n] && !from[n] && !used.contains(old[o].get()) && sameKind(*old[o], *now[n]); };
        if (was.size() == now.size()) {
            for (size_t i = 0; i < now.size(); ++i) if (fits(i, i)) use(i, old[i]);
        } else {
            const size_t both = std::min(was.size(), now.size());
            size_t front = 0;
            for (; front < both && fits(front, front); ++front) use(front, old[front]);
            for (size_t back = 1; back + front <= both && fits(was.size() - back, now.size() - back); ++back) use(now.size() - back, old[was.size() - back]);
        }
        widget_ = next;
        applyOwn();
        std::vector<std::shared_ptr<Element>> had;
        had.swap(children_elements_);
        for (const auto& e : had) if (!used.contains(e.get())) dropElement(e);
        renderNode_->clearChildren();
        for (size_t i = 0; i < now.size(); ++i) {
            if (!now[i]) continue;
            auto e = reconcile(std::move(from[i]), now[i], shared_from_this());
            if (!e) continue;
            renderNode_->addChild(e->getRenderNode());
            children_elements_.push_back(std::move(e));
        }
        return true;
    }

    void unmount() noexcept override {
        for (auto& child : children_elements_) child->unmount();
        children_elements_.clear();
        renderNode_->clearChildren();
        parent_.reset();
    }

    void onThemeChanged(const Theme& theme) noexcept override {
        for (auto& child : children_elements_) child->onThemeChanged(theme);
    }

    void syncState() noexcept override {
        renderNode_->setVisibility(widget_->isVisible());
        apply_widget_props(renderNode_, widget_);

        // Gather current widget children for reconciliation
        std::vector<std::shared_ptr<Widget>> raw;
        if (auto flex = std::dynamic_pointer_cast<FlexColumn>(widget_))        raw = flex->children();
        else if (auto flexR = std::dynamic_pointer_cast<FlexRow>(widget_))     raw = flexR->children();
        else if (auto wrap  = std::dynamic_pointer_cast<WrapRowWidget>(widget_)) raw = wrap->children();
        else if (auto stack = std::dynamic_pointer_cast<StackWidget>(widget_)) raw = stack->children();
        else if (auto adapt = std::dynamic_pointer_cast<AdaptiveWidget>(widget_)) raw = adapt->children();

        // Drop null children so the comparison matches mount(), which skips them.
        // A stored null (e.g. a forward-declared widget slot never back-filled)
        // would otherwise make the size differ from children_elements_ on every
        // frame, forcing a full remount each frame and re-decoding every image.
        std::vector<std::shared_ptr<Widget>> new_children;
        new_children.reserve(raw.size());
        for (auto& w : raw) if (w) new_children.push_back(w);

        // Fast path: identical widget instances in the same positions — just
        // recurse. This is the steady state for a retained widget tree.
        bool same = new_children.size() == children_elements_.size();
        for (size_t i = 0; same && i < new_children.size(); ++i)
            if (children_elements_[i]->sourceWidget() != new_children[i]) same = false;
        if (same) {
            // A stack's hidden layers (the shell's closed popups) are brought up to
            // date when they're shown, not every frame until then.
            const bool stacked = std::dynamic_pointer_cast<StackWidget>(widget_) != nullptr;
            for (size_t i = 0; i < new_children.size(); ++i) {
                const auto& child = children_elements_[i];
                if (stacked && !new_children[i]->isVisible() && !child->getRenderNode()->isVisible()) continue;
                child->syncState();
            }
            return;
        }

        // Reconcile by widget identity: reuse the existing element for any
        // widget instance that is still present, create elements only for new
        // widgets, and unmount the ones that disappeared. Unaffected siblings
        // (and their decoded images) survive a child-list change instead of the
        // whole container being rebuilt.
        std::unordered_map<Widget*, std::shared_ptr<Element>> existing;
        existing.reserve(children_elements_.size());
        for (auto& e : children_elements_) existing.emplace(e->sourceWidget().get(), e);

        auto self = shared_from_this();
        std::vector<std::shared_ptr<Element>> rebuilt;
        rebuilt.reserve(new_children.size());
        renderNode_->clearChildren();
        for (const auto& cw : new_children) {
            std::shared_ptr<Element> ce;
            if (auto it = existing.find(cw.get()); it != existing.end()) {
                ce = it->second;
                existing.erase(it);
                ce->syncState();
            } else {
                ce = cw->createElement();
                if (!ce) continue;
                ce->mount(self);
            }
            rebuilt.push_back(ce);
            renderNode_->addChild(ce->getRenderNode());
        }
        for (auto& [ptr, e] : existing) e->unmount();
        children_elements_ = std::move(rebuilt);
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        // Spatial hit-test for mouse events: only forward to the child under the
        // cursor. Topmost first (last painted), and never a hidden child: in a
        // stack, a lower layer or a hidden popup at the same spot used to take
        // the click meant for the visible one on top. (Rows/columns don't
        // overlap, so the order changes nothing there.)
        if (event.type_ == shared::InputEventType::MouseMove ||
            event.type_ == shared::InputEventType::MouseButton) {
            float mx = static_cast<float>(event.value_a_);
            float my = static_cast<float>(event.value_b_);
            for (auto it = children_elements_.rbegin(); it != children_elements_.rend(); ++it) {
                auto& child = *it;
                auto node = child->getRenderNode();
                if (!node->isVisible()) continue;
                auto off  = node->getAbsoluteOffset();
                auto sz   = node->getSize();
                if (mx >= off.x_ && mx < off.x_ + sz.width_ &&
                    my >= off.y_ && my < off.y_ + sz.height_) {
                    if (child->handleEvent(event)) return true;
                }
            }
            return false;
        }
        // A wheel event's values are its amount, so where it is comes from the pointer:
        // it goes to what's under it, and not to whichever sibling takes it first.
        if (event.type_ == shared::InputEventType::MouseWheel) {
            float mx = 0, my = 0;
            XApplication::cursorPosition(mx, my);
            for (auto it = children_elements_.rbegin(); it != children_elements_.rend(); ++it) {
                auto node = (*it)->getRenderNode();
                if (!node->isVisible()) continue;
                auto off = node->getAbsoluteOffset();
                auto sz = node->getSize();
                if (mx >= off.x_ && mx < off.x_ + sz.width_ && my >= off.y_ && my < off.y_ + sz.height_ && (*it)->handleEvent(event)) return true;
            }
            return false;
        }
        // Non-mouse events (keys, etc.) fan out to all children.
        for (auto& child : children_elements_) {
            if (child->handleEvent(event)) return true;
        }
        return false;
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        SemanticNode node = Element::getSemanticTree();
        if (node.role == "Container" || node.role.empty()) node.role = "Container";
        for (const auto& child : children_elements_) {
            node.children.push_back(child->getSemanticTree());
        }
        return node;
    }

private:
    static std::vector<std::shared_ptr<Widget>> childrenOf(const Widget& w) {
        if (const auto* c = dynamic_cast<const FlexColumn*>(&w)) return c->children();
        if (const auto* c = dynamic_cast<const FlexRow*>(&w)) return c->children();
        if (const auto* c = dynamic_cast<const WrapRowWidget*>(&w)) return c->children();
        if (const auto* c = dynamic_cast<const StackWidget*>(&w)) return c->children();
        if (const auto* c = dynamic_cast<const AdaptiveWidget*>(&w)) return c->children();
        return {};
    }
    // Its properties, and what createElement gives the node of its own.
    void applyOwn() noexcept {
        apply_widget_props(renderNode_, widget_);
        if (const auto* w = dynamic_cast<const WrapRowWidget*>(widget_.get())) std::static_pointer_cast<RenderWrapRow>(renderNode_)->setCentred(w->centred());
        if (const auto* a = dynamic_cast<const AdaptiveWidget*>(widget_.get())) std::static_pointer_cast<RenderAdaptive>(renderNode_)->setMinWidths(a->minWidths());
    }
    std::vector<std::shared_ptr<Element>> children_elements_;
};

std::shared_ptr<Element> ContainerWidget::createElement() noexcept { return std::make_shared<SingleChildElement>(shared_from_this(), std::make_shared<RenderBox>(0, 0)); }
std::shared_ptr<Element> FlexColumn::createElement() noexcept { return std::make_shared<MultiChildElement>(shared_from_this(), std::make_shared<RenderFlexColumn>()); }
std::shared_ptr<Element> FlexRow::createElement() noexcept { return std::make_shared<MultiChildElement>(shared_from_this(), std::make_shared<RenderFlexRow>()); }
std::shared_ptr<Element> WrapRowWidget::createElement() noexcept {
    auto node = std::make_shared<RenderWrapRow>();
    node->setCentred(centred_);
    return std::make_shared<MultiChildElement>(shared_from_this(), node);
}

// TabBarWidget composes a FlexRow of tab headers and delegates to it, so the
// strip inherits FlexRow's layout + the buttons' rendering/hit-testing. The
// active header gets a raised surface background + accent-coloured label.
std::shared_ptr<Element> TabBarWidget::createElement() noexcept {
    const Theme& th = ThemeManager::getInstance().getCurrentTheme();
    auto row = std::make_shared<FlexRow>();
    row->setGap(2.0f);
    row->setCrossAxisAlignment(CrossAxisAlignment::Center);

    for (int i = 0; i < static_cast<int>(titles_.size()); ++i) {
        const bool is_active = (i == active_);

        auto label = std::make_shared<ButtonWidget>(
            titles_[i], [cb = on_select_, i]() { if (cb) cb(i); });
        label->setFontSize(textSize(TextRole::Body));
        label->setColor(is_active ? th.accent : th.text);
        label->setAccessibilityRole("Tab");
        label->setAccessibilityLabel(titles_[i]);

        std::vector<std::shared_ptr<Widget>> parts{label};
        if (closable_) {
            auto close = std::make_shared<ButtonWidget>(
                std::string("×"), [cb = on_close_, i]() { if (cb) cb(i); });  // ×
            close->setFontSize(textSize(TextRole::Body));
            close->setAccessibilityLabel(tr("Close tab"));
            parts.push_back(std::move(close));
        }

        auto header = std::make_shared<FlexRow>(std::move(parts));
        header->setGap(4.0f);
        header->setPadding(6.0f);
        header->setBorderRadius(radius::control);
        header->setCrossAxisAlignment(CrossAxisAlignment::Center);
        if (is_active) header->setBackgroundColor(th.surface);
        row->addChild(std::move(header));
    }
    return row->createElement();
}
std::shared_ptr<Element> StackWidget::createElement() noexcept { return std::make_shared<MultiChildElement>(shared_from_this(), std::make_shared<RenderStack>()); }

std::shared_ptr<Element> AdaptiveWidget::createElement() noexcept {
    auto rn = std::make_shared<RenderAdaptive>();
    rn->setMinWidths(min_widths_);
    return std::make_shared<MultiChildElement>(shared_from_this(), std::move(rn));
}

// OverlayHostElement — child[0] is the app content; children[1..] are the
// process's active overlays (OverlayManager), reconciled each frame by content-
// widget identity. Mouse input is routed overlay-first (topmost under the
// cursor); a click outside a non-modal overlay dismisses it; a modal overlay
// blocks background input. Transparent (pure pass-through) when no overlays.

class FlexibleElement : public SingleChildElement {
public:
    explicit FlexibleElement(std::shared_ptr<Widget> widget)
        : SingleChildElement(widget, [&]() -> std::shared_ptr<RenderNode> {
            auto fw = std::static_pointer_cast<FlexibleWidget>(widget);
            auto node = std::make_shared<RenderFlexible>(fw->grow(), fw->shrink(), fw->basis());
            apply_widget_props(node, widget);
            return node;
          }())
    {}

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto fw = std::static_pointer_cast<FlexibleWidget>(widget_);
        if (fw->child()) {
            child_element_ = fw->child()->createElement();
            child_element_->mount(shared_from_this());
            renderNode_->addChild(child_element_->getRenderNode());
        }
    }

    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = newWidget;
        auto fw = std::static_pointer_cast<FlexibleWidget>(widget_);
        auto node = std::static_pointer_cast<RenderFlexible>(renderNode_);
        node->setFlexGrow(fw->grow());
        node->setFlexShrink(fw->shrink());
        node->setFlexBasis(fw->basis());
        apply_widget_props(renderNode_, widget_);
        if (child_element_) {
            if (fw->child()) child_element_->update(fw->child());
        } else if (fw->child()) {
            child_element_ = fw->child()->createElement();
            child_element_->mount(shared_from_this());
            renderNode_->addChild(child_element_->getRenderNode());
        }
    }

    void syncState() noexcept override {
        auto fw = std::static_pointer_cast<FlexibleWidget>(widget_);
        auto node = std::static_pointer_cast<RenderFlexible>(renderNode_);
        node->setFlexGrow(fw->grow());
        node->setFlexShrink(fw->shrink());
        node->setFlexBasis(fw->basis());
        apply_widget_props(renderNode_, widget_);
        if (child_element_) child_element_->syncState();
    }
};

std::shared_ptr<Element> FlexibleWidget::createElement() noexcept {
    return std::make_shared<FlexibleElement>(shared_from_this());
}

class SpacerElement : public Element {
public:
    explicit SpacerElement(std::shared_ptr<Spacer> widget) {
        widget_ = widget;
        renderNode_ = std::make_shared<RenderSpacer>(widget->width(), widget->height());
        apply();
    }
    void mount(std::shared_ptr<Element> p) noexcept override { parent_ = p; renderNode_->setOwnerElement(shared_from_this()); }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = w; apply(); }
    bool take(const std::shared_ptr<Widget>& next) noexcept override {   // (its size is the node's from the start)
        const auto a = std::static_pointer_cast<Spacer>(widget_), b = std::static_pointer_cast<Spacer>(next);
        if (a->width() != b->width() || a->height() != b->height()) return false;
        update(next);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }
private:
    // Its grow, basis and margin as any widget's (a blank cell in a grid of equal
    // columns is a Spacer with grow 1 and basis 0). A flexible spacer flexes even with
    // no grow set: otherwise a flex container can't expand it (e.g. to push a taskbar
    // or dock to the bottom of the screen).
    void apply() {
        apply_widget_props(renderNode_, widget_);
        if (std::static_pointer_cast<Spacer>(widget_)->flexible() && widget_->flexGrow() <= 0.0f)
            renderNode_->setFlexGrow(1.0f);
    }
};
std::shared_ptr<Element> Spacer::createElement() noexcept { return std::make_shared<SpacerElement>(std::static_pointer_cast<Spacer>(shared_from_this())); }

// Called before the sandbox starts (application.cc): a read-only handle on the
// folder of the text replacements file.
namespace detail {
void keepTextReplacementsFolder(int dir_fd) noexcept { g_text_replace_dir = dir_fd; }
}

} // namespace fbx::xkit
