// The theme's colour roles (docs/DESIGN.md, "Colour"): every text-like role
// reads on every surface, in both themes and with each accent.
#include "xkit/theme.h"
#include <gtest/gtest.h>
#include <cmath>
#include <string>

namespace fbx::xkit::testing {
namespace {

double linear(float c) {
    return c <= 0.03928f ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double luminance(Color c) {
    return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b);
}
// WCAG contrast ratio, 1 to 21.
double contrast(Color a, Color b) {
    const double la = luminance(a), lb = luminance(b);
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

TEST_F(ThemeTest, BordersAreFaint) {
    for (bool dark : {true, false}) {
        tm.setDarkMode(dark);
        const Color b = tm.getCurrentTheme().border;
        EXPECT_GT(b.a, 0.0f);
        EXPECT_LE(b.a, 0.15f);
    }
}

}  // namespace
}  // namespace fbx::xkit::testing
