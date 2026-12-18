#include "xkit/a11y_phrasing.h"
#include "shared/icons.h"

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

void append(std::string& out, std::string_view piece) {
    if (piece.empty()) return;
    if (!out.empty()) out += ", ";
    out += piece;
}
}  // namespace

std::string roleWord(std::string_view role) noexcept {
    if (eq(role, "Button"))    return "button";
    if (eq(role, "TextInput")) return "text field";
    if (eq(role, "TextArea"))  return "text area";
    if (eq(role, "Checkbox"))  return "checkbox";
    if (eq(role, "Switch"))    return "switch";
    if (eq(role, "Slider"))    return "slider";
    if (eq(role, "Radio"))     return "radio button";
    if (eq(role, "Image"))     return "image";
    if (eq(role, "ListItem"))  return "list item";
    // Static / structural roles are spoken as their label alone.
    if (eq(role, "Label") || eq(role, "Text") || eq(role, "Container") ||
        role.empty())
        return "";
    return lower(role);
}

std::string describe(const NodeDesc& n) noexcept {
    std::string out;
    std::string rw = roleWord(n.role);

    // Label, then role word. A structural role with no role word speaks the
    // label alone; a control with no label speaks its role word alone.
    if (!n.label.empty()) out = withoutLeadingIcon(n.label);
    append(out, rw);

    // State / value.
    if (eq(n.role, "Checkbox")) {
        if (n.checked == 1) append(out, "checked");
        else if (n.checked == 0) append(out, "unchecked");
    } else if (eq(n.role, "Switch")) {
        if (n.checked == 1) append(out, "on");
        else if (n.checked == 0) append(out, "off");
    } else if (eq(n.role, "Radio")) {
        if (n.checked == 1) append(out, "selected");
        else if (n.checked == 0) append(out, "not selected");
    } else if (eq(n.role, "TextInput")) {
        append(out, n.value.empty() ? "blank" : n.value);
    } else if (!n.value.empty()) {
        append(out, n.value);   // slider position, etc.
    }

    if (n.disabled) append(out, "dimmed");

    if (n.pos > 0 && n.setsize > 0)
        append(out, std::to_string(n.pos) + " of " + std::to_string(n.setsize));

    return out;
}

}  // namespace fbx::xkit::a11y
