// Counter: the smallest whole app. What it knows is one number; build() says what the
// screen is for that number; setState() changes it, and the screen is said again.

#include <xkit/app_settings.h>
#include <xkit/application.h>
#include <xkit/component.h>
#include <xkit/ui.h>

#include <cstdlib>
#include <memory>
#include <string>

using namespace fbx::xkit;
using namespace fbx::xkit::ui;

class Screen : public Component {
public:
    // The number it had last time. (Kept for an installed app: ./bundle.sh installs it.)
    void start() {
        AppSettings::load("count", [this](const std::string& kept) { setState([&] { count_ = std::atoi(kept.c_str()); }); });
    }

private:
    int count_ = 0;

    void set(int now) {
        setState([&] { count_ = now; });
        AppSettings::save("count", std::to_string(now));
    }

    std::shared_ptr<Widget> build() override {
        return Column{
            Text(std::to_string(count_), TextRole::Hero),
            Row{
                Button("One less", [this] { set(count_ - 1); }).padding(12),
                Button("One more", [this] { set(count_ + 1); }).padding(12),
            }.gap(8),
            Button("Start again", [this] { set(0); }).padding(8).enabled(count_ != 0),
        }.padding(24).gap(16).cross(CrossAxisAlignment::Center);
    }
};

int main() {
    auto screen = std::make_shared<Screen>();
    return XApplication::Run(screen, "/tmp/freebsdx.sock", false, false, [screen](XBusClient&) {
        XApplication::setTitle("Counter");
        screen->start();
    });
}
