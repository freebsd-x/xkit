#pragma once

#include <cstdint>
#include <atomic>
#include <algorithm>
#include <initializer_list>

namespace fbx::xkit {

struct Color {
    float r, g, b, a;
};

// A colour from its hex code, as docs/DESIGN.md writes it: rgb(0x0060DF).
[[nodiscard]] constexpr Color rgb(uint32_t hex, float alpha = 1.0f) noexcept {
    return {static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
            static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
            static_cast<float>(hex & 0xFF) / 255.0f, alpha};
}

// The same colour, see-through: withAlpha(theme.background, 0.95f).
[[nodiscard]] constexpr Color withAlpha(Color c, float alpha) noexcept {
    return {c.r, c.g, c.b, alpha};
}

// A role's colour at `alpha` of its own: a see-through role (border, hover) stays as
// faint as it is, an opaque one becomes `alpha` (a panel at 0.97 over the desktop).
[[nodiscard]] constexpr Color tinted(Color c, float alpha) noexcept {
    return {c.r, c.g, c.b, c.a * alpha};
}

// ── Sizes by name (docs/DESIGN.md: Space, Corners, Text) ──

// Text: eight styles; weight carries the rest of the hierarchy. Choose by what the text
// is: textSize(TextRole::Caption), or TextWidget's setTextRole for size and weight.
// (Display: a page's one big line: a readout, a name, a first-run title. Hero: one
// big number or sign with room around it: a temperature, an alarm's time.)
enum class TextRole : uint8_t { Caption, Body, BodyStrong, Subtitle, Title, LargeTitle, Display, Hero };
[[nodiscard]] constexpr float textSize(TextRole s) noexcept {
    switch (s) {
    case TextRole::Caption:    return 11.0f;
    case TextRole::Body:       return 13.0f;
    case TextRole::BodyStrong: return 13.0f;
    case TextRole::Subtitle:   return 15.0f;
    case TextRole::Title:      return 18.0f;
    case TextRole::LargeTitle: return 24.0f;
    case TextRole::Display:    return 30.0f;
    case TextRole::Hero:       return 48.0f;
    }
    return 13.0f;
}
[[nodiscard]] constexpr uint16_t textWeight(TextRole s) noexcept {
    return s == TextRole::Caption || s == TextRole::Body || s == TextRole::Display || s == TextRole::Hero ? 400 : 700;
}

// Space: a 4-pixel grid, for padding, gaps and margins.
namespace space {
inline constexpr float xs = 4.0f;    // an icon and its label
inline constexpr float s = 8.0f;     // controls in a row; inside a compact button
inline constexpr float m = 12.0f;    // inside a card or a list row
inline constexpr float l = 16.0f;    // between groups; a window's inner margin
inline constexpr float xl = 24.0f;   // between sections
inline constexpr float xxl = 32.0f;  // around a page's main content, an empty state
}  // namespace space

// Corners: controls 6, cards and panels 12, pills half their height. Inside another
// rounded thing, the outer radius minus the gap (a card at 12 with 4 of padding: 8).
namespace radius {
inline constexpr float control = 6.0f;   // buttons, fields, toggles, chips
inline constexpr float card = 12.0f;     // cards, pop-ups, menus, panels
[[nodiscard]] constexpr float pill(float height) noexcept { return height / 2.0f; }
[[nodiscard]] constexpr float inside(float outer, float gap) noexcept { return outer > gap ? outer - gap : 0.0f; }
}  // namespace radius

// Around a picture, a film or a page shown for its own sake: the same in the light
// theme and the dark, since what's shown doesn't change with them.
namespace media {
inline constexpr Color stage{0.07f, 0.07f, 0.08f, 1.0f};       // behind it
inline constexpr Color bar{0.12f, 0.12f, 0.14f, 1.0f};         // a bar or a panel beside it or over it
inline constexpr Color scrim{0.0f, 0.0f, 0.0f, 0.72f};         // laid over it, under a note or a label
inline constexpr Color onMedia{1.0f, 1.0f, 1.0f, 1.0f};        // text and signs on any of the three
inline constexpr Color onMediaDim{0.7f, 0.7f, 0.7f, 1.0f};     // the quieter ones
}  // namespace media

// Nothing drawn: a background taken away, a button that's only its label.
inline constexpr Color kTransparent{0.0f, 0.0f, 0.0f, 0.0f};

// A colour by its role rather than its value: a widget given one
// (setColor(ThemeRole::TextSecondary), setBackgroundColor(ThemeRole::Surface))
// takes the theme's colour each time it paints, so it follows a switch of
// dark mode or accent, and an accent learnt after the screen was built.
enum class ThemeRole : uint8_t {
    None, Background, Surface, Text, Accent, SurfaceRaised, Border, TextSecondary,
    AccentFill, OnAccent, Success, Warning, Danger, DangerFill, OnDanger, AccentText, AccentSubtle,
    Hover, Pressed,
};

// The colour roles of docs/DESIGN.md ("Colour"). Pick a colour by what it is
// for; don't type one in. A role that's missing belongs here, not in an app.
struct Theme {
    Color background;      // the window behind everything
    Color surface;         // cards, lists, fields
    Color text;            // body text, titles
    Color accent;          // the user's accent: selection, links, focus, toggles
    // (Added after the first four, which keep their places.)
    Color surfaceRaised;   // menus, pop-ups, dialogs (with a shadow)
    Color border;          // separators, field outlines
    Color textSecondary;   // captions, hints, disabled labels
    Color accentFill;      // the main button's fill: the accent, deep enough for onAccent
    Color onAccent;        // text and icons on accentFill
    Color success;         // done, connected, charging
    Color warning;         // needs attention soon
    Color danger;          // errors, deleting, battery low
    Color dangerFill;      // a destructive button's fill (Remove, Kill, Log Out)
    Color onDanger;        // text and icons on dangerFill
    Color accentText;      // the accent as text (links, a highlighted word): readable where accent isn't
    Color accentSubtle;    // a selected row or day: a quiet accent, with `text` on it
    Color hover;           // laid over a control under the pointer, or a quiet button's fill
    Color pressed;         // laid over a control held down, or a chosen one (a tab, an emoji)

    [[nodiscard]] constexpr Color get(ThemeRole role) const noexcept;
};

constexpr Color Theme::get(ThemeRole role) const noexcept {
    switch (role) {
    case ThemeRole::Background:    return background;
    case ThemeRole::Surface:       return surface;
    case ThemeRole::Text:          return text;
    case ThemeRole::Accent:        return accent;
    case ThemeRole::SurfaceRaised: return surfaceRaised;
    case ThemeRole::Border:        return border;
    case ThemeRole::TextSecondary: return textSecondary;
    case ThemeRole::AccentFill:    return accentFill;
    case ThemeRole::OnAccent:      return onAccent;
    case ThemeRole::Success:       return success;
    case ThemeRole::Warning:       return warning;
    case ThemeRole::Danger:        return danger;
    case ThemeRole::DangerFill:    return dangerFill;
    case ThemeRole::OnDanger:      return onDanger;
    case ThemeRole::AccentText:    return accentText;
    case ThemeRole::AccentSubtle:  return accentSubtle;
    case ThemeRole::Hover:         return hover;
    case ThemeRole::Pressed:       return pressed;
    case ThemeRole::None:          break;
    }
    return {0, 0, 0, 0};
}

// Three system accent presets matching Settings UI: Blue, Purple, Orange.
// Indices must match ThemeSetRequest::accent_idx_ in protocol.h.
inline constexpr Color kAccentPresets[3] = {
    {0.04f, 0.52f, 1.00f, 1.0f},  // 0: Blue   #0A84FF
    {0.75f, 0.35f, 0.95f, 1.0f},  // 1: Purple #BF5AF2
    {1.00f, 0.62f, 0.04f, 1.0f},  // 2: Orange #FF9F0A
};

// Each accent's button fill, and what's written on it. White on Blue and on
// Purple is only 3.6:1, under the 4.5:1 text needs, so their fills are deeper;
// Orange is light, so it keeps its colour and takes dark text.
inline constexpr Color kAccentFills[3] = {rgb(0x0060DF), rgb(0x9B3CC9), rgb(0xFF9F0A)};
inline constexpr Color kOnAccents[3]   = {rgb(0xFFFFFF), rgb(0xFFFFFF), rgb(0x1A1A1A)};

// The accent as text needs 4.5:1 on every surface: lighter on dark, deeper on
// light (Blue itself is 3.5:1 on a raised navy card). A selection is the accent
// blended into the surface, quiet enough for ordinary text on it.
inline constexpr Color kAccentTextDark[3]    = {rgb(0x409FFF), rgb(0xCB79F4), rgb(0xFF9F0A)};
inline constexpr Color kAccentTextLight[3]   = {rgb(0x086BCF), rgb(0x9948C2), rgb(0x995F06)};
inline constexpr Color kAccentSubtleDark[3]  = {rgb(0x1B4578), rgb(0x553874), rgb(0x694E29)};
inline constexpr Color kAccentSubtleLight[3] = {rgb(0xD8EBFF), rgb(0xF5E5FD), rgb(0xFFF0D8)};

class ThemeManager {
public:
    static ThemeManager& getInstance() noexcept {
        static ThemeManager instance;
        return instance;
    }

    [[nodiscard]] const Theme& getCurrentTheme() const noexcept {
        return is_dark_mode_ ? dark_theme_ : light_theme_;
    }

    // One theme by name, whichever is current: for UI that is drawn dark (or
    // light) in both modes, such as the shell until its panels follow a switch.
    [[nodiscard]] const Theme& theme(bool dark) const noexcept {
        return dark ? dark_theme_ : light_theme_;
    }

    void setDarkMode(bool dark) noexcept {
        if (keep_dark_) return;
        is_dark_mode_ = dark;
    }

    // For UI drawn dark in both modes (the shell, whose panels are navy): the
    // current theme stays the dark one, whatever the mode; the accent follows.
    void keepDark() noexcept { keep_dark_ = true; is_dark_mode_ = true; }

    // The colour a role has in the current theme.
    [[nodiscard]] Color colorOf(ThemeRole role) const noexcept { return getCurrentTheme().get(role); }

    // What an app window is cleared to before it paints: the theme's window
    // background. (Light theme apps sat on the dark theme's navy — white cards
    // on a dark window.) The dark navy stays the dark theme's.
    [[nodiscard]] Color windowBackground() const noexcept {
        return is_dark_mode_ ? Color{0.05f, 0.05f, 0.10f, 1.0f} : light_theme_.background;
    }

    [[nodiscard]] bool isDarkMode() const noexcept {
        return is_dark_mode_;
    }

    // idx: 0=Blue, 1=Purple, 2=Orange (matches Settings UI and protocol.h).
    void setAccentIndex(int idx) noexcept {
        if (idx < 0 || idx > 2) return;
        accent_idx_ = idx;
        for (Theme* t : {&dark_theme_, &light_theme_}) {
            t->accent     = kAccentPresets[idx];
            t->accentFill = kAccentFills[idx];
            t->onAccent   = kOnAccents[idx];
        }
        dark_theme_.accentText    = kAccentTextDark[idx];
        dark_theme_.accentSubtle  = kAccentSubtleDark[idx];
        light_theme_.accentText   = kAccentTextLight[idx];
        light_theme_.accentSubtle = kAccentSubtleLight[idx];
    }

    [[nodiscard]] int accentIndex() const noexcept { return accent_idx_; }

private:
    ThemeManager() noexcept = default;

    std::atomic<bool> is_dark_mode_{true};   // matches the compositor default (dark)
    std::atomic<bool> keep_dark_{false};
    int accent_idx_{0};

    Theme light_theme_ = {
        .background    = {0.95f, 0.95f, 0.95f, 1.0f},
        .surface       = {1.00f, 1.00f, 1.00f, 1.0f},
        .text          = {0.10f, 0.10f, 0.10f, 1.0f},
        .accent        = kAccentPresets[0],
        .surfaceRaised = rgb(0xFFFFFF),
        .border        = {0.0f, 0.0f, 0.0f, 0.12f},
        .textSecondary = rgb(0x5C5C66),
        .accentFill    = kAccentFills[0],
        .onAccent      = kOnAccents[0],
        .success       = rgb(0x177A3A),
        .warning       = rgb(0x8A6100),
        .danger        = rgb(0xC62828),
        .dangerFill    = rgb(0xC62828),
        .onDanger      = rgb(0xFFFFFF),
        .accentText    = kAccentTextLight[0],
        .accentSubtle  = kAccentSubtleLight[0],
        .hover         = {0.0f, 0.0f, 0.0f, 0.06f},
        .pressed       = {0.0f, 0.0f, 0.0f, 0.10f},
    };

    Theme dark_theme_ = {
        // Navy, as the shell and the window behind every app already were (the
        // first neutral greys sat as grey cards on navy).
        .background    = rgb(0x161A24),
        .surface       = rgb(0x232838),
        .text          = {0.90f, 0.90f, 0.90f, 1.0f},
        .accent        = kAccentPresets[0],
        .surfaceRaised = rgb(0x2C3244),
        .border        = {1.0f, 1.0f, 1.0f, 0.10f},
        .textSecondary = rgb(0x9A9AA6),
        .accentFill    = kAccentFills[0],
        .onAccent      = kOnAccents[0],
        .success       = rgb(0x4CD97F),
        .warning       = rgb(0xF2B833),
        .danger        = rgb(0xEB7A7A),
        .dangerFill    = rgb(0x9E3030),
        .onDanger      = rgb(0xFFFFFF),
        .accentText    = kAccentTextDark[0],
        .accentSubtle  = kAccentSubtleDark[0],
        .hover         = {1.0f, 1.0f, 1.0f, 0.08f},
        .pressed       = {1.0f, 1.0f, 1.0f, 0.14f},
    };
};

} // namespace fbx::xkit
