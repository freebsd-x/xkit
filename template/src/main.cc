// Hello: a small FreeBSD-X app to start from. It shows the pieces most apps
// need: a screen described from the app's state, input that changes the state, a
// shortcut, a dialog, and saving a file the user picks (the app runs sandboxed: it
// can't open a path itself, so the system's file picker hands it the file).

#include <xkit/application.h>
#include <xkit/component.h>
#include <xkit/dialog.h>
#include <xkit/file_dialog.h>
#include <xkit/ui.h>

#include <memory>
#include <string>
#include <unistd.h>

using namespace fbx::xkit;
using namespace fbx::xkit::ui;

// The app's window: what it knows, and build(), which says what the screen is for that.
// setState() changes what's known, and the screen is said again before the next frame;
// what the user is doing in it (typing, scrolling) goes on.
class Screen : public Component {
public:
    // The user picks where; the app gets an open file back.
    void save() {
        auto* bus = XApplication::getBus();
        if (!bus) return;
        XFileDialog::pickToSave(*bus, "Save Greeting", "", [text = greeting() + "\n"](XFileDialog::Picked p) {
            if (p.cancelled) return;
            if (!p.fd) { Dialog::alert("Couldn't save", p.error); return; }
            const bool ok = ::ftruncate(p.fd.get(), 0) == 0 &&
                            ::write(p.fd.get(), text.data(), text.size()) == static_cast<ssize_t>(text.size());
            Dialog::alert(ok ? "Saved" : "Couldn't save", p.path);
        });
    }

private:
    std::string name_;       // what's typed
    int greeted_ = 0;        // how often Greet was pressed

    [[nodiscard]] std::string greeting() const {
        return name_.empty() ? "Hello! Who's there?" : "Hello, " + name_ + "!";
    }

    std::shared_ptr<Widget> build() override {
        const auto greet = [this] { setState([this] { ++greeted_; }); };
        return Column{
            Text(greeting(), TextRole::Title),
            Row{
                Field(name_, [this](const std::string& now) { setState([&] { name_ = now; }); })
                    .size(240, 0)
                    .with([greet](auto& field) {
                        field.setPlaceholder("Your name");
                        field.setAutofocus(true);
                        field.setOnSubmit([greet](const std::string&) { greet(); });   // Return in the field
                    }),
                Button("Greet", greet).padding(8).enabled(!name_.empty()),
                Button("Save…", [this] { save(); }).padding(8),
            }.gap(8).cross(CrossAxisAlignment::Center),
            when(greeted_ > 0, Text("Greeted " + std::to_string(greeted_) + (greeted_ == 1 ? " time" : " times"), TextRole::Caption)),
        }.padding(24).gap(16);
    }
};

int main() {
    auto screen = std::make_shared<Screen>();

    // Run: connects to the desktop, opens the window and loops. on_init runs once
    // connected, before the sandbox starts: the last moment to open paths.
    return XApplication::Run(screen, "/tmp/freebsdx.sock", false, false, [screen](XBusClient&) {
        XApplication::setTitle("Hello");
        // Shortcuts see keys before the focused widget (bit 2 = Ctrl; evdev 31 = S).
        XApplication::setOnShortcut([screen](const fbx::shared::InputMessage& e) {
            if (e.type_ != fbx::shared::InputEventType::KeyPress || e.value_b_ == 0) return false;
            if ((e.modifiers_ & 2) && e.value_a_ == 31) { screen->save(); return true; }
            return false;
        });
    });
}
