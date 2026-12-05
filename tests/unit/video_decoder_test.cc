// VideoDecoder's sound: written into the audio service's ring ahead of what's being played,
// and its pictures kept in time with what's played. The mixer is played here by a thread
// that moves the ring's played count on at 44100 Hz, as the audio service does.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>

#include "shared/protocol.h"
#include "xkit/video_decoder.h"

using namespace fbx;

namespace {

int openClip() { return ::open(XKIT_TEST_DATA "/tone.mp4", O_RDONLY | O_CLOEXEC); }

}  // namespace

TEST(VideoDecoder, OpensAClipWithSound) {
    const int fd = openClip();
    ASSERT_GE(fd, 0);
    xkit::VideoDecoder d;
    ASSERT_TRUE(d.open(fd, "tone.mp4"));
    ::close(fd);
    EXPECT_EQ(d.width(), 64u);
    EXPECT_EQ(d.height(), 48u);
    EXPECT_TRUE(d.hasAudio());
    EXPECT_NEAR(d.duration(), 1.0, 0.15);
}

TEST(VideoDecoder, SoundGoesAheadOfWhatsPlayedAndPicturesKeepItsTime) {
    const int fd = openClip();
    ASSERT_GE(fd, 0);
    xkit::VideoDecoder d;
    ASSERT_TRUE(d.open(fd, "tone.mp4"));
    ::close(fd);
    const int ring_fd = d.attachAudio();
    ASSERT_GE(ring_fd, 0);
    const size_t bytes = d.audioRingBytes();
    void* map = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, ring_fd, 0);
    ::close(ring_fd);
    ASSERT_NE(map, MAP_FAILED);
    auto* header = static_cast<shared::AudioRingHeader*>(map);
    const auto* samples = reinterpret_cast<const int16_t*>(static_cast<uint8_t*>(map) + sizeof(shared::AudioRingHeader));
    const size_t ring_n = (bytes - sizeof(shared::AudioRingHeader)) / sizeof(int16_t);

    // The mixer: 1024 frames at a time, at 44100 Hz; it sees what's loud as it plays it.
    std::atomic<bool> stop{false};
    std::atomic<int> loud{0};
    std::thread mixer([&] {
        const auto start = std::chrono::steady_clock::now();
        uint64_t played = 0;
        while (!stop.load()) {
            for (size_t i = 0; i < 2048; ++i)
                if (std::abs(samples[(played + i) % ring_n]) > 2000) ++loud;
            played += 2048;
            __atomic_store_n(&header->played_samples, played, __ATOMIC_RELEASE);
            std::this_thread::sleep_until(start + std::chrono::microseconds(static_cast<int64_t>(played / 2 * 1e6 / 44100)));
        }
    });
    d.setMuted(false);
    d.play();
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    const double pos = d.position();
    const uint64_t played = __atomic_load_n(&header->played_samples, __ATOMIC_ACQUIRE);
    stop = true;
    mixer.join();
    ::munmap(map, bytes);
    EXPECT_GT(loud.load(), 10000) << "the tone was heard";
    // Pictures by the sound's clock: what's been played, less the lead it started with.
    const double heard = static_cast<double>(played) / 2 / 44100 - 0.2;
    EXPECT_NEAR(pos, heard, 0.2) << "position " << pos << ", heard " << heard;
}

TEST(VideoDecoder, MutedWritesNoSound) {
    const int fd = openClip();
    ASSERT_GE(fd, 0);
    xkit::VideoDecoder d;
    ASSERT_TRUE(d.open(fd, "tone.mp4"));
    ::close(fd);
    const int ring_fd = d.attachAudio();
    ASSERT_GE(ring_fd, 0);
    const size_t bytes = d.audioRingBytes();
    void* map = ::mmap(nullptr, bytes, PROT_READ, MAP_SHARED, ring_fd, 0);
    ::close(ring_fd);
    ASSERT_NE(map, MAP_FAILED);
    d.play();   // (muted: as it starts)
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    const auto* samples = reinterpret_cast<const int16_t*>(static_cast<uint8_t*>(map) + sizeof(shared::AudioRingHeader));
    size_t nonzero = 0;
    for (size_t i = 0; i < (bytes - sizeof(shared::AudioRingHeader)) / 2; ++i) nonzero += samples[i] != 0;
    ::munmap(map, bytes);
    EXPECT_EQ(nonzero, 0u);
    EXPECT_GT(d.position(), 0.1);   // (playing, by the clock)
}
