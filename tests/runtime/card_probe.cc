// Not a unit test: a small app for the scenario "canvas-exit" (scripts/e2e/system.py). It
// opens the graphics device for its canvas (the processor's Vulkan will do), draws twenty
// frames and closes its window: it must end as any program, not with a crash.
#include <xkit/application.h>
#include <xkit/canvas.h>
#include <xkit/widget.h>
#include <cstdio>
#include <memory>
#include <vector>
using namespace fbx::xkit;
int main() {
    auto canvas = std::make_shared<CanvasWidget>([](Painter& p, float w, float h) { p.fillRect(0, 0, w, h, Color{0.1f, 0.1f, 0.2f, 1}); });
    canvas->setFlexGrow(1);
    auto root = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{canvas});
    return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [](XBusClient&) {
        std::fprintf(stderr, "probe: card %d\n", CanvasWidget::prepareCard(true) ? 1 : 0);
        XApplication::setOnFrame([n = 0]() mutable { if (++n == 20) XApplication::closeWindow(); XApplication::requestFrame(); });
        XApplication::requestFrame();
    });
}
