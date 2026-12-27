// Not a unit test: a small app for the scenario "frame-pace" (scripts/e2e/system.py).
// It draws its canvas again from every frame, as a game or a moving chart does, and says
// each second how many times it was drawn. A frame asked for is to come at its time,
// 60 a second: not as fast as the compositor gives buffers back.
#include <xkit/application.h>
#include <xkit/canvas.h>
#include <xkit/widget.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <vector>

using namespace fbx::xkit;

int main() {
    auto drawn = std::make_shared<int>(0);
    auto turn = std::make_shared<float>(0.0f);
    auto canvas = std::make_shared<CanvasWidget>([drawn, turn](Painter& p, float w, float h) {
        ++*drawn;
        p.fillRect(0, 0, w, h, Color{0.1f, 0.1f, 0.2f, 1});
        p.fillRect(*turn * (w - 40), h / 2 - 20, 40, 40, Color{0.9f, 0.6f, 0.2f, 1});
    });
    canvas->setFlexGrow(1);
    auto root = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{canvas});
    return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [drawn, turn, canvas](XBusClient&) {
        XApplication::setTitle("Frame pace");
        XApplication::setOnFrame([drawn, turn, canvas, since = std::chrono::steady_clock::now()]() mutable {
            const auto now = std::chrono::steady_clock::now();
            if (now - since >= std::chrono::seconds(1)) {
                std::fprintf(stderr, "frame-pace: %d drawn in %.2f s\n", *drawn, std::chrono::duration<double>(now - since).count());
                std::fflush(stderr);
                *drawn = 0;
                since = now;
            }
            *turn = *turn >= 1 ? 0 : *turn + 0.01f;
            canvas->redraw();   // (asks for the next frame)
        });
    });
}
