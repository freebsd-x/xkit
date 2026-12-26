// Board: a small FreeBSD-X app that draws for itself, to start a game, a moving
// chart or a drawing tool from. It shows: a canvas (xkit/canvas.h) drawn with a
// Painter, redrawn every frame while things move, drawn by the graphics card
// where there is one, and told where the pointer is.

#include <xkit/application.h>
#include <xkit/canvas.h>
#include <xkit/theme.h>
#include <xkit/widget.h>

#include <chrono>
#include <cmath>
#include <memory>
#include <vector>

using namespace fbx::xkit;

namespace {

struct Ball {
    float x, y, dx, dy, r;   // where (0 to 1 of the board), how fast, how big
    Color color;
};

// What the app knows; the canvas only shows it.
struct Board {
    std::vector<Ball> balls;
    float pointer_x = -1, pointer_y = -1;   // over the board, or -1
    bool moving = true;

    Board() {
        for (int i = 0; i < 24; ++i) {
            const float a = static_cast<float>(i) * 2.4f;
            balls.push_back({0.5f + 0.3f * std::cos(a), 0.5f + 0.3f * std::sin(a), 0.25f * std::cos(a * 1.7f), 0.25f * std::sin(a * 1.3f),
                             10 + static_cast<float>(i % 5) * 5, Color{0.35f + 0.6f * static_cast<float>(i % 3) / 2, 0.45f + 0.5f * static_cast<float>(i % 4) / 3, 0.95f, 0.85f}});
        }
    }
    // `seconds` later: each a little further, back from the edges.
    void step(float seconds) {
        for (Ball& b : balls) {
            b.x += b.dx * seconds, b.y += b.dy * seconds;
            if (b.x < 0 || b.x > 1) b.dx = -b.dx, b.x = std::clamp(b.x, 0.0f, 1.0f);
            if (b.y < 0 || b.y > 1) b.dy = -b.dy, b.y = std::clamp(b.y, 0.0f, 1.0f);
        }
    }
    // All of it, `w` by `h` layout pixels. The same calls whoever draws: the card or the processor.
    void draw(Painter& p, float w, float h) const {
        p.fillRect(0, 0, w, h, Brush::linear(0, 0, 0, h, {{0, Color{0.07f, 0.09f, 0.16f, 1}}, {1, Color{0.16f, 0.13f, 0.26f, 1}}}));
        for (const Ball& b : balls) p.fill(Path().circle(b.x * w, b.y * h, b.r), b.color);
        if (pointer_x >= 0) p.stroke(Path().circle(pointer_x, pointer_y, 28), Color{1, 1, 1, 0.9f}, {.width = 2, .dashes = {6, 4}});
        p.drawText(moving ? "Moving" : "Standing still", 16, h - 16, textSize(TextRole::Body), Color{1, 1, 1, 0.8f});
    }
};

}  // namespace

int main() {
    auto board = std::make_shared<Board>();

    auto canvas = std::make_shared<CanvasWidget>([board](Painter& p, float w, float h) { board->draw(p, w, h); });
    canvas->setFlexGrow(1);
    canvas->setOnCard(true);   // by the graphics card, where prepareCard() below found one
    // A screen reader sees one picture: say what it is.
    canvas->setAccessibilityLabel("A board of moving balls");
    canvas->setOnPointer([board, canvas](float x, float y, bool over) {
        board->pointer_x = over ? x : -1, board->pointer_y = over ? y : -1;
        canvas->redraw();      // (while it stands still too)
    });

    auto moving = std::make_shared<SwitchWidget>(true, [board, canvas](bool on) {
        board->moving = on;
        canvas->redraw();
    });
    moving->setAccessibilityLabel("Moving");
    auto bar = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>("Moving", textSize(TextRole::Body)), std::make_shared<Spacer>(8, 1), moving});
    bar->setCrossAxisAlignment(CrossAxisAlignment::Center);
    bar->setPadding(12);

    auto root = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{canvas, bar});

    return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [board, canvas](XBusClient&) {
        XApplication::setTitle("Board");
        // The graphics device is opened here, before the sandbox closes. False: no card,
        // and the processor draws; nothing else changes.
        (void)CanvasWidget::prepareCard();
        // Every frame while it moves: the board a step on, and the canvas drawn again.
        // Nothing moving, no frames asked for: the processor (and the battery) rest.
        XApplication::setOnFrame([board, canvas, last = std::chrono::steady_clock::now()]() mutable {
            const auto now = std::chrono::steady_clock::now();
            const float seconds = std::min(std::chrono::duration<float>(now - last).count(), 0.1f);
            last = now;
            if (!board->moving) return;
            board->step(seconds);
            canvas->redraw();   // (asks for the next frame)
        });
    });
}
