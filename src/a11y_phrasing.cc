#include "xkit/a11y_phrasing.h"
#include "shared/icons.h"
#include "xkit/translator.h"

#include <algorithm>
#include <cctype>

namespace fbx::xkit::a11y {

namespace {
std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}
bool eq(std::string_view a, const char* b) { return a == b; }

// Is this byte the start of something said as a word: an ASCII letter or
// digit, or the lead byte of Latin/Greek/Cyrillic… (C2–DF) or CJK/Hangul
// (E3–EF)? Arrows, symbols (E2) and emoji (F0+) aren't.
bool wordByte(unsigned char c) {
    return std::isalnum(c) || (c >= 0xC2 && c <= 0xDF) || (c >= 0xE3 && c <= 0xEF);
}

// A caption's icon goes unsaid: "↻ Refresh" is "Refresh", "+ New Note" is
// "New Note". Only symbols set off by a space before the words; "−", "(empty)"
// and "1×" stay as they are.
std::string withoutLeadingIcon(std::string_view label) {
    // Nothing but one of our icons: by its name ("rotate left").
    for (const auto& icon : fbx::shared::kIcons)
        if (label == icon.icon) {
            std::string name = icon.name;
            for (char& c : name) if (c == '-') c = ' ';
            return name;
        }
    size_t i = 0;
    while (i < label.size() && !wordByte(static_cast<unsigned char>(label[i]))) ++i;
    if (i == 0 || i == label.size() || label[i - 1] != ' ') return std::string(label);
    return std::string(label.substr(i));
}

// Our icons are private-use characters (U+E000–U+F8FF, planes 15–16): one in
// the middle of a label ("0 B <eject>, SD Card Reader") has no sound, and a
// speech engine reads it as a code or a noise. Dropped, with the space before it.
std::string withoutIcons(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + n > s.size()) n = 1;
        unsigned cp = n == 1 ? c : c & (0x7Fu >> n);
        for (size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
        if ((n == 3 && cp >= 0xE000 && cp <= 0xF8FF) || (n == 4 && cp >= 0xF0000)) {
            while (!out.empty() && out.back() == ' ') out.pop_back();
        } else {
            out.append(s, i, n);
        }
        i += n;
    }
    return out;
}

void append(std::string& out, std::string_view piece) {
    if (piece.empty()) return;
    if (!out.empty()) out += ", ";
    out += piece;
}
}  // namespace

std::string roleWord(std::string_view role) noexcept {
    if (eq(role, "Button"))    return tr("button");
    if (eq(role, "TextInput")) return tr("text field");
    if (eq(role, "TextArea"))  return tr("text area");
    if (eq(role, "Checkbox"))  return tr("checkbox");
    if (eq(role, "Switch"))    return tr("switch");
    if (eq(role, "Slider"))    return tr("slider");
    if (eq(role, "Radio"))     return tr("radio button");
    if (eq(role, "Image"))     return tr("image");
    if (eq(role, "ListItem"))  return tr("list item");
    if (eq(role, "Dropdown"))  return tr("dropdown");
    // Static / structural roles are spoken as their label alone.
    if (eq(role, "Label") || eq(role, "Text") || eq(role, "StaticText") || eq(role, "Container") ||
        role.empty())
        return "";
    return lower(role);
}

std::string describe(const NodeDesc& n) noexcept {
    std::string out;
    std::string rw = roleWord(n.role);

    // Label, then role word. A structural role with no role word speaks the
    // label alone; a control with no label speaks its role word alone.
    if (!n.label.empty()) out = withoutIcons(withoutLeadingIcon(n.label));
    append(out, rw);

    // State / value.
    if (eq(n.role, "Checkbox")) {
        if (n.checked == 1) append(out, tr("checked"));
        else if (n.checked == 0) append(out, tr("unchecked"));
    } else if (eq(n.role, "Switch")) {
        if (n.checked == 1) append(out, tr("on"));
        else if (n.checked == 0) append(out, tr("off"));
    } else if (eq(n.role, "Radio")) {
        if (n.checked == 1) append(out, tr("selected"));
        else if (n.checked == 0) append(out, tr("not selected"));
    } else if (eq(n.role, "TextInput")) {
        append(out, n.value.empty() ? tr("blank") : n.value);
    } else if (!n.value.empty() && n.value != n.label) {
        append(out, n.value);   // slider position, etc. (a dropdown named by its choice: once)
    }

    if (n.disabled) append(out, tr("dimmed"));

    if (n.pos > 0 && n.setsize > 0)
        append(out, trf("{0} of {1}", {std::to_string(n.pos), std::to_string(n.setsize)}));

    return out;
}

}  // namespace fbx::xkit::a11y
