// Hello: a small FreeBSD-X app to start from. It shows the pieces most apps
// need: a layout of widgets, state that changes on input, a shortcut, a dialog,
// and saving a file the user picks (the app runs sandboxed: it can't open a path
// itself, so the system's file picker hands it the file).

#include <xkit/application.h>
#include <xkit/dialog.h>
#include <xkit/file_dialog.h>
#include <xkit/widget.h>

#include <memory>
#include <string>
#include <unistd.h>

using namespace fbx::xkit;

int main() {
    // Widgets are created once and kept; changing one (setText, setVisibility,
    // adding or removing a child) shows on the next frame.
    auto greeting = std::make_shared<TextWidget>("Hello! Who's there?", 20.0f);

    auto name = std::make_shared<TextInputWidget>();
    name->setPlaceholder("Your name");
    name->setFixedSize(240, 0);
    name->setAutofocus(true);

    auto greet = [greeting, name]() {
        const std::string who = name->text().empty() ? "stranger" : name->text();
        greeting->setText("Hello, " + who + "!");
    };
    name->setOnSubmit([greet](const std::string&) { greet(); });   // Return in the field

    // Saving: the user picks where; the app gets an open file back.
    auto save = [greeting]() {
        auto* bus = XApplication::getBus();
        if (!bus) return;
        XFileDialog::pickToSave(*bus, "Save Greeting", "", [greeting](XFileDialog::Picked p) {
            if (p.cancelled) return;
            if (!p.fd) { Dialog::alert("Couldn't save", p.error); return; }
            const std::string text = greeting->text() + "\n";
            const bool ok = ::ftruncate(p.fd.get(), 0) == 0 &&
                            ::write(p.fd.get(), text.data(), text.size()) == static_cast<ssize_t>(text.size());
            Dialog::alert(ok ? "Saved" : "Couldn't save", p.path);
        });
    };

    auto greet_btn = std::make_shared<ButtonWidget>(std::make_shared<TextWidget>("Greet", 14.0f), greet);
    auto save_btn = std::make_shared<ButtonWidget>(std::make_shared<TextWidget>("Save…", 14.0f), save);
    greet_btn->setPadding(8);
    save_btn->setPadding(8);

    auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        name, std::make_shared<Spacer>(8, 1), greet_btn, std::make_shared<Spacer>(8, 1), save_btn});
    row->setCrossAxisAlignment(CrossAxisAlignment::Center);

    auto root = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        greeting, std::make_shared<Spacer>(1, 16), row});
    root->setPadding(24);

    // Run: connects to the desktop, opens the window and loops. on_init runs once
    // connected, before the sandbox starts: the last moment to open paths.
    return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [save](XBusClient&) {
        XApplication::setTitle("Hello");
        // Shortcuts see keys before the focused widget (bit 2 = Ctrl; evdev 31 = S).
        XApplication::setOnShortcut([save](const fbx::shared::InputMessage& e) {
            if (e.type_ != fbx::shared::InputEventType::KeyPress || e.value_b_ == 0) return false;
            if ((e.modifiers_ & 2) && e.value_a_ == 31) { save(); return true; }
            return false;
        });
    });
}
