// Not a unit test: a small app for the scenario "app-keys" (scripts/e2e/system.py). It
// says every key XApplication::setOnKey gives it, down and up, takes the A key (30) for
// its own, and says which presses its setOnShortcut still hears.
#include <xkit/application.h>
#include <xkit/widget.h>

#include <cstdio>
#include <memory>
#include <vector>

using namespace fbx::xkit;

int main() {
    auto root = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{std::make_shared<TextWidget>("Keys", TextRole::Body)});
    return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [](XBusClient&) {
        XApplication::setTitle("Key probe");
        XApplication::setOnKey([](int code, bool down, uint32_t modifiers) {
            std::fprintf(stderr, "key-probe: key %d %s mods %u\n", code, down ? "down" : "up", modifiers);
            std::fflush(stderr);
            return code == 30;
        });
        XApplication::setOnShortcut([](const fbx::shared::InputMessage& in) {
            std::fprintf(stderr, "key-probe: shortcut %d\n", in.value_a_);
            std::fflush(stderr);
            return false;
        });
        std::fprintf(stderr, "key-probe: ready\n");
        std::fflush(stderr);
    });
}
