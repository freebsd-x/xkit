// Sound at another speed: as long as that makes it, and at the pitch it had.
#include "xkit/time_stretch.h"
#include <cmath>
#include <gtest/gtest.h>
#include <numbers>

using fbx::xkit::TimeStretch;

namespace {
constexpr int kRate = 44100;
std::vector<int16_t> tone(double hz, double seconds) {
    std::vector<int16_t> v;
    for (int i = 0; i < static_cast<int>(seconds * kRate); ++i) {
        const auto s = static_cast<int16_t>(12000 * std::sin(2 * std::numbers::pi * hz * i / kRate));
        v.push_back(s);
        v.push_back(s);
    }
    return v;
}
double pitch(const std::vector<int16_t>& v) {
    int up = 0;
    for (size_t i = 2; i < v.size(); i += 2) up += v[i - 2] < 0 && v[i] >= 0;
    return up / (static_cast<double>(v.size()) / 2 / kRate);
}
std::vector<int16_t> played(const std::vector<int16_t>& in, double rate) {
    TimeStretch t(kRate);
    t.reset(rate);
    std::vector<int16_t> out;
    for (size_t at = 0; at < in.size(); at += 2048) t.feed(in.data() + at, std::min<size_t>(2048, in.size() - at) / 2, out);
    return out;
}
}  // namespace

TEST(TimeStretch, AsLongAsTheSpeedMakesItAtItsOwnPitch) {
    const auto in = tone(440, 4);
    for (const double rate : {0.5, 0.75, 1.25, 1.5, 2.0, 3.0}) {
        const auto out = played(in, rate);
        EXPECT_NEAR(4.0 / rate, static_cast<double>(out.size()) / 2 / kRate, 0.15) << rate;
        EXPECT_NEAR(440, pitch(out), 8) << rate;
    }
}

TEST(TimeStretch, NoClicksWhereThePiecesMeet) {
    const auto out = played(tone(440, 2), 1.5);
    int jump = 0;
    for (size_t i = 2; i < out.size(); i += 2) jump = std::max(jump, std::abs(out[i] - out[i - 2]));
    EXPECT_LT(jump, 1600);   // (the tone itself moves 750 at most)
}

TEST(TimeStretch, SilenceAndLittleAreFine) {
    EXPECT_TRUE(played({}, 2).empty());
    const auto out = played(std::vector<int16_t>(kRate * 2), 2);
    EXPECT_FALSE(out.empty());
    for (const int16_t s : out) ASSERT_EQ(0, s);
}
