// The video surface's sound ring (clocked_ring.h): what it writes plays once.
// The mixer here does what the audio service's does with a clocked stream: reads
// a block from where it is, silences it, and counts it as played.
#include "../../src/clocked_ring.h"
#include <gtest/gtest.h>
#include <vector>

using fbx::xkit::ClockedRing;

namespace {

struct Mixer {
    std::vector<uint8_t> mem;
    explicit Mixer(size_t samples) : mem(sizeof(fbx::shared::AudioRingHeader) + samples * sizeof(int16_t)) {}
    fbx::shared::AudioRingHeader* head() { return reinterpret_cast<fbx::shared::AudioRingHeader*>(mem.data()); }
    int16_t* ring() { return reinterpret_cast<int16_t*>(mem.data() + sizeof(fbx::shared::AudioRingHeader)); }
    size_t n() const { return (mem.size() - sizeof(fbx::shared::AudioRingHeader)) / sizeof(int16_t); }
    // One block heard: how many of its samples weren't silent.
    size_t play(size_t block) {
        size_t heard = 0;
        for (size_t i = 0; i < block; ++i) {
            int16_t& s = ring()[(head()->played_samples + i) % n()];
            if (s != 0) ++heard;
            s = 0;
        }
        head()->played_samples += block;
        return heard;
    }
};

constexpr size_t kRing = 8192, kBlock = 512, kLead = 256;

}  // namespace

TEST(ClockedRing, WhatIsWrittenPlaysOnceThenSilence) {
    Mixer m(kRing);
    ClockedRing r(m.mem.data(), m.mem.size());
    std::vector<int16_t> tone(3000, 1000);
    ASSERT_EQ(r.write(tone.data(), tone.size(), 1.0f, kLead), tone.size());
    size_t heard = 0;
    for (int i = 0; i < 12; ++i) heard += m.play(kBlock);   // one way round
    EXPECT_EQ(heard, tone.size());
    for (int i = 0; i < 64; ++i)                             // and four more: nothing again
        EXPECT_EQ(m.play(kBlock), 0u) << "block " << i << ": the sound came round again";
}

TEST(ClockedRing, APauseLeavesNothingAheadToHear) {
    Mixer m(kRing);
    ClockedRing r(m.mem.data(), m.mem.size());
    std::vector<int16_t> tone(4000, 1000);
    r.write(tone.data(), tone.size(), 1.0f, kLead);
    EXPECT_GT(m.play(kBlock), 0u);
    r.silenceAhead();                                        // paused
    for (int i = 0; i < 32; ++i) EXPECT_EQ(m.play(kBlock), 0u);
}

TEST(ClockedRing, AfterAPauseSoundStartsJustAheadOfWhatPlays) {
    Mixer m(kRing);
    ClockedRing r(m.mem.data(), m.mem.size());
    std::vector<int16_t> tone(1000, 1000);
    r.write(tone.data(), tone.size(), 1.0f, kLead);
    for (int i = 0; i < 6; ++i) m.play(kBlock);
    r.silenceAhead();
    for (int i = 0; i < 6; ++i) m.play(kBlock);              // a while, paused
    r.write(tone.data(), tone.size(), 1.0f, kLead);          // playing again
    EXPECT_EQ(m.play(kLead), 0u);                            // the lead, silent
    EXPECT_EQ(m.play(tone.size()), tone.size());             // then all of it, straight away
}

TEST(ClockedRing, NeverOverwritesWhatHasntPlayed) {
    Mixer m(kRing);
    ClockedRing r(m.mem.data(), m.mem.size());
    std::vector<int16_t> lots(kRing * 2, 1000);
    const size_t fit = r.write(lots.data(), lots.size(), 1.0f, kLead);
    EXPECT_LT(fit, kRing - kLead);
    EXPECT_EQ(r.write(lots.data(), 10, 1.0f, kLead), 0u);    // full: nothing more until some plays
    m.play(kBlock);
    EXPECT_EQ(r.write(lots.data(), kBlock, 1.0f, kLead), kBlock);
}

TEST(ClockedRing, TheGainIsApplied) {
    Mixer m(kRing);
    ClockedRing r(m.mem.data(), m.mem.size());
    const int16_t s[2] = {1000, -1000};
    r.write(s, 2, 0.5f, 0);
    EXPECT_EQ(m.ring()[0], 500);
    EXPECT_EQ(m.ring()[1], -500);
}

TEST(ClockedRing, AStreamKeptAheadHasNoHoles) {
    // As AudioStream does: topped up to a little ahead, between the mixer's blocks.
    constexpr uint64_t kAhead = 1500;
    Mixer m(kRing);
    ClockedRing r(m.mem.data(), m.mem.size());
    std::vector<int16_t> tone(kRing, 1000);
    auto topUp = [&] { if (r.ahead() < kAhead) r.write(tone.data(), kAhead - r.ahead(), 1.0f, kLead); };
    EXPECT_EQ(r.ahead(), 0u);
    m.play(kBlock);                                          // (it plays already, silent)
    topUp();
    EXPECT_EQ(r.ahead(), kAhead + kLead);
    m.play(kLead);
    for (int i = 0; i < 200; ++i) {
        topUp();
        EXPECT_LE(r.ahead(), kAhead + kLead);
        ASSERT_EQ(m.play(kBlock), kBlock) << "a hole in block " << i;
    }
}
