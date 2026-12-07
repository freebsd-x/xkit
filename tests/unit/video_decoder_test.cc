// VideoDecoder's sound: written into the audio service's ring ahead of what's being played,
// and its pictures kept in time with what's played. The mixer is played here by a thread
// that moves the ring's played count on at 44100 Hz, as the audio service does.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <memory>
#include <string>
#include <vector>

#include "shared/protocol.h"
#include "xkit/video_decoder.h"

using namespace fbx;

namespace {

int openClip() { return ::open(XKIT_TEST_DATA "/tone.mp4", O_RDONLY | O_CLOEXEC); }

// A test file read as a stream (as a page's MediaSource gives it): its bytes, then the end.
xkit::VideoDecoder::Source streamOf(const char* name) {
    auto bytes = std::make_shared<std::vector<uint8_t>>();
    const int fd = ::open((std::string(XKIT_TEST_DATA "/") + name).c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        uint8_t buf[4096];
        for (ssize_t n; (n = ::read(fd, buf, sizeof buf)) > 0;) bytes->insert(bytes->end(), buf, buf + n);
        ::close(fd);
    }
    return [bytes](int64_t offset, uint8_t* out, int64_t size) -> int64_t {
        if (offset >= static_cast<int64_t>(bytes->size())) return 0;
        const int64_t n = std::min<int64_t>(size, static_cast<int64_t>(bytes->size()) - offset);
        std::memcpy(out, bytes->data() + offset, static_cast<size_t>(n));
        return n;
    };
}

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

// A stream (no size, no seeking: what a page's MediaSource gives) that changes size as it
// goes, as adaptive streaming does: 64x48 for 0.4 s, then a new initialization segment and
// 32x24. Each picture comes at its own size.
TEST(VideoDecoder, StreamChangesSize) {
    const int fd = ::open(XKIT_TEST_DATA "/resize.mp4", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    std::vector<uint8_t> bytes(16384);
    const ssize_t got = ::read(fd, bytes.data(), bytes.size());
    ::close(fd);
    ASSERT_GT(got, 0);
    bytes.resize(static_cast<size_t>(got));
    xkit::VideoDecoder d;
    std::atomic<int> frames{0};
    d.on_frame = [&frames] { ++frames; };   // (the first comes as it opens)
    ASSERT_TRUE(d.open(
        [&bytes](int64_t offset, uint8_t* out, int64_t size) -> int64_t {
            if (offset >= static_cast<int64_t>(bytes.size())) return 0;
            const int64_t n = std::min<int64_t>(size, static_cast<int64_t>(bytes.size()) - offset);
            std::memcpy(out, bytes.data() + offset, static_cast<size_t>(n));
            return n;
        },
        -1, "media.mp4"));
    EXPECT_EQ(d.width(), 64u);
    EXPECT_EQ(d.height(), 48u);
    d.play();
    for (int i = 0; i < 50 && !d.ended(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_TRUE(d.ended());
    EXPECT_EQ(frames.load(), 20);
    EXPECT_EQ(d.width(), 32u);
    EXPECT_EQ(d.height(), 24u);
    uint64_t version = 0;
    std::vector<uint8_t> rgba;
    uint32_t w = 0, h = 0;
    ASSERT_TRUE(d.frame(version, rgba, w, h));
    EXPECT_EQ(w, 32u);
    EXPECT_EQ(h, 24u);
    EXPECT_EQ(rgba.size(), size_t{32} * 24 * 4);
}

// Sound in a stream apart from the pictures' (a MediaSource's audio SourceBuffer): heard
// as it plays.
TEST(VideoDecoder, SoundFromAStreamApart) {
    xkit::VideoDecoder d;
    d.setAudioSource(streamOf("audio_only.mp4"));
    ASSERT_TRUE(d.open(streamOf("video_only.mp4"), -1, "media.mp4"));
    ASSERT_TRUE(d.hasAudio());
    const int ring_fd = d.attachAudio();
    ASSERT_GE(ring_fd, 0);
    const size_t bytes = d.audioRingBytes();
    void* map = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, ring_fd, 0);
    ::close(ring_fd);
    ASSERT_NE(map, MAP_FAILED);
    auto* header = static_cast<shared::AudioRingHeader*>(map);
    const auto* samples = reinterpret_cast<const int16_t*>(static_cast<uint8_t*>(map) + sizeof(shared::AudioRingHeader));
    const size_t ring_n = (bytes - sizeof(shared::AudioRingHeader)) / sizeof(int16_t);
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
    stop = true;
    mixer.join();
    ::munmap(map, bytes);
    EXPECT_GT(loud.load(), 10000) << "the tone was heard";
}

// Without one: the video's own (none here), silent.
TEST(VideoDecoder, NoSoundApartIsSilent) {
    xkit::VideoDecoder d;
    ASSERT_TRUE(d.open(streamOf("video_only.mp4"), -1, "media.mp4"));
    EXPECT_FALSE(d.hasAudio());
}

// A stream sought back, as a page's MediaSource is: read again from the fragment with that
// time (four of 0.4 s here, each from a key frame), not decoded on from where it was.
TEST(VideoDecoder, StreamSoughtBackReadsFromItsFragment) {
    const int fd = ::open(XKIT_TEST_DATA "/frags.mp4", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    auto bytes = std::make_shared<std::vector<uint8_t>>();
    uint8_t buf[4096];
    for (ssize_t n; (n = ::read(fd, buf, sizeof buf)) > 0;) bytes->insert(bytes->end(), buf, buf + n);
    ::close(fd);
    // Where each fragment (moof) starts; the init segment is what's before the first.
    std::vector<size_t> moofs;
    for (size_t at = 0; at + 8 <= bytes->size();) {
        const size_t size = (size_t{(*bytes)[at]} << 24) | (size_t{(*bytes)[at + 1]} << 16) | (size_t{(*bytes)[at + 2]} << 8) | (*bytes)[at + 3];
        if (std::memcmp(bytes->data() + at + 4, "moof", 4) == 0) moofs.push_back(at);
        if (size < 8) break;
        at += size;
    }
    ASSERT_EQ(moofs.size(), 4u);
    const auto from = [bytes](size_t skip_from, size_t skip_to) -> xkit::VideoDecoder::Source {
        return [bytes, skip_from, skip_to](int64_t offset, uint8_t* out, int64_t size) -> int64_t {
            // The bytes with [skip_from, skip_to) left out: the init, then a later fragment on.
            const auto total = static_cast<int64_t>(bytes->size() - (skip_to - skip_from));
            if (offset >= total) return 0;
            const int64_t n = std::min<int64_t>(size, total - offset);
            for (int64_t i = 0; i < n; ++i) {
                const auto o = static_cast<size_t>(offset + i);
                out[i] = (*bytes)[o < skip_from ? o : o + (skip_to - skip_from)];
            }
            return n;
        };
    };
    std::atomic<int> sought{0};
    xkit::VideoDecoder d;
    std::atomic<int> frames{0};
    d.on_frame = [&frames] { ++frames; };
    d.setStreamSeek([&, from](double t) {
        ++sought;
        const size_t i = std::min<size_t>(3, static_cast<size_t>(t / 0.4 + 1e-6));
        return from(moofs[0], moofs[i]);
    });
    ASSERT_TRUE(d.open(from(0, 0), -1, "media.mp4"));
    d.seek(1.3);   // forward: in the last fragment
    EXPECT_NEAR(d.position(), 1.3, 0.01);   // (said at once)
    for (int i = 0; i < 40 && sought.load() < 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));   // (decoded on to it)
    d.seek(0.1);   // back
    for (int i = 0; i < 40 && sought.load() < 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(sought.load(), 2);
    EXPECT_FALSE(d.ended());
    frames = 0;
    d.play();
    for (int i = 0; i < 80 && !d.ended(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_TRUE(d.ended());
    // From 0.1 to 1.6 s at 25 a second: what's played after being sought back.
    EXPECT_NEAR(frames.load(), 37, 2);
}
