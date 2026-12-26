#pragma once

// A widget an app draws on with a Painter (xkit/painter.h): a chart, a drawing, a board.
//
//   auto chart = std::make_shared<CanvasWidget>([this](Painter& p, float w, float h) {
//       p.stroke(curve(w, h), Brush(theme.accent), {.width = 2});
//   });
//   ...
//   chart->redraw();                  // the numbers changed: before the next frame
//   chart->redraw(x, y, 40, 40);      // or only there; the rest is kept as it is
//
// It takes the room its parent gives it (setHeight or setFixedSize for a size of its own). What's
// drawn is in logical pixels from its top left, sharp at any display scale. To a screen
// reader it's a picture: say which with setAccessibilityLabel.

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "xkit/painter.h"
#include "xkit/widget.h"

namespace fbx::xkit {

class CanvasWidget : public Widget {
public:
    // Draws all of it, `width` by `height`. When only a part is drawn again the painter
    // is clipped to that part, which is empty: drawing everything is right, and what
    // falls outside costs little.
    using Draw = std::function<void(Painter&, float width, float height)>;
    explicit CanvasWidget(Draw draw) noexcept : draw_(std::move(draw)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    void redraw() noexcept;
    void redraw(float x, float y, float w, float h) noexcept;
    // As wide as it's given, and this tall.
    void setHeight(float h) noexcept { height_ = h; }
    // Where the pointer or a finger is over it, from its top left; `over` false once as it
    // leaves. (For a tooltip, a crosshair, the point of a chart under the pointer.)
    void setOnPointer(std::function<void(float x, float y, bool over)> f) { on_pointer_ = std::move(f); }

private:
    friend class RenderCanvas;
    friend class CanvasElement;
    struct Box {
        float x0, y0, x1, y1;
    };
    Draw draw_;
    std::function<void(float, float, bool)> on_pointer_;
    float height_ = 0;
    bool over_ = false;
    bool all_ = true;            // all of it is to be drawn
    std::optional<Box> part_;    // or this, if anything
};

}  // namespace fbx::xkit
