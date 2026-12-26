// The theme's colour roles (docs/DESIGN.md, "Colour"): every text-like role
// reads on every surface, in both themes and with each accent.
#include "xkit/theme.h"
#include "xkit/widget.h"
#include "xkit/render_node.h"
#include <gtest/gtest.h>
#include <cmath>
#include <string>
#include <functional>
#include <memory>

namespace fbx::xkit::testing {
namespace {

double linear(float c) {
    return c <= 0.03928f ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double wcagLuminance(Color c) {
    return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b);
}
// WCAG contrast ratio, 1 to 21.
double contrast(Color a, Color b) {
    const double la = wcagLuminance(a), lb = wcagLuminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

// Puts the theme back as the other tests expect it.
struct ThemeTest : ::testing::Test {
    ThemeManager& tm = ThemeManager::getInstance();
    void TearDown() override { tm.setDarkMode(true); tm.setAccentIndex(0); }
};

TEST_F(ThemeTest, RgbReadsAHexCode) {
    const Color c = rgb(0x0060DF);
    EXPECT_FLOAT_EQ(c.r, 0.0f);
    EXPECT_NEAR(c.g, 0x60 / 255.0f, 1e-6);
    EXPECT_NEAR(c.b, 0xDF / 255.0f, 1e-6);
    EXPECT_FLOAT_EQ(c.a, 1.0f);
    EXPECT_FLOAT_EQ(rgb(0xFFFFFF, 0.5f).a, 0.5f);
}

// Body text needs 4.5:1 against what's behind it.
TEST_F(ThemeTest, TextRolesReadOnEverySurface) {
    for (bool dark : {true, false}) {
        tm.setDarkMode(dark);
        const Theme& t = tm.getCurrentTheme();
        const std::pair<const char*, Color> fronts[] = {
            {"text", t.text}, {"textSecondary", t.textSecondary},
            {"success", t.success}, {"warning", t.warning}, {"danger", t.danger}};
        const std::pair<const char*, Color> backs[] = {
            {"background", t.background}, {"surface", t.surface},
            {"surfaceRaised", t.surfaceRaised}, {"windowBackground", tm.windowBackground()}};
        for (auto [fn, f] : fronts)
            for (auto [bn, b] : backs)
                EXPECT_GE(contrast(f, b), 4.5)
                    << (dark ? "dark: " : "light: ") << fn << " on " << bn;
    }
}

TEST_F(ThemeTest, OnAccentReadsOnEachAccentFill) {
    for (int i = 0; i < 3; ++i) {
        tm.setAccentIndex(i);
        for (bool dark : {true, false}) {
            tm.setDarkMode(dark);
            const Theme& t = tm.getCurrentTheme();
            EXPECT_GE(contrast(t.onAccent, t.accentFill), 4.5) << "accent " << i;
        }
    }
}

TEST_F(ThemeTest, OnDangerReadsOnDangerFill) {
    for (bool dark : {true, false}) {
        const Theme& t = tm.theme(dark);
        EXPECT_GE(contrast(t.onDanger, t.dangerFill), 4.5) << (dark ? "dark" : "light");
    }
    // The shell, always dark, writes its usual text colour on it too.
    EXPECT_GE(contrast(tm.theme(true).text, tm.theme(true).dangerFill), 4.5);
}

TEST_F(ThemeTest, WithAlphaKeepsTheColour) {
    const Color c = withAlpha(rgb(0x161A24), 0.5f);
    EXPECT_FLOAT_EQ(c.r, rgb(0x161A24).r);
    EXPECT_FLOAT_EQ(c.a, 0.5f);
}

// With each accent, its text reads on every surface, and a selection
// (accentSubtle) carries ordinary text.
TEST_F(ThemeTest, AccentTextAndSelectionReadWithEachAccent) {
    for (int i = 0; i < 3; ++i) {
        tm.setAccentIndex(i);
        for (bool dark : {true, false}) {
            const Theme& t = tm.theme(dark);
            const char* mode = dark ? "dark" : "light";
            for (Color back : {t.background, t.surface, t.surfaceRaised})
                EXPECT_GE(contrast(t.accentText, back), 4.5) << mode << " accent " << i;
            EXPECT_GE(contrast(t.text, t.accentSubtle), 4.5) << mode << " accent " << i;
        }
        EXPECT_GE(contrast(tm.theme(true).accentText, tm.windowBackground()), 4.5) << "accent " << i;
    }
}

// The plain accents can't carry white text: that's why accentFill exists.
TEST_F(ThemeTest, BlueAndPurpleAreTooLightForWhiteText) {
    EXPECT_LT(contrast(rgb(0xFFFFFF), kAccentPresets[0]), 4.5);
    EXPECT_LT(contrast(rgb(0xFFFFFF), kAccentPresets[1]), 4.5);
}

TEST_F(ThemeTest, ChangingTheAccentChangesItsFillInBothThemes) {
    tm.setAccentIndex(2);
    for (bool dark : {true, false}) {
        tm.setDarkMode(dark);
        const Theme& t = tm.getCurrentTheme();
        EXPECT_FLOAT_EQ(t.accent.g, kAccentPresets[2].g);
        EXPECT_FLOAT_EQ(t.accentFill.g, kAccentFills[2].g);
        EXPECT_FLOAT_EQ(t.onAccent.r, kOnAccents[2].r);
    }
}

TEST_F(ThemeTest, ATheme_ByName_IsTheSameWhicheverModeIsCurrent) {
    tm.setDarkMode(false);
    EXPECT_EQ(&tm.theme(true), &tm.theme(true));
    const Color dark_text = tm.theme(true).text;
    EXPECT_GT(dark_text.r, 0.5f);                    // light text: the dark theme's
    EXPECT_LT(tm.getCurrentTheme().text.r, 0.5f);    // while the light one is current
    tm.setDarkMode(true);
    EXPECT_EQ(&tm.theme(true), &tm.getCurrentTheme());
}

// A colour given by role follows the accent as it changes, with no rebuild:
// the shell builds its panels before it learns the user's accent.
TEST_F(ThemeTest, ARoleFollowsTheAccentWithoutARebuild) {
    tm.setAccentIndex(0);
    auto label = std::make_shared<TextWidget>("Link", 13.0f);
    label->setColor(ThemeRole::AccentText);
    auto box = std::make_shared<ContainerWidget>(label);
    box->setBackgroundColor(ThemeRole::AccentSubtle, 0.5f);
    auto el = box->createElement();
    el->mount(nullptr);
    auto node = el->getRenderNode();
    const RenderText* text = nullptr;
    std::function<void(const RenderNode&)> find = [&](const RenderNode& n) {
        if (!text) text = dynamic_cast<const RenderText*>(&n);
        for (const auto& c : n.children()) find(*c);
    };
    find(*node);
    ASSERT_NE(text, nullptr);
    const Color behind{0, 0, 0, 1};

    EXPECT_FLOAT_EQ(node->background().b, kAccentSubtleDark[0].b);
    EXPECT_FLOAT_EQ(node->background().a, 0.5f);
    EXPECT_FLOAT_EQ(text->effectiveColor(tm.getCurrentTheme(), behind).b, kAccentTextDark[0].b);

    tm.setAccentIndex(2);   // as when the server's answer arrives, or the user picks Orange
    EXPECT_FLOAT_EQ(node->background().r, kAccentSubtleDark[2].r);
    EXPECT_FLOAT_EQ(text->effectiveColor(tm.getCurrentTheme(), behind).g, kAccentTextDark[2].g);
    EXPECT_FLOAT_EQ(label->color().g, kAccentTextDark[2].g);

    label->setColor(Color{1, 0, 0, 1});   // a plain colour again drops the role
    EXPECT_EQ(label->colorRole(), ThemeRole::None);
}

TEST_F(ThemeTest, EveryRoleHasItsColour) {
    const Theme& t = tm.theme(true);
    EXPECT_FLOAT_EQ(t.get(ThemeRole::TextSecondary).r, t.textSecondary.r);
    EXPECT_FLOAT_EQ(t.get(ThemeRole::DangerFill).r, t.dangerFill.r);
    EXPECT_FLOAT_EQ(t.get(ThemeRole::AccentSubtle).b, t.accentSubtle.b);
    EXPECT_FLOAT_EQ(t.get(ThemeRole::None).a, 0.0f);
    EXPECT_FLOAT_EQ(t.get(ThemeRole::Hover).a, t.hover.a);
    EXPECT_FLOAT_EQ(t.get(ThemeRole::Pressed).a, t.pressed.a);
    // Hover and pressed are laid over what's there: see-through, pressed the stronger.
    for (bool dark : {true, false}) {
        const Theme& m = ThemeManager::getInstance().theme(dark);
        EXPECT_GT(m.hover.a, 0.0f);
        EXPECT_LT(m.hover.a, m.pressed.a);
        EXPECT_LT(m.pressed.a, 0.25f);
    }
}

TEST_F(ThemeTest, BordersAreFaint) {
    for (bool dark : {true, false}) {
        tm.setDarkMode(dark);
        const Color b = tm.getCurrentTheme().border;
        EXPECT_GT(b.a, 0.0f);
        EXPECT_LE(b.a, 0.15f);
    }
}

// A see-through role as a background stays as faint as it is: hover is a tint laid
// over a control, not a white box; an opaque role takes the alpha given.
TEST(ThemeRoles, ASeeThroughRoleStaysFaintAsABackground) {
    const Theme& t = ThemeManager::getInstance().getCurrentTheme();
    auto quiet = std::make_shared<ContainerWidget>();
    quiet->setBackgroundColor(ThemeRole::Hover);
    EXPECT_FLOAT_EQ(quiet->backgroundColor().a, t.hover.a);
    auto el = quiet->createElement();
    el->mount(nullptr);
    EXPECT_FLOAT_EQ(el->getRenderNode()->background().a, t.hover.a);

    auto panel = std::make_shared<ContainerWidget>();
    panel->setBackgroundColor(ThemeRole::Background, 0.97f);
    EXPECT_FLOAT_EQ(panel->backgroundColor().a, 0.97f);
    EXPECT_FLOAT_EQ(panel->backgroundColor().r, t.background.r);
    EXPECT_FLOAT_EQ(tinted(t.border, 0.5f).a, t.border.a * 0.5f);
}


// The sizes by name are the design guide's: eight text styles, a 4-pixel grid of space,
// two radii and the pill.
TEST(ThemeSizes, TheGuidesNamedSizes) {
    EXPECT_FLOAT_EQ(textSize(TextRole::Caption), 11.0f);
    EXPECT_FLOAT_EQ(textSize(TextRole::Body), 13.0f);
    EXPECT_FLOAT_EQ(textSize(TextRole::Subtitle), 15.0f);
    EXPECT_FLOAT_EQ(textSize(TextRole::Title), 18.0f);
    EXPECT_FLOAT_EQ(textSize(TextRole::LargeTitle), 24.0f);
    EXPECT_FLOAT_EQ(textSize(TextRole::Display), 30.0f);
    EXPECT_FLOAT_EQ(textSize(TextRole::Hero), 48.0f);
    EXPECT_EQ(textWeight(TextRole::Body), 400);
    EXPECT_EQ(textWeight(TextRole::BodyStrong), 700);
    for (float v : {space::xs, space::s, space::m, space::l, space::xl, space::xxl})
        EXPECT_FLOAT_EQ(std::fmod(v, 4.0f), 0.0f) << v;
    EXPECT_FLOAT_EQ(radius::control, 6.0f);
    EXPECT_FLOAT_EQ(radius::card, 12.0f);
    EXPECT_FLOAT_EQ(radius::pill(28.0f), 14.0f);
    EXPECT_FLOAT_EQ(radius::inside(radius::card, 4.0f), 8.0f);
    EXPECT_FLOAT_EQ(radius::inside(6.0f, 8.0f), 0.0f);
}

TEST(ThemeSizes, ATextRoleSetsSizeAndWeight) {
    TextWidget heading("Bluetooth", TextRole::Subtitle);
    EXPECT_FLOAT_EQ(heading.font_size(), 15.0f);
    TextWidget note("", 20.0f);
    note.setTextRole(TextRole::Caption);
    EXPECT_FLOAT_EQ(note.font_size(), 11.0f);
}
}  // namespace
}  // namespace fbx::xkit::testing
