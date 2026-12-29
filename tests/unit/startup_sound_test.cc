// The start-up sound (AudioPlayer::startupSound): made from tones, so what's checked is
// what it's made to be: its length, how loud, that it begins and ends in silence with no
// click, and that it's the same every time.
#include "xkit/audio_player.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>

namespace {

using fbx::xkit::AudioPlayer;
constexpr size_t kRate = 44100;

TEST(StartupSound, IsAboutThreeAndAHalfSecondsOfStereo) {
    const auto s = AudioPlayer::startupSound();
    EXPECT_EQ(s.size() % 2, 0u);
    EXPECT_NEAR(static_cast<double>(s.size() / 2) / kRate, 3.6, 0.01);
}

TEST(StartupSound, IsHalfOfFullAtItsLoudest) {
    const auto s = AudioPlayer::startupSound();
    int peak = 0;
    for (int16_t v : s) peak = std::max(peak, std::abs(static_cast<int>(v)));
    EXPECT_NEAR(peak, 16384, 2);
}

TEST(StartupSound, SwellsInFromSilenceAndEndsInIt) {
    const auto s = AudioPlayer::startupSound();
    // The first five milliseconds: hardly anything yet.
    for (size_t i = 0; i < kRate / 200 * 2; ++i) EXPECT_LT(std::abs(static_cast<int>(s[i])), 200) << i;
    // Loudest well after it began, not at once.
    const auto loudest = static_cast<size_t>(std::max_element(s.begin(), s.end(), [](int16_t a, int16_t b) { return std::abs(a) < std::abs(b); }) - s.begin()) / 2;
    EXPECT_GT(loudest, kRate / 10);
    EXPECT_LT(loudest, kRate);
    // The last twentieth of a second is silent: the notes and their echoes are over.
    for (size_t i = s.size() - kRate / 20 * 2; i < s.size(); ++i) EXPECT_EQ(s[i], 0) << i;
}

TEST(StartupSound, HasNoClick) {
    const auto s = AudioPlayer::startupSound();
    // No step between one sample and the next larger than its highest tone can make
    // (the A above middle C's fourth partial, 1760 Hz, is far below this).
    int most = 0;
    for (size_t i = 2; i < s.size(); ++i) most = std::max(most, std::abs(static_cast<int>(s[i]) - s[i - 2]));
    EXPECT_LT(most, 2500);
}

TEST(StartupSound, LeftAndRightDifferAndItIsTheSameEachTime) {
    const auto a = AudioPlayer::startupSound(), b = AudioPlayer::startupSound();
    EXPECT_EQ(a, b);
    size_t differ = 0;
    for (size_t i = 0; i + 1 < a.size(); i += 2) differ += a[i] != a[i + 1];
    EXPECT_GT(differ, a.size() / 4);
}

}  // namespace
