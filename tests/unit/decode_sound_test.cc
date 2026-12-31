// A sound file's bytes made samples (media_file.h's decodeSound), for a page's Web Audio.

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <numbers>
#include <string>

#include "xkit/media_file.h"

namespace {

// A WAV file of 16-bit sound: channel c a sine of (c + 1) * 441 Hz, half as loud as can be.
std::string wav(int rate, int channels, int frames) {
    std::string out;
    const auto u32 = [&](uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](int v) { const auto s = static_cast<int16_t>(v); out.append(reinterpret_cast<const char*>(&s), 2); };
    const auto bytes = static_cast<uint32_t>(frames * channels * 2);
    out += "RIFF"; u32(36 + bytes); out += "WAVEfmt "; u32(16);
    u16(1); u16(channels); u32(static_cast<uint32_t>(rate)); u32(static_cast<uint32_t>(rate * channels * 2)); u16(channels * 2); u16(16);
    out += "data"; u32(bytes);
    for (int i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c) u16(static_cast<int>(std::lround(16384 * std::sin(2 * std::numbers::pi * 441 * (c + 1) * i / rate))));
    return out;
}

TEST(DecodeSound, WavAsItIs) {
    std::vector<std::vector<float>> got;
    std::string error;
    ASSERT_TRUE(fbx::xkit::decodeSound(wav(44100, 2, 4410), 44100, got, error)) << error;
    ASSERT_EQ(2u, got.size());
    ASSERT_EQ(4410u, got[0].size());
    EXPECT_NEAR(0.5, got[0][25], 1e-3);       // (a quarter of 100 frames)
    EXPECT_NEAR(0, got[1][25], 1e-3);
    EXPECT_NEAR(-0.5, got[0][75], 1e-3);
}

TEST(DecodeSound, OneSpeakerAtAnotherRate) {
    std::vector<std::vector<float>> got;
    std::string error;
    ASSERT_TRUE(fbx::xkit::decodeSound(wav(22050, 1, 22050), 48000, got, error)) << error;
    ASSERT_EQ(1u, got.size());
    EXPECT_NEAR(48000, static_cast<double>(got[0].size()), 40);
    double top = 0;
    for (size_t i = 10000; i < 20000; ++i) top = std::max(top, static_cast<double>(std::abs(got[0][i])));
    EXPECT_NEAR(0.5, top, 0.01);
}

// A small file that comes to more than there's room for: refused, and nothing of it kept.
TEST(DecodeSound, TooLong) {
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
    // (100 million samples: seconds as it's built for use, a quarter of an hour with the sanitizers.)
    GTEST_SKIP() << "too slow with the sanitizers";
#endif
#endif
    std::vector<std::vector<float>> got;
    std::string error;
    EXPECT_FALSE(fbx::xkit::decodeSound(wav(3000, 1, 3000 * 140), 768000, got, error));   // (140 s: 107 million)
    EXPECT_EQ("too long", error);
    EXPECT_TRUE(got.empty());
}

TEST(DecodeSound, RatesOnlyForSound) {
    std::vector<std::vector<float>> got;
    std::string error;
    for (const int rate : {0, -44100, 2999, 768001, 2147483647}) {
        error.clear();
        EXPECT_FALSE(fbx::xkit::decodeSound(wav(44100, 1, 1000), rate, got, error)) << rate;
        EXPECT_EQ("not a rate for sound", error);
    }
    EXPECT_TRUE(fbx::xkit::decodeSound(wav(44100, 1, 1000), 3000, got, error)) << error;
}

TEST(DecodeSound, WhatIsntSound) {
    std::vector<std::vector<float>> got;
    std::string error;
    EXPECT_FALSE(fbx::xkit::decodeSound("this isn't a sound at all, whatever it's called", 44100, got, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(fbx::xkit::decodeSound({}, 44100, got, error));
    EXPECT_FALSE(fbx::xkit::decodeSound(wav(44100, 1, 100).substr(0, 30), 44100, got, error));
    EXPECT_TRUE(got.empty());
}

}  // namespace
