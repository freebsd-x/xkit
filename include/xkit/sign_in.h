#pragma once
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
// What the sign-in screen (xlogin) and the lock screen share: someone's round picture,
// the password row (a button that shows what's typed, the arrow that goes on, "Caps Lock
// is on", and the wait after wrong passwords) and the round buttons in the corner.
// Header-only: both are their own programs.

#include "xkit/widget.h"
#include "xkit/translator.h"
#include "xkit/application.h"
#include "shared/icons.h"
#include "shared/protocol.h"
#include "xrender/image_decoder.h"
#include <cctype>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fbx::xkit::signin {

using Widgets = std::vector<std::shared_ptr<Widget>>;

inline const Color kInk{1.0f, 1.0f, 1.0f, 1.0f};
inline const Color kSoft{0.86f, 0.88f, 0.92f, 1.0f};
inline const Color kGlass{1.0f, 1.0f, 1.0f, 0.14f};
inline const Color kAccent{0.20f, 0.47f, 0.96f, 1.0f};
inline const Color kWarn{1.0f, 0.80f, 0.45f, 1.0f};

inline std::shared_ptr<TextWidget> text(const std::string& s, float size, Color c = kInk) {
    auto t = std::make_shared<TextWidget>(s, size);
    t->setColor(c);
    t->setAlignment(Alignment::Center);
    return t;
}

// The first letter of the name (as capital), on a colour that's always the same for it.
inline std::shared_ptr<Widget> picture(const std::string& name, float size) {
    static const Color kColours[] = {{0.20f, 0.47f, 0.96f, 1}, {0.55f, 0.36f, 0.85f, 1}, {0.10f, 0.60f, 0.55f, 1},
                                     {0.85f, 0.42f, 0.25f, 1}, {0.80f, 0.30f, 0.50f, 1}, {0.35f, 0.55f, 0.25f, 1}};
    unsigned h = 0;
    for (unsigned char c : name) h = h * 31u + c;
    std::string first = name.empty() ? "?" : name.substr(0, 1);
    if (!name.empty() && static_cast<unsigned char>(name[0]) >= 0x80) {   // (a whole UTF-8 letter)
        size_t n = 1;
        while (n < name.size() && (static_cast<unsigned char>(name[n]) & 0xC0) == 0x80) ++n;
        first = name.substr(0, n);
    } else if (!name.empty()) {
        first[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(first[0])));
    }
    auto round = std::make_shared<FlexColumn>(Widgets{text(first, size * 0.42f)});
    round->setFixedSize(size, size);
    round->setBorderRadius(size / 2);
    round->setBackgroundColor(kColours[h % std::size(kColours)]);
    round->setMainAxisAlignment(MainAxisAlignment::Center);
    round->setCrossAxisAlignment(CrossAxisAlignment::Center);
    return round;
}

// Where an account's picture is kept, chosen in Settings > Accounts (the root broker puts
// it there: account_ops.h); a made-up folder in the headless tests.
inline std::string faceFile(const std::string& login) {
    const char* dir = std::getenv("FBX_FACES_DIR");
    return std::string(dir && dir[0] == '/' ? dir : "/var/db/freebsd-x/faces") + "/" + login;
}

// The pictures' folder, opened before a sandbox (keepFaces): in one no path opens, but a
// file in a folder opened before it does. -1: not kept, read by path.
inline int& facesFolder() { static int fd = -1; return fd; }
inline void keepFaces() {
    if (facesFolder() >= 0) return;
    const std::string dir = faceFile("x");
    facesFolder() = ::open(dir.substr(0, dir.size() - 2).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

// The account's picture, round; the first letter of its name if it has none.
inline std::shared_ptr<Widget> face(const std::string& login, const std::string& name, float size) {
    if (!login.empty() && login.find('/') == std::string::npos && facesFolder() >= 0) {
        std::string bytes;
        if (const int fd = ::openat(facesFolder(), login.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW); fd >= 0) {
            char buf[65536];
            for (ssize_t n; (n = ::read(fd, buf, sizeof buf)) > 0 && bytes.size() < (8u << 20);) bytes.append(buf, static_cast<size_t>(n));
            ::close(fd);
        }
        if (auto d = fbx::xrender::ImageDecoder::decodeBytes(bytes); d && d->width_ > 0) {
            auto img = std::make_shared<ImageWidget>(std::move(d->pixels_), d->width_, d->height_);
            img->setFitMode(ImageFitMode::Cover);
            img->setFixedSize(size, size);
            img->setBorderRadius(size / 2);
            img->setAccessibilityLabel(trf("{0}'s picture", {name}));
            return img;
        }
        return picture(name, size);
    }
    if (!login.empty() && login.find('/') == std::string::npos && ::access(faceFile(login).c_str(), R_OK) == 0) {
        auto img = std::make_shared<ImageWidget>(faceFile(login));
        img->setFitMode(ImageFitMode::Cover);
        img->setFixedSize(size, size);
        img->setBorderRadius(size / 2);
        img->setAccessibilityLabel(trf("{0}'s picture", {name}));
        return img;
    }
    return picture(name, size);
}

// A round button with a sign, as in the corners; `label` is what it's called.
inline std::shared_ptr<ButtonWidget> roundButton(const char* sign, const std::string& label, std::function<void()> pressed, float size = 44,
                                                 std::shared_ptr<TextWidget>* shown = nullptr) {
    auto t = text(sign, size * 0.42f);
    if (shown) *shown = t;
    auto b = std::make_shared<ButtonWidget>(t, std::move(pressed));
    b->setFixedSize(size, size);
    b->setBorderRadius(size / 2);
    b->setBackgroundColor(kGlass);
    b->setAccessibilityLabel(label);
    return b;
}

// A sign and a word, side by side (the corner's buttons that say what they are).
inline std::shared_ptr<ButtonWidget> wideButton(const char* sign, const std::string& word, std::function<void()> pressed) {
    auto row = std::make_shared<FlexRow>(Widgets{text(sign, 16), text(word, 14)});
    row->setGap(8);
    row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    auto b = std::make_shared<ButtonWidget>(row, std::move(pressed));
    b->setBorderRadius(radius::control);
    b->setPadding(10);
    b->setBackgroundColor(kGlass);
    b->setAccessibilityLabel(word);
    return b;
}

class Password {
public:
    // `go` is called with what's typed (never while it says to wait).
    Password(const Password&) = delete;              // (its buttons call back into it)
    Password& operator=(const Password&) = delete;
    explicit Password(std::function<void(const std::string&)> go) : go_(std::move(go)) {
        field = std::make_shared<TextInputWidget>("");
        field->setFixedSize(236, 40);
        field->setFontSize(17);
        field->setPlaceholder(tr("Password"));
        field->setPasswordMode(true);
        field->setAutofocus(true);
        field->setOnSubmit([this](const std::string&) { submit(); });
        show = roundButton(ICON_EYE, tr("Show the password"), [this] {
            field->setPasswordMode(!field->passwordMode());
            eye_->setText(field->passwordMode() ? ICON_EYE : ICON_EYE_OFF);
            show->setAccessibilityLabel(tr(field->passwordMode() ? "Show the password" : "Hide the password"));
            field->focus();
            XApplication::requestFrame();
        }, 40, &eye_);
        arrow = roundButton(ICON_ARROW_RIGHT, tr("Sign in"), [this] { submit(); }, 40);
        arrow->setBackgroundColor(kAccent);
        // An empty space on the left as wide as the two buttons on the right, so the box
        // itself is in the middle, under the picture and the name (not the three together).
        auto row = std::make_shared<FlexRow>(Widgets{std::make_shared<Spacer>(40 + 6 + 40, 1), field, show, arrow});
        row->setGap(6);
        row->setCrossAxisAlignment(CrossAxisAlignment::Center);
        caps = text("", 13, kWarn);
        says = text("", 14, Color{1.0f, 0.55f, 0.55f, 1.0f});
        auto col = std::make_shared<FlexColumn>(Widgets{row, caps, says});
        col->setGap(8);
        col->setCrossAxisAlignment(CrossAxisAlignment::Center);
        all = col;
    }

    // Every key pressed (XApplication::setOnShortcut): a letter tells whether Caps Lock
    // is on: a capital without Shift, or a small one with it. Never takes the key.
    bool keyed(const shared::InputMessage& m) {
        if (m.type_ != shared::InputEventType::KeyPress) return false;
        const int c = m.char_value_;
        const bool shift = (m.modifiers_ & 1u) != 0;
        if (c > 0 && c < 128 && std::isalpha(c)) setCaps((std::isupper(c) != 0) != shift);
        else if (m.value_a_ == 58 && caps_known_) setCaps(!caps_on_);           // Caps Lock itself
        return false;
    }

    // Refused: what to say, and how long till the next try is taken.
    void refused(const std::string& why, uint32_t wait_s) {
        field->setText("");
        wait_ = wait_s;
        why_ = why;
        tell();
    }
    void say(const std::string& s) { why_ = s; wait_ = 0; tell(); }

    // Once a second.
    void second() {
        if (wait_ == 0) return;
        --wait_;
        tell();
    }
    [[nodiscard]] bool waiting() const noexcept { return wait_ > 0; }

    void clear() {
        field->setText("");
        field->setPasswordMode(true);
        eye_->setText(ICON_EYE);
        if (wait_ == 0) say("");
    }

    std::shared_ptr<TextInputWidget> field;
    std::shared_ptr<ButtonWidget> show, arrow;
    std::shared_ptr<TextWidget> caps, says;
    std::shared_ptr<Widget> all;

private:
    void submit() {
        if (wait_ > 0 || field->text().empty()) return;
        go_(field->text());
    }
    void setCaps(bool on) {
        caps_known_ = true;
        if (on == caps_on_ && !caps->text().empty() == on) return;
        caps_on_ = on;
        caps->setText(on ? std::string(ICON_CAPS_LOCK) + " " + tr("Caps Lock is on") : std::string());
        XApplication::requestFrame();
    }
    void tell() {
                says->setText(wait_ > 0 ? why_ + (why_.empty() ? "" : ". ") +
                                      (wait_ == 1 ? tr("Try again in 1 second") : trf("Try again in {0} seconds", {std::to_string(wait_)}))
                                : why_);
        XApplication::requestFrame();
    }

    std::function<void(const std::string&)> go_;
    std::shared_ptr<TextWidget> eye_;
    std::string why_;
    uint32_t wait_ = 0;
    bool caps_on_ = false, caps_known_ = false;
};

}  // namespace fbx::xkit::signin
