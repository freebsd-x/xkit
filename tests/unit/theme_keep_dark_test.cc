// ThemeManager::keepDark(): UI drawn dark in both modes (the shell) stays on the
// dark theme when the user switches to light; the accent still follows.
// (Its own program: keepDark() can't be undone.)
#include "xkit/theme.h"
#include <gtest/gtest.h>

using namespace fbx::xkit;

TEST(ThemeKeepDark, StaysDarkAndFollowsTheAccent) {
    auto& tm = ThemeManager::getInstance();
    tm.setDarkMode(false);
    EXPECT_FALSE(tm.isDarkMode());
    tm.keepDark();
    EXPECT_TRUE(tm.isDarkMode());
    tm.setDarkMode(false);   // the user picks Light
    EXPECT_TRUE(tm.isDarkMode());
    EXPECT_EQ(&tm.getCurrentTheme(), &tm.theme(true));
    tm.setAccentIndex(1);
    EXPECT_FLOAT_EQ(tm.colorOf(ThemeRole::AccentText).r, kAccentTextDark[1].r);
}
