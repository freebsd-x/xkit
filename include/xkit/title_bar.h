#pragma once
#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>
#include "xkit/overlay.h"
#include "xkit/render_node.h"

// A window's own title bar (XApplication::setTitleBar): which stretches of it take
// clicks, rather than move the window, and whether it's light where the buttons are.
namespace fbx::xkit::titlebar {

struct Span {
    float from, to;
    bool operator==(const Span&) const = default;
};

namespace detail {
// A control is a node with a hand or a text cursor, as for Tab (application.cc).
inline void controls(const RenderNode& n, Offset at, float bar_h, std::vector<Span>& out) {
    if (!n.isVisible() || at.y_ >= bar_h) return;
    if (n.cursor() == CursorShape::Pointer || n.cursor() == CursorShape::Text) {
        const Size s = n.getSize();
        if (s.width_ > 0 && s.height_ > 0 && at.y_ + s.height_ > 0) out.push_back({at.x_, at.x_ + s.width_});
        return;
    }
    for (const auto& c : n.children())
        controls(*c, {at.x_ + c->getOffset().x_, at.y_ + c->getOffset().y_}, bar_h, out);
}
}  // namespace detail

// The stretches of the window's top `bar_h` pixels that are its controls', from left to
// right; at most `most`, the closest ones taken together. An open menu takes all of it (a
// click there closes it); with a dialog open only the dialog's own count.
[[nodiscard]] inline std::vector<Span> spans(const RenderNode& content, const std::vector<OverlaySpec>& popups,
                                             float width, float bar_h, size_t most) {
    std::vector<Span> found;
    if (const int top = OverlayManager::topmostInteractive(popups); top < 0) {
        detail::controls(content, content.getOffset(), bar_h, found);
    } else if (!popups[static_cast<size_t>(top)].modal) {
        found.push_back({0, width});
    } else {
        for (const auto& p : popups)
            if (p.interactive && p.bounds.y < bar_h) found.push_back({p.bounds.x, p.bounds.x + p.bounds.w});
    }
    std::sort(found.begin(), found.end(), [](const Span& a, const Span& b) { return a.from < b.from; });
    std::vector<Span> out;
    for (Span s : found) {
        s.from = std::max(s.from, 0.0f);
        s.to = std::min(s.to, width);
        if (s.from >= s.to) continue;
        if (!out.empty() && s.from <= out.back().to) out.back().to = std::max(out.back().to, s.to);
        else out.push_back(s);
    }
    while (out.size() > std::max<size_t>(most, 1)) {
        size_t closest = 1;
        for (size_t i = 2; i < out.size(); ++i)
            if (out[i].from - out[i - 1].to < out[closest].from - out[closest - 1].to) closest = i;
        out[closest - 1].to = out[closest].to;
        out.erase(out.begin() + static_cast<std::ptrdiff_t>(closest));
    }
    return out;
}

// Whether what's behind the window's buttons is light: dark signs go on it.
[[nodiscard]] inline bool lightAt(RenderNode& content, Offset at, const Theme& theme, Color window) {
    std::vector<Color> over;   // topmost first
    for (auto n = content.hitTest(at); n; n = n->parent())
        if (Color c{}; n->fillColor(theme, c)) {
            over.push_back(c);
            if (c.a >= 1.0f) break;
        }
    Color c = window;
    for (auto it = over.rbegin(); it != over.rend(); ++it)
        c = {it->r * it->a + c.r * (1 - it->a), it->g * it->a + c.g * (1 - it->a), it->b * it->a + c.b * (1 - it->a), 1.0f};
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b > 0.5f;
}

}  // namespace fbx::xkit::titlebar
