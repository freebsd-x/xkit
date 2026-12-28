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

#include <cstdint>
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
    // A mouse button went down over it, or up again wherever the pointer is by then (x and y
    // as setOnPointer has them). A finger is the left button.
    static constexpr uint32_t kLeftButton = 272, kRightButton = 273, kMiddleButton = 274;
    void setOnButton(std::function<void(uint32_t button, bool down, float x, float y)> f) { on_button_ = std::move(f); }

    // Drawn by the graphics card (x2d/gpu.h), for a large canvas that changes every frame: a
    // game's board, a big chart that moves. It is the same drawing, but the edges of shapes
    // are smoothed in fewer steps, and every redraw draws all of it. Where there's no card,
    // or the card fails, the processor draws as ever: nothing else changes for the app.
    void setOnCard(bool on) noexcept;
    // Opens the graphics device for such canvases: call it in XApplication::Run's start
    // function, before the sandbox closes. False: no card (cardProblem() says why).
    // `even_the_processors`: also Vulkan worked out by the processor, which is slower than
    // our own drawing (for tests).
    static bool prepareCard(bool even_the_processors = false);
    [[nodiscard]] static const std::string& cardProblem();
    // How many frames the card has drawn.
    [[nodiscard]] static uint64_t cardFrames() noexcept;
    // The device given back (it is, by itself, when XApplication::Run ends).
    static void closeCard() noexcept;

private:
    friend class RenderCanvas;
    friend class CanvasElement;
    struct Box {
        float x0, y0, x1, y1;
    };
    Draw draw_;
    std::function<void(float, float, bool)> on_pointer_;
    std::function<void(uint32_t, bool, float, float)> on_button_;
    float height_ = 0;
    bool over_ = false;
    bool on_card_ = false;
    bool all_ = true;            // all of it is to be drawn
    std::optional<Box> part_;    // or this, if anything
};

}  // namespace fbx::xkit
