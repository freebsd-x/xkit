// Pixels: a small picture painted square by square. The canvas is drawn by the app itself
// (xkit/canvas.h); a click paints a square, and dragging paints along the way.

#include <xkit/application.h>
#include <xkit/canvas.h>
#include <xkit/component.h>
#include <xkit/ui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace fbx::xkit;
using namespace fbx::xkit::ui;

namespace {

constexpr int kAcross = 24, kDown = 16;              // squares
constexpr float kSquare = 28;                        // how big one is, in layout pixels

struct Paint {
    const char* name;
    Color color;
};
// (The last is the paper's own: it wipes out.)
const std::array<Paint, 6> kPaints = {{{"Ink", {0.13f, 0.14f, 0.18f, 1}},
                                       {"Red", {0.86f, 0.25f, 0.25f, 1}},
                                       {"Yellow", {0.98f, 0.78f, 0.25f, 1}},
                                       {"Green", {0.25f, 0.65f, 0.38f, 1}},
                                       {"Blue", {0.24f, 0.45f, 0.86f, 1}},
                                       {"Rubber", {0.97f, 0.96f, 0.93f, 1}}}};

}  // namespace

class Screen : public Component {
public:
    Screen() {
        canvas_ = std::make_shared<CanvasWidget>([this](Painter& p, float, float) { draw(p); });
        canvas_->setFixedSize(kAcross * kSquare, kDown * kSquare);
        canvas_->setAccessibilityLabel("The picture");
        canvas_->setOnPointer([this](float x, float y, bool) { x_ = x, y_ = y; });
        board_ = std::make_shared<GestureDetectorWidget>(
            canvas_, [this](float x, float y) { paint(x, y); },
            [this](float dx, float dy) {             // dragged that far since the last time
                const int steps = 1 + static_cast<int>(std::max(std::abs(dx), std::abs(dy)) / (kSquare / 2));
                for (int i = 0; i < steps; ++i) {
                    x_ += dx / static_cast<float>(steps), y_ += dy / static_cast<float>(steps);
                    paint(x_, y_);
                }
            });
    }

private:
    std::vector<size_t> squares_ = std::vector<size_t>(kAcross * kDown, kPaints.size() - 1);   // which paint each has
    size_t paint_ = 0;
    float x_ = 0, y_ = 0;                            // where the pointer is on the picture
    std::shared_ptr<CanvasWidget> canvas_;
    std::shared_ptr<GestureDetectorWidget> board_;

    void draw(Painter& p) const {
        for (int row = 0; row < kDown; ++row)
            for (int column = 0; column < kAcross; ++column) {
                const Color c = kPaints[squares_[static_cast<size_t>(row * kAcross + column)]].color;
                p.fillRect(static_cast<float>(column) * kSquare, static_cast<float>(row) * kSquare, kSquare - 1, kSquare - 1, c);
            }
    }
    void paint(float x, float y) {
        const int column = static_cast<int>(std::floor(x / kSquare)), row = static_cast<int>(std::floor(y / kSquare));
        if (column < 0 || column >= kAcross || row < 0 || row >= kDown) return;
        size_t& square = squares_[static_cast<size_t>(row * kAcross + column)];
        if (square == paint_) return;
        square = paint_;
        canvas_->redraw(static_cast<float>(column) * kSquare, static_cast<float>(row) * kSquare, kSquare, kSquare);
    }

    std::shared_ptr<Widget> build() override {
        std::vector<std::string> names;
        for (const Paint& p : kPaints) names.emplace_back(p.name);
        return Column{
            Row{
                of(std::make_shared<SegmentedControlWidget>(names, static_cast<int>(paint_), [this](int i) { setState([&] { paint_ = static_cast<size_t>(i); }); }, 80.0f)),
                Button("Clear", [this] {
                    std::fill(squares_.begin(), squares_.end(), kPaints.size() - 1);
                    canvas_->redraw();
                }).padding(8),
            }.gap(12).cross(CrossAxisAlignment::Center),
            board_,
        }.padding(20).gap(16);
    }
};

int main() {
    auto screen = std::make_shared<Screen>();
    return XApplication::Run(screen, "/tmp/freebsdx.sock", false, false, [screen](XBusClient&) {
        XApplication::setTitle("Pixels");
    });
}
