// VideoDecoder's sound: written into the audio service's ring ahead of what's being played,
// and its pictures kept in time with what's played. The mixer is played here by a thread
// that moves the ring's played count on at 44100 Hz, as the audio service does.

#include <xkit/media_file.h>
#include <array>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "shared/protocol.h"
#include "xkit/sound_shape.h"
#include "xkit/video_decoder.h"
#include "xkit/video_surface.h"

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

// Protected media: locked.mp4 and locked_frags.mp4 are tone.mp4 encrypted (cenc, AES-CTR)
// by FFmpeg with this key, under this key ID.
namespace {
const std::array<uint8_t, 16> kKeyId = {0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf, 0x10};
const std::array<uint8_t, 16> kKey = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};

// The first picture of a test file, opened with these keys; empty: it didn't open.
std::vector<uint8_t> firstPicture(const char* name, std::vector<xkit::VideoDecoder::MediaKey> keys, std::vector<std::array<uint8_t, 16>>* wanted = nullptr) {
    const int fd = ::open((std::string(XKIT_TEST_DATA "/") + name).c_str(), O_RDONLY | O_CLOEXEC);
    EXPECT_GE(fd, 0);
    xkit::VideoDecoder d;
    d.setKeys(std::move(keys));
    const bool opened = d.open(fd, name);
    ::close(fd);
    if (wanted) *wanted = d.keysWanted();
    std::vector<uint8_t> rgba;
    uint64_t version = 0;
    if (opened) d.frame(version, rgba);
    return rgba;
}
}  // namespace

TEST(VideoDecoder, ProtectedMediaDoesntOpenWithoutItsKey) {
    std::vector<std::array<uint8_t, 16>> wanted;
    EXPECT_TRUE(firstPicture("locked.mp4", {}, &wanted).empty());
    EXPECT_EQ(wanted, (std::vector<std::array<uint8_t, 16>>{kKeyId})) << "it doesn't say which key it's locked with";

    // Nor with the key of another: and it still says which it wants.
    std::array<uint8_t, 16> other = kKeyId;
    other[0] ^= 0xff;
    wanted.clear();
    EXPECT_TRUE(firstPicture("locked.mp4", {{other, kKey}}, &wanted).empty());
    EXPECT_EQ(wanted, (std::vector<std::array<uint8_t, 16>>{kKeyId}));

    // What isn't protected wants none.
    EXPECT_FALSE(firstPicture("tone.mp4", {}, &wanted).empty());
    EXPECT_TRUE(wanted.empty());
}

TEST(VideoDecoder, ProtectedMediaPlaysWithItsKey) {
    const std::vector<uint8_t> plain = firstPicture("tone.mp4", {});
    ASSERT_FALSE(plain.empty());
    std::vector<std::array<uint8_t, 16>> wanted;
    EXPECT_EQ(firstPicture("locked.mp4", {{kKeyId, kKey}}, &wanted), plain) << "unlocked, it isn't the picture it was made from";
    EXPECT_TRUE(wanted.empty());
    // (Among other keys too.)
    std::array<uint8_t, 16> other = kKeyId;
    other[5] ^= 0xff;
    EXPECT_EQ(firstPicture("locked.mp4", {{other, kKey}, {kKeyId, kKey}}), plain);

    // The right key ID with a wrong key: nothing says so (the format has no check), but it's
    // never the picture.
    std::array<uint8_t, 16> wrong = kKey;
    wrong[3] ^= 0x01;
    EXPECT_NE(firstPicture("locked.mp4", {{kKeyId, wrong}}), plain);

    // With its sound, for as long as it is.
    const int fd = ::open(XKIT_TEST_DATA "/locked.mp4", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    xkit::VideoDecoder d;
    d.setKeys({{kKeyId, kKey}});
    ASSERT_TRUE(d.open(fd, "locked.mp4"));
    ::close(fd);
    EXPECT_EQ(d.width(), 64u);
    EXPECT_TRUE(d.hasAudio());
    EXPECT_NEAR(d.duration(), 1.0, 0.15);
}

TEST(VideoDecoder, ProtectedStreamAsAPageGivesIt) {
    // In fragments, read straight through (a page's MediaSource, with Encrypted Media Extensions).
    {
        xkit::VideoDecoder d;
        EXPECT_FALSE(d.open(streamOf("locked_frags.mp4"), -1, "media.mp4"));
        EXPECT_EQ(d.keysWanted(), (std::vector<std::array<uint8_t, 16>>{kKeyId}));
    }
    xkit::VideoDecoder d;
    d.setKeys({{kKeyId, kKey}});
    ASSERT_TRUE(d.open(streamOf("locked_frags.mp4"), -1, "media.mp4"));
    EXPECT_EQ(d.width(), 64u);
    EXPECT_TRUE(d.keysWanted().empty());
    std::vector<uint8_t> rgba;
    uint64_t version = 0;
    ASSERT_TRUE(d.frame(version, rgba));
    EXPECT_EQ(rgba, firstPicture("tone.mp4", {}));
}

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

// Paused, it sleeps until it's wanted (it looked a hundred times a second, for as long as the
// window was open), and is there at once: for a seek, to play, and to end.
TEST(VideoDecoder, PausedItSleepsAndWakesAtOnce) {
    using clock = std::chrono::steady_clock;
    const auto within = [](auto what, int ms) {
        const auto until = clock::now() + std::chrono::milliseconds(ms);
        while (!what() && clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return what();
    };
    const int fd = openClip();
    ASSERT_GE(fd, 0);
    auto d = std::make_unique<xkit::VideoDecoder>();
    std::atomic<int> frames{0};
    d->on_frame = [&frames] { ++frames; };
    ASSERT_TRUE(d->open(fd, "tone.mp4"));
    ::close(fd);
    d->play();
    ASSERT_TRUE(within([&] { return d->position() > 0.1; }, 3000));
    d->pause();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    rusage a{}, b{};
    ::getrusage(RUSAGE_SELF, &a);
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    ::getrusage(RUSAGE_SELF, &b);
    EXPECT_LT(b.ru_nvcsw - a.ru_nvcsw, 20) << "it's woken while it's paused";

    const int before = frames.load();
    d->seek(0.5);
    EXPECT_TRUE(within([&] { return frames.load() > before; }, 3000)) << "a seek shows its picture, paused";
    EXPECT_NEAR(d->position(), 0.5, 0.1);
    d->play();
    EXPECT_TRUE(within([&] { return d->position() > 0.6; }, 3000)) << "it plays on";
    d->pause();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto at = clock::now();
    d.reset();
    EXPECT_LT(clock::now() - at, std::chrono::seconds(2)) << "it ends, paused";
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
    // (Until it's heard: on a busy machine the first of it takes longer than on a quiet one.)
    for (int i = 0; i < 1000 && loud.load() <= 10000; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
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

// A stream in parts (a page's video changing its quality): the next one is asked for where
// the last left off, and what both have is shown once.
TEST(VideoDecoder, AStreamGoesOnInItsNextPart) {
    const int fd = ::open(XKIT_TEST_DATA "/frags.mp4", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    std::string all;
    char buf[4096];
    for (ssize_t n; (n = ::read(fd, buf, sizeof buf)) > 0;) all.append(buf, static_cast<size_t>(n));
    ::close(fd);
    std::vector<size_t> moofs;
    for (size_t at = all.find("moof"); at != std::string::npos; at = all.find("moof", at + 4)) moofs.push_back(at - 4);
    ASSERT_EQ(moofs.size(), 4u);   // (0.4 s each, 25 pictures a second)
    const auto source = [](std::string bytes) -> xkit::VideoDecoder::Source {
        return [bytes](int64_t offset, uint8_t* out, int64_t size) -> int64_t {
            if (offset >= static_cast<int64_t>(bytes.size())) return 0;
            const int64_t n = std::min<int64_t>(size, static_cast<int64_t>(bytes.size()) - offset);
            std::memcpy(out, bytes.data() + offset, static_cast<size_t>(n));
            return n;
        };
    };
    std::vector<double> asked;
    std::vector<double> shown;
    xkit::VideoDecoder d;
    d.on_frame = [&] { shown.push_back(d.position()); };
    d.setStreamNext([&](double t) -> xkit::VideoDecoder::Source {
        asked.push_back(t);
        if (asked.size() > 1) return nullptr;
        return source(all.substr(0, moofs[0]) + all.substr(moofs[1]));   // (from 0.4 s: 0.4 s of it again)
    });
    ASSERT_TRUE(d.open(source(all.substr(0, moofs[2])), -1, "media.mp4"));
    d.play();
    for (int i = 0; i < 80 && !d.ended(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ASSERT_TRUE(d.ended());
    ASSERT_EQ(asked.size(), 2u);
    EXPECT_NEAR(asked[0], 0.8, 0.005);
    EXPECT_NEAR(asked[1], 1.6, 0.005);
    ASSERT_EQ(shown.size(), 40u);
    for (size_t i = 1; i < shown.size(); ++i) EXPECT_NEAR(shown[i] - shown[i - 1], 0.04, 0.005) << i;
}

// Sought while the next part has only what was shown already, and no more of it comes: the
// seek is seen to as the first picture comes, not once one after those does.
TEST(VideoDecoder, SoughtWhileItsNextPartCatchesUp) {
    const int fd = ::open(XKIT_TEST_DATA "/frags.mp4", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    std::string all;
    char buf[4096];
    for (ssize_t n; (n = ::read(fd, buf, sizeof buf)) > 0;) all.append(buf, static_cast<size_t>(n));
    ::close(fd);
    std::vector<size_t> moofs;
    for (size_t at = all.find("moof"); at != std::string::npos; at = all.find("moof", at + 4)) moofs.push_back(at - 4);
    ASSERT_EQ(moofs.size(), 4u);
    std::atomic<bool> stalled{false}, more{false}, over{false};
    const auto source = [&](size_t upto, size_t then) -> xkit::VideoDecoder::Source {   // (`then`: once `more`)
        return [&, upto, then](int64_t offset, uint8_t* out, int64_t size) -> int64_t {
            while (offset >= static_cast<int64_t>(more && then ? then : upto)) {
                if (!then) return 0;
                if (over || more) return 0;
                stalled = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            const int64_t n = std::min<int64_t>(size, static_cast<int64_t>(more && then ? then : upto) - offset);
            std::memcpy(out, all.data() + offset, static_cast<size_t>(n));
            return n;
        };
    };
    std::atomic<int> sought{0}, next{0};
    xkit::VideoDecoder d;
    d.setStreamNext([&](double) -> xkit::VideoDecoder::Source {
        if (next++) return nullptr;
        return source(moofs[1], moofs[2]);   // from the start again: 0.4 s, then 0.4 s more, all of it shown
    });
    d.setStreamSeek([&](double) { ++sought; return source(all.size(), 0); });
    ASSERT_TRUE(d.open(source(moofs[3], 0), -1, "media.mp4"));
    d.play();
    for (int i = 0; i < 100 && !stalled; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ASSERT_TRUE(stalled);
    d.seek(0.2);
    more = true;
    for (int i = 0; i < 40 && sought == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    EXPECT_EQ(sought.load(), 1);
    EXPECT_EQ(next.load(), 1);   // (not by way of that part's end)
    over = true;
}

// A file with two sound tracks and subtitles in it.
TEST(VideoDecoder, SaysWhatTracksThereAre) {
    const int fd = ::open(XKIT_TEST_DATA "/tracks.mkv", O_RDONLY | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    xkit::VideoDecoder d;
    ASSERT_TRUE(d.open(fd, "tracks.mkv"));
    ::close(fd);
    ASSERT_EQ(2u, d.audioTracks().size());
    EXPECT_EQ("eng", d.audioTracks()[0].language);
    EXPECT_EQ("kor", d.audioTracks()[1].language);
    EXPECT_EQ("Dub", d.audioTracks()[1].title);
    EXPECT_EQ(d.audioTracks()[0].stream, d.audioTrack());
    ASSERT_EQ(1u, d.subtitleTracks().size());
}

namespace {
// Plays tracks.mkv to its end with a mixer: how long that took, how often the sound heard
// went up through zero in a second, and the subtitles that came.
struct Heard {
    double seconds = 0, pitch = 0;
    size_t heard = 0;       // samples of one side that weren't silence
    std::vector<std::string> lines;
};
Heard playTracks(double rate, int track) {
    Heard h;
    const int fd = ::open(XKIT_TEST_DATA "/tracks.mkv", O_RDONLY | O_CLOEXEC);
    xkit::VideoDecoder d;
    if (!d.open(fd, "tracks.mkv")) return h;
    ::close(fd);
    const int ring_fd = d.attachAudio();
    const size_t bytes = d.audioRingBytes();
    void* map = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, ring_fd, 0);
    ::close(ring_fd);
    auto* header = static_cast<shared::AudioRingHeader*>(map);
    auto* samples = reinterpret_cast<int16_t*>(static_cast<uint8_t*>(map) + sizeof(shared::AudioRingHeader));
    const size_t ring_n = (bytes - sizeof(shared::AudioRingHeader)) / sizeof(int16_t);
    std::mutex mu;
    d.on_subtitle = [&](double from, double, const std::string& text) {
        std::lock_guard lk(mu);
        const std::string line = std::to_string(std::lround(from * 10)) + " " + text;
        if (std::find(h.lines.begin(), h.lines.end(), line) == h.lines.end()) h.lines.push_back(line);
    };
    d.setSubtitleTrack(d.subtitleTracks().at(0).stream);
    d.setMuted(false);
    d.setRate(rate);
    if (track > 0) d.setAudioTrack(d.audioTracks().at(static_cast<size_t>(track)).stream);
    std::vector<int16_t> all;
    const auto start = std::chrono::steady_clock::now();
    d.play();
    uint64_t n = 0;
    while (!d.ended() && std::chrono::steady_clock::now() - start < std::chrono::seconds(8)) {
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const auto to = static_cast<uint64_t>(t * 44100) * 2;
        for (; n < to; ++n) {
            if (n % 2 == 0 && samples[n % ring_n]) all.push_back(samples[n % ring_n]);
            samples[n % ring_n] = 0;
        }
        __atomic_store_n(&header->played_samples, n, __ATOMIC_RELEASE);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    h.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    h.heard = all.size();
    // The pitch by the usual distance from one upward crossing to the next, not by counting
    // them: where the reader here runs late (a loaded machine), what it took is spliced, and
    // each splice can add a crossing (CI heard 473 Hz for 440).
    std::vector<size_t> gaps;
    size_t last = 0;
    for (size_t i = 1; i < all.size(); ++i) {
        if (!(all[i - 1] < 0 && all[i] > 0)) continue;
        if (last) gaps.push_back(i - last);
        last = i;
    }
    if (gaps.empty()) {
        h.pitch = 0;
    } else {
        // (Whole samples: a 440 Hz wave's are 100 or 101 apart, so the mean of the middle half.)
        std::sort(gaps.begin(), gaps.end());
        const size_t from = gaps.size() / 4, to = std::max(from + 1, gaps.size() * 3 / 4);
        double sum = 0;
        for (size_t i = from; i < to; ++i) sum += static_cast<double>(gaps[i]);
        h.pitch = 44100.0 / (sum / static_cast<double>(to - from));
    }
    d.on_subtitle = nullptr;
    ::munmap(map, bytes);
    return h;
}
}  // namespace

TEST(VideoDecoder, AnotherSoundTrackAndTheSubtitles) {
    const Heard h = playTracks(1.0, 1);
    EXPECT_NEAR(880, h.pitch, 30);
    ASSERT_EQ(2u, h.lines.size());
    EXPECT_EQ("2 Hello", h.lines[0]);
    EXPECT_TRUE(h.lines[1].starts_with("12 ")) << h.lines[1];
    EXPECT_NE(std::string::npos, h.lines[1].find("안녕"));
}

TEST(VideoDecoder, FasterSoundsAsHighAsBefore) {
    const Heard h = playTracks(2.0, 0);
    // Twice as fast is half as much sound: the clip's two seconds are 90,000 samples a side at
    // its own speed. (Not by the clock: on a machine with too much to do, playing takes as long
    // as it takes, and CI once took 1.99 s over this; what's late is left out, never added.)
    // (That there was sound at all, the pitch below says.)
    EXPECT_LT(h.heard, 67000u) << "in " << h.seconds << " s";
    EXPECT_NEAR(440, h.pitch, 25);
}

// The widget that plays a file: to the end, and again from the start (a second thread over the
// first ended the app), from what's told of the end too; and paused, it sleeps.
TEST(VideoSurface, PlaysAgainAfterTheEnd) {
    const auto within = [](auto what) {
        for (int i = 0; i < 1000 && !what(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return what();
    };
    auto video = std::make_shared<xkit::XVideoSurface>(64, 48);
    std::atomic<int> ended{0};
    video->setOnEndOfStream([&] { if (++ended == 2) video->play(); });
    const int fd = openClip();
    ASSERT_GE(fd, 0);
    ASSERT_TRUE(video->open(fd, "tone.mp4"));
    ::close(fd);
    video->play();
    ASSERT_TRUE(within([&] { return ended == 1; }));
    EXPECT_FALSE(video->isPlaying());
    video->play();
    EXPECT_TRUE(within([&] { return ended == 1 && video->position() > 0.05 && video->position() < 0.6; })) << "from the start: " << video->position();
    ASSERT_TRUE(within([&] { return ended == 3; })) << "again, and once more from what's told of the end";

    video->play();
    ASSERT_TRUE(within([&] { return video->position() > 0.05 && video->position() < 0.6; }));
    video->pause();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    rusage a{}, b{};
    ::getrusage(RUSAGE_SELF, &a);
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    ::getrusage(RUSAGE_SELF, &b);
    EXPECT_LT(b.ru_nvcsw - a.ru_nvcsw, 20) << "it's woken while it's paused";
    const auto at = std::chrono::steady_clock::now();
    video->close();
    EXPECT_LT(std::chrono::steady_clock::now() - at, std::chrono::seconds(2));
}

// Both files are one green, (30, 160, 60): HD's as BT.709 has it, the small one as BT.601.
// (Every video was taken to be BT.601: HD's greens and reds were off.)
TEST(VideoDecoder, AVideosColoursAreItsOwn) {
    for (const char* name : {"green_hd.mp4", "green_hd_unsaid.mp4", "green_small.mp4"}) {
        const std::vector<uint8_t> p = firstPicture(name, {});
        ASSERT_GE(p.size(), 4u) << name;
        const size_t at = p.size() / 8 * 4;   // (in the middle)
        EXPECT_NEAR(p[at], 30, 4) << name;
        EXPECT_NEAR(p[at + 1], 160, 4) << name;
        EXPECT_NEAR(p[at + 2], 60, 4) << name;
    }
}

// Pictures by our own colour conversion (xkit/media) are the ones swscale gave: the same
// size and the same colours. Value for value only where the picture is flat: where one
// colour meets another ours spreads the coarser colour planes from where their samples sit
// and swscale takes the nearest, so there each of red, green and blue is held as a whole.
// (That ours is the exact one, to a step, is media/colour_test's to show.)
TEST(VideoDecoder, OurColourConversionGivesSwscalesPictures) {
    // (The last two change size on the way: one is wider than is shown, the other's pixels are twice as wide as tall.)
    for (const char* name : {"tone.mp4", "frags.mp4", "video_only.mp4", "tracks.mkv", "green_hd.mp4", "green_hd_unsaid.mp4", "green_small.mp4", "green_wide.mp4", "wide_pixels.mp4"}) {
        xkit::VideoDecoder::swscale_only = true;
        const std::vector<uint8_t> theirs = firstPicture(name, {});
        xkit::VideoDecoder::swscale_only = false;
        const std::vector<uint8_t> ours = firstPicture(name, {});
        ASSERT_FALSE(ours.empty()) << name;
        ASSERT_EQ(ours.size(), theirs.size()) << name;
        const bool flat = std::string(name).starts_with("green");
        double sum[4] = {};
        for (size_t i = 0; i < ours.size(); ++i) {
            const int d = static_cast<int>(ours[i]) - static_cast<int>(theirs[i]);
            sum[i % 4] += d;
            if (flat && std::abs(d) > 4) { ADD_FAILURE() << name << ": value " << i << " is " << int{ours[i]} << ", swscale's " << int{theirs[i]}; break; }
            if (i % 4 == 3 && ours[i] != 255) { ADD_FAILURE() << name << ": not opaque at " << i; break; }
        }
        // (swscale's own colours are a step or two darker than the exact ones: see below.)
        for (double& c : sum) EXPECT_LT(std::abs(c / (static_cast<double>(ours.size()) / 4)), 3.0) << name;
    }
}

// And they are the exact ones, to a step: the green clips' samples (Y, Cb, Cr: 123, 97, 75
// as BT.709; 110, 103, 78 as BT.601; 121, 97, 75 as BT.709 in the one that's made smaller)
// by the standards' own numbers are 29.6, 159.4, 59.1; 29.7, 159.9, 59.0; and 27.2, 157.1, 56.8.
TEST(VideoDecoder, AVideosColoursAreExactToAStep) {
    struct Clip { const char* name; int r, g, b; };
    for (const Clip& c : {Clip{"green_hd.mp4", 30, 159, 59}, Clip{"green_hd_unsaid.mp4", 30, 159, 59}, Clip{"green_small.mp4", 30, 160, 59}, Clip{"green_wide.mp4", 27, 157, 57}}) {
        const std::vector<uint8_t> p = firstPicture(c.name, {});
        ASSERT_GE(p.size(), 4u) << c.name;
        const size_t at = p.size() / 8 * 4;
        EXPECT_NEAR(p[at], c.r, 1) << c.name;
        EXPECT_NEAR(p[at + 1], c.g, 1) << c.name;
        EXPECT_NEAR(p[at + 2], c.b, 1) << c.name;
    }
}

// A picture that changes size on the way (by our own scaler): as wide as is shown at most,
// and non-square pixels made square.
TEST(VideoDecoder, PicturesComeAtTheSizeTheyreShown) {
    const auto sizeOf = [](const char* name, uint32_t& w, uint32_t& h) {
        const int fd = ::open((std::string(XKIT_TEST_DATA "/") + name).c_str(), O_RDONLY | O_CLOEXEC);
        xkit::VideoDecoder d;
        const bool opened = d.open(fd, name);
        ::close(fd);
        std::vector<uint8_t> rgba;
        uint64_t version = 0;
        return opened && d.frame(version, rgba, w, h) && rgba.size() == static_cast<size_t>(w) * h * 4;
    };
    uint32_t w = 0, h = 0;
    ASSERT_TRUE(sizeOf("green_wide.mp4", w, h));      // 2560 by 1440
    EXPECT_EQ(w, 1920u);
    EXPECT_EQ(h, 1080u);
    ASSERT_TRUE(sizeOf("wide_pixels.mp4", w, h));     // 64 by 48, each pixel two wide
    EXPECT_EQ(w, 128u);
    EXPECT_EQ(h, 48u);
}

// The Video Player's pictures, which are brought to the size of its view by our own scaler
// and colour conversion: the colours exact to a step, and as swscale had them.
TEST(VideoSurface, PicturesAtTheViewsSizeInTheirOwnColours) {
    const auto shown = [](const char* name, uint32_t w, uint32_t h) {
        auto video = std::make_shared<xkit::XVideoSurface>(w, h);
        const int fd = ::open((std::string(XKIT_TEST_DATA "/") + name).c_str(), O_RDONLY | O_CLOEXEC);
        std::vector<uint8_t> pixels;
        if (fd < 0 || !video->open(fd, name)) return pixels;
        ::close(fd);
        // (Opening leaves the buffer black and marked as new: a picture is what comes after that.)
        const auto buffer = video->frameBuffer();
        buffer->dirty = false;
        video->play();
        for (int i = 0; i < 1000 && !buffer->dirty.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        {
            std::lock_guard lock(buffer->mtx);
            pixels.assign(buffer->pixels.begin(), buffer->pixels.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(buffer->pixels.size(), size_t{w} * h * 4)));
        }
        video->close();
        return pixels;
    };
    struct Clip { const char* name; uint32_t w, h; };
    for (const Clip& c : {Clip{"green_wide.mp4", 640, 360}, Clip{"green_wide.mp4", 2560, 1440}, Clip{"tone.mp4", 160, 120}, Clip{"frags.mp4", 64, 48}, Clip{"wide_pixels.mp4", 96, 36}}) {
        xkit::VideoDecoder::swscale_only = true;
        const std::vector<uint8_t> theirs = shown(c.name, c.w, c.h);
        xkit::VideoDecoder::swscale_only = false;
        const std::vector<uint8_t> ours = shown(c.name, c.w, c.h);
        ASSERT_EQ(ours.size(), size_t{c.w} * c.h * 4) << c.name;
        ASSERT_EQ(ours.size(), theirs.size()) << c.name;
        double sum[4] = {};
        for (size_t i = 0; i < ours.size(); ++i) sum[i % 4] += static_cast<int>(ours[i]) - static_cast<int>(theirs[i]);
        for (double& channel : sum) EXPECT_LT(std::abs(channel / (static_cast<double>(ours.size()) / 4)), 3.0) << c.name;
        const size_t at = (size_t{c.h} / 2 * c.w + c.w / 2) * 4;
        if (std::string(c.name) == "green_wide.mp4") { EXPECT_NEAR(ours[at], 27, 1); EXPECT_NEAR(ours[at + 1], 157, 1); EXPECT_NEAR(ours[at + 2], 57, 1); }
        EXPECT_EQ(ours[at + 3], 255) << c.name;
    }
}

// Still pictures (a JPEG, a video's first frame) come to pixels by our own scaler and colour
// conversion too: decodeImageFd.
namespace {
struct Still { std::vector<uint8_t> rgba; uint32_t w = 0, h = 0; };
Still still(const char* name, uint32_t max_dim, bool swscale = false) {
    Still s;
    const int fd = ::open((std::string(XKIT_TEST_DATA "/") + name).c_str(), O_RDONLY | O_CLOEXEC);
    std::string error;
    xkit::VideoDecoder::swscale_only = swscale;
    const bool ok = fd >= 0 && xkit::decodeImageFd(fd, name, s.rgba, s.w, s.h, error, max_dim);
    xkit::VideoDecoder::swscale_only = false;
    if (fd >= 0) ::close(fd);
    EXPECT_TRUE(ok) << name << ": " << error;
    EXPECT_EQ(s.rgba.size(), size_t{s.w} * s.h * 4) << name;
    return s;
}
// The mean of one of a picture's colours (0 to 2), or how many of its pixels aren't opaque (3).
double mean(const Still& s, size_t channel) {
    double sum = 0;
    for (size_t i = channel; i < s.rgba.size(); i += 4) sum += channel == 3 ? s.rgba[i] != 255 : s.rgba[i];
    return channel == 3 ? sum : sum / (static_cast<double>(s.rgba.size()) / 4);
}
}  // namespace

// One colour all over: Y 109, Cb 99, Cr 71 in the file, which as JPEG has it (BT.601, the
// whole range) is (29, 160, 58). At its own size and made small, every pixel of it.
TEST(StillPictures, AFlatJpegIsItsOwnColourAtEverySize) {
    for (const uint32_t max_dim : {4096u, 64u, 20u, 3u}) {
        const Still s = still("still_flat.jpg", max_dim);
        ASSERT_EQ(s.w, std::min(96u, max_dim)) << max_dim;
        ASSERT_EQ(s.h, std::max(1u, static_cast<uint32_t>(64 * std::min(1.0, max_dim / 96.0)))) << max_dim;
        for (size_t i = 0; i < s.rgba.size(); i += 4) {
            ASSERT_NEAR(s.rgba[i], 29, 1) << max_dim << " at " << i / 4;
            ASSERT_NEAR(s.rgba[i + 1], 160, 1) << max_dim << " at " << i / 4;
            ASSERT_NEAR(s.rgba[i + 2], 58, 1) << max_dim << " at " << i / 4;
            ASSERT_EQ(s.rgba[i + 3], 255) << max_dim << " at " << i / 4;
        }
    }
}

// A picture made small is as bright as it was, colour by colour (swscale's small ones came
// out darker, the more so the smaller), and it's near what swscale made of it.
TEST(StillPictures, MadeSmallTheyKeepTheirBrightness) {
    for (const char* name : {"still_detail.jpg", "still_grey.jpg", "green_wide.mp4", "tone.mp4"}) {
        const Still whole = still(name, 8192);
        const Still theirs = still(name, 8192, true);
        ASSERT_EQ(whole.rgba.size(), theirs.rgba.size()) << name;
        for (size_t c = 0; c < 3; ++c) EXPECT_NEAR(mean(whole, c), mean(theirs, c), 2.5) << name << ", colour " << c;
        EXPECT_EQ(mean(whole, 3), 0) << name;
        for (const uint32_t max_dim : {200u, 97u, 40u, 16u}) {
            const Still small = still(name, max_dim);
            ASSERT_NEAR(std::max(small.w, small.h), std::min(max_dim, std::max(whole.w, whole.h)), 1) << name;   // (a size is rounded down)
            for (size_t c = 0; c < 3; ++c) EXPECT_NEAR(mean(small, c), mean(whole, c), 1.0) << name << " at " << max_dim << ", colour " << c;
            EXPECT_EQ(mean(small, 3), 0) << name << " at " << max_dim;
        }
    }
}

// A picture 34 across, whose last two columns swscale left unwritten: every pixel is there.
TEST(StillPictures, ASmallPicturesEdgeIsDrawn) {
    const Still s = still("still_34.jpg", 4096);
    ASSERT_EQ(s.w, 34u);
    ASSERT_EQ(s.h, 34u);
    EXPECT_EQ(mean(s, 3), 0);
}

// A JPEG of one plane is grey all over, and as light as its samples are (their mean is
// 151.0; taken for a video's narrower range it came out at 157).
TEST(StillPictures, AGreyJpegIsItsSamples) {
    const Still g = still("still_grey.jpg", 4096);
    ASSERT_EQ(g.w, 160u);
    for (size_t i = 0; i < g.rgba.size(); i += 4) ASSERT_TRUE(g.rgba[i] == g.rgba[i + 1] && g.rgba[i] == g.rgba[i + 2]) << "a grey picture has a colour at " << i / 4;
    EXPECT_NEAR(mean(g, 0), 151.0, 0.1);
    EXPECT_NEAR(mean(still("still_grey.jpg", 40), 1), 151.0, 0.5);
}

// A decoder's sound shaped for playing (SoundShape), as the Music Player uses it: taking its
// kind from the first frame, and giving the last of the sound at the end, so that what
// comes out is as long as what went in and as loud.
TEST(SoundShape, TheWholeOfASoundAtItsOwnLevel) {
    const int rate = 48000, frames = rate;     // a second of a 1 kHz tone on one channel, at half strength
    std::vector<float> in(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) in[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(2 * 3.14159265358979 * 1000 * i / rate));
    auto shape = xkit::SoundShape::make(44100, fbx::media::Resampler::Quality::Best);
    ASSERT_TRUE(shape);
    std::vector<int16_t> heard, part;
    EXPECT_FALSE(shape->finish(part)) << "nothing yet";
    for (int at = 0; at < frames; at += 960) {
        AVFrame* f = av_frame_alloc();
        f->format = AV_SAMPLE_FMT_FLT;
        f->sample_rate = rate;
        f->nb_samples = 960;
        av_channel_layout_default(&f->ch_layout, 1);
        f->data[0] = reinterpret_cast<uint8_t*>(in.data() + at);
        f->extended_data = f->data;
        if (shape->convert(*f, part)) heard.insert(heard.end(), part.begin(), part.end());
        f->data[0] = nullptr;
        av_frame_free(&f);
    }
    if (shape->finish(part)) heard.insert(heard.end(), part.begin(), part.end());
    ASSERT_EQ(heard.size(), 44100u * 2) << "a second, on two channels";
    double sum = 0;
    for (size_t i = 0; i < heard.size(); i += 2) { ASSERT_EQ(heard[i], heard[i + 1]); sum += static_cast<double>(heard[i]) * heard[i]; }
    EXPECT_NEAR(std::sqrt(sum / 44100) / 32768, 0.5 / std::sqrt(2.0), 0.002) << "one channel on both sides, as loud as it was";
    EXPECT_GT(std::abs(heard[heard.size() - 20]), 300) << "the tone runs to the end";
}
