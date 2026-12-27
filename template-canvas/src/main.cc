// Board: a small FreeBSD-X app that draws for itself, to start a game, a moving
// chart or a drawing tool from. It shows: a canvas (xkit/canvas.h) drawn with a
// Painter, redrawn every frame while things move, drawn by the graphics card
// where there is one, and told where the pointer is; and beside it a screen described
// from the app's state (xkit/ui.h).

#include <xkit/application.h>
#include <xkit/canvas.h>
#include <xkit/component.h>
#include <xkit/theme.h>
#include <xkit/ui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <vector>

using namespace fbx::xkit;
using namespace fbx::xkit::ui;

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

// The app's window. The canvas is kept, not made again each time build() says the screen:
// what's drawn on it is the board's, and redraw() is all it needs to be told.
class Screen : public Component {
public:
    Screen() {
        canvas_ = std::make_shared<CanvasWidget>([this](Painter& p, float w, float h) { board_.draw(p, w, h); });
        canvas_->setOnCard(true);   // by the graphics card, where prepareCard() below found one
        // A screen reader sees one picture: say what it is.
        canvas_->setAccessibilityLabel("A board of moving balls");
        canvas_->setOnPointer([this](float x, float y, bool over) {
            board_.pointer_x = over ? x : -1, board_.pointer_y = over ? y : -1;
            canvas_->redraw();      // (while it stands still too)
        });
    }

    // Before each frame: the board a step on, and the canvas drawn again. Nothing moving,
    // no frames asked for: the processor (and the battery) rest.
    void frame() {
        const auto now = std::chrono::steady_clock::now();
        const float seconds = std::min(std::chrono::duration<float>(now - last_).count(), 0.1f);
        last_ = now;
        if (!board_.moving) return;
        board_.step(seconds);
        canvas_->redraw();          // (asks for the next frame)
    }

private:
    Board board_;
    std::shared_ptr<CanvasWidget> canvas_;
    std::chrono::steady_clock::time_point last_ = std::chrono::steady_clock::now();

    std::shared_ptr<Widget> build() override {
        return Column{
            of(canvas_).grow(),
            Row{
                Text("Moving"),
                Switch(board_.moving, [this](bool on) {
                    setState([&] { board_.moving = on; });
                    canvas_->redraw();
                }).label("Moving"),
            }.padding(12).gap(8).cross(CrossAxisAlignment::Center),
        };
    }
};

int main() {
    auto screen = std::make_shared<Screen>();

    return XApplication::Run(screen, "/tmp/freebsdx.sock", false, false, [screen](XBusClient&) {
        XApplication::setTitle("Board");
        // The graphics device is opened here, before the sandbox closes. False: no card,
        // and the processor draws; nothing else changes.
        (void)CanvasWidget::prepareCard();
        XApplication::setOnFrame([screen] { screen->frame(); });
    });
}
