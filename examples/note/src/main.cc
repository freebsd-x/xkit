// Note: text opened from a file and saved to one. The app can open no file by itself (it's
// sandboxed): the desktop's file picker asks the person, and hands over the open file.

#include <xkit/application.h>
#include <xkit/component.h>
#include <xkit/dialog.h>
#include <xkit/file_dialog.h>
#include <xkit/ui.h>

#include <functional>
#include <memory>
#include <string>
#include <unistd.h>

using namespace fbx::xkit;
using namespace fbx::xkit::ui;

class Screen : public Component {
public:
    Screen() {
        // Kept, not made again in build(): it holds the text, the caret and what can be undone.
        editor_ = std::make_shared<MultilineTextInputWidget>();
        editor_->setPlaceholder("Write something");
        editor_->setAccessibilityLabel("The note");
        editor_->setAutofocus(true);
        editor_->setPadding(12);
        editor_->setOnChanged([this](const std::string& now) { setState([&] { changed_ = now != saved_; }); });
        page_ = std::make_shared<ScrollViewWidget>(editor_);
        page_->setFills(true);                       // (a click below the text is in the text too)
        page_->setFlexGrow(1);
    }

    void open() {
        auto* bus = XApplication::getBus();
        if (!bus) return;
        XFileDialog::pickToOpen(*bus, "Open Note", "", [this](XFileDialog::Picked p) {
            if (p.cancelled) return;
            if (!p.fd) { Dialog::alert("Couldn't open", p.error); return; }
            std::string text;
            char some[4096];
            ssize_t n = 0;
            while ((n = ::read(p.fd.get(), some, sizeof some)) > 0) text.append(some, static_cast<size_t>(n));
            if (n < 0) { Dialog::alert("Couldn't read", p.path); return; }
            editor_->setText(text);
            setState([&] { path_ = p.path, saved_ = text, changed_ = false; });
        });
    }
    void save(std::function<void()> then = nullptr) {
        auto* bus = XApplication::getBus();
        if (!bus) return;
        const std::string suggested = path_.empty() ? "note.txt" : path_;
        XFileDialog::pickToSave(*bus, "Save Note", suggested, [this, then](XFileDialog::Picked p) {
            if (p.cancelled) return;
            if (!p.fd) { Dialog::alert("Couldn't save", p.error); return; }
            const std::string text = editor_->text();
            // (Its old contents are there until they're replaced.)
            const bool ok = ::ftruncate(p.fd.get(), 0) == 0 &&
                            ::write(p.fd.get(), text.data(), text.size()) == static_cast<ssize_t>(text.size());
            if (!ok) { Dialog::alert("Couldn't save", p.path); return; }
            setState([&] { path_ = p.path, saved_ = text, changed_ = false; });
            if (then) then();
        });
    }
    void closing() {
        if (!changed_) return XApplication::closeWindow();
        Dialog::show("Save this note?", "What you wrote is lost if you don't save it.",
                     {{"Don't Save", [] { XApplication::closeWindow(); }},
                      {"Cancel", nullptr},
                      {"Save", [this] { save([] { XApplication::closeWindow(); }); }, true}});
    }

private:
    std::shared_ptr<MultilineTextInputWidget> editor_;
    std::shared_ptr<ScrollViewWidget> page_;
    std::string path_, saved_;
    bool changed_ = false;

    std::shared_ptr<Widget> build() override {
        const std::string name = path_.empty() ? "New note" : path_.substr(path_.rfind('/') + 1);
        return Column{
            Row{
                Button("Open…", [this] { open(); }).padding(8).enabled(!changed_),
                Button("Save…", [this] { save(); }).padding(8).enabled(changed_),
                Text(name + (changed_ ? " (not saved)" : ""), TextRole::Caption).grow(),
            }.gap(8).padding(8).cross(CrossAxisAlignment::Center),
            page_,
        };
    }
};

int main() {
    auto screen = std::make_shared<Screen>();
    // The window's close button asks the app first.
    XApplication::setOnCloseRequest([screen] { screen->closing(); });
    return XApplication::Run(screen, "/tmp/freebsdx.sock", false, false, [screen](XBusClient&) {
        XApplication::setTitle("Note");
        // Shortcuts see keys before what's typed in (bit 2 = Ctrl; evdev 31 = S).
        XApplication::setOnShortcut([screen](const fbx::shared::InputMessage& e) {
            if (e.type_ != fbx::shared::InputEventType::KeyPress || e.value_b_ == 0 || !(e.modifiers_ & 2)) return false;
            if (e.value_a_ == 31) { screen->save(); return true; }
            return false;
        });
    });
}
