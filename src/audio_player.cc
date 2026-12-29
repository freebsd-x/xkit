#include "xkit/audio_player.h"
#include <iostream>
#include <algorithm>
#include <cmath>
#include "shared/protocol/audio.h"
#include <cstring>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <vector>

namespace fbx::xkit {

AudioPlayer::AudioPlayer(XBusClient& xbus) noexcept : xbus_(xbus) {}

AudioPlayer::~AudioPlayer() noexcept { closeStream(); }

void AudioPlayer::closeStream() noexcept {
    if (const uint32_t id = stream_id_->exchange(0); id != 0) {
        std::span<const uint8_t> payload(reinterpret_cast<const uint8_t*>(&id), sizeof(id));
        xbus_.Call("com.freebsdx.Audio", static_cast<uint32_t>(shared::AudioOpcode::CloseStream), payload, nullptr);
    }
}

// Played once: the stream is clocked, so the mixer leaves what it has played
// silent (an unclocked one is a ring it goes round for ever, which is how the
// chime used to beep on and on), and played to its end, the mixer closes it (left open, it
// kept the mixer going till the next). The one before is closed, so they don't pile up.
std::expected<void, std::error_code> AudioPlayer::play(const std::vector<int16_t>& samples) noexcept {
    closeStream();

    const size_t head = sizeof(shared::AudioRingHeader);
    // A little silence after it: the mixer reads whole blocks round the ring.
    const size_t bytes = std::max<size_t>(head + samples.size() * sizeof(int16_t) + 8192, 16384);

    xserver::UniqueFd fd{shm_open(SHM_ANON, O_RDWR | O_CREAT, 0600)};
    if (!fd.isValid() || ftruncate(fd.get(), static_cast<off_t>(bytes)) < 0)
        return std::unexpected(std::make_error_code(std::errc::io_error));
    void* map = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd.get(), 0);
    if (map == MAP_FAILED)
        return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
    std::memset(map, 0, bytes);
    std::memcpy(static_cast<uint8_t*>(map) + head, samples.data(), samples.size() * sizeof(int16_t));
    munmap(map, bytes);   // the mixer maps its own

    shared::AudioStreamRequest req{};
    req.sample_rate_ = 44100;
    req.channels_    = 2;
    req.bit_depth_   = 16;
    req.buffer_size_ = static_cast<uint32_t>(bytes);
    req.flags_       = shared::kAudioStreamClocked | shared::kAudioStreamOnce;

    std::span<const uint8_t> payload(reinterpret_cast<const uint8_t*>(&req), sizeof(req));
    xbus_.Call("com.freebsdx.Audio", static_cast<uint32_t>(shared::AudioOpcode::OpenStream), payload,
               [id = stream_id_](const shared::XBusMessage& r) {
                   uint32_t sid = 0;
                   std::memcpy(&sid, r.payload_, sizeof(sid));
                   id->store(sid);
               },
               std::move(fd));
    return {};
}

std::expected<void, std::error_code> AudioPlayer::playTone(float frequency, float duration_sec) noexcept {
    const uint32_t sample_rate = 44100;
    const uint32_t n = static_cast<uint32_t>(sample_rate * std::clamp(duration_sec, 0.0f, 10.0f));
    const uint32_t fade = std::min<uint32_t>(n / 2, sample_rate / 100);   // 10 ms, no click
    std::vector<int16_t> s(static_cast<size_t>(n) * 2);
    for (uint32_t i = 0; i < n; ++i) {
        float env = 1.0f;
        if (fade && i < fade) env = static_cast<float>(i) / fade;
        else if (fade && i >= n - fade) env = static_cast<float>(n - i) / fade;
        const auto v = static_cast<int16_t>(env * 10000.0f *
            std::sin(2.0f * static_cast<float>(M_PI) * frequency * static_cast<float>(i) / sample_rate));
        s[i * 2] = s[i * 2 + 1] = v;
    }
    return play(s);
}

std::expected<void, std::error_code> AudioPlayer::playChime() noexcept {
    const uint32_t sample_rate = 44100;

    // Two-note chime: A5 (880 Hz, 90 ms) → 20 ms silence → D6 (1174.66 Hz, 140 ms)
    const uint32_t n0    = static_cast<uint32_t>(sample_rate * 0.090f);
    const uint32_t n_gap = static_cast<uint32_t>(sample_rate * 0.020f);
    const uint32_t n1    = static_cast<uint32_t>(sample_rate * 0.140f);
    const uint32_t fade  = static_cast<uint32_t>(sample_rate * 0.012f);   // 12 ms fade

    std::vector<int16_t> buf(static_cast<size_t>(n0 + n_gap + n1) * 2, 0);
    auto write_note = [&](uint32_t offset, uint32_t count, float freq) {
        for (uint32_t i = 0; i < count; ++i) {
            float t   = static_cast<float>(i) / static_cast<float>(sample_rate);
            float env = 1.0f;
            if (i < fade) env = static_cast<float>(i) / static_cast<float>(fade);
            else if (i >= count - fade) env = static_cast<float>(count - i) / static_cast<float>(fade);
            auto s = static_cast<int16_t>(env * 12000.0f * std::sin(2.0f * static_cast<float>(M_PI) * freq * t));
            buf[(offset + i) * 2] = buf[(offset + i) * 2 + 1] = s;
        }
    };
    write_note(0, n0, 880.0f);
    write_note(n0 + n_gap, n1, 1174.66f);
    return play(buf);
}

// Seven notes of four partials each, slightly detuned against each other so it moves;
// each swells in over a third of a second and dies away, the upper partials sooner. A few
// soft echoes, crossed between left and right, give it some room.
std::vector<int16_t> AudioPlayer::startupSound() {
    constexpr double kRate = 44100.0, kLong = 3.6, kNote = 3.1, kAttack = 0.35, kDecay = 1.0, kDetune = 0.0015;
    struct Note { int midi; double level, pan; };
    static constexpr Note kNotes[] = {{38, 0.9, 0.5}, {45, 0.7, 0.4}, {50, 0.7, 0.6}, {57, 0.5, 0.3},
                                      {64, 0.42, 0.7}, {66, 0.36, 0.45}, {69, 0.3, 0.55}};
    struct Partial { double times, level, lasts; };
    static constexpr Partial kPartials[] = {{1, 1, 1}, {2, 0.35, 0.8}, {3, 0.12, 0.6}, {4, 0.05, 0.45}};
    struct Echo { double after, level; bool crossed; };
    static constexpr Echo kEchoes[] = {{0.061, 0.30, true}, {0.113, 0.22, false}, {0.197, 0.16, true},
                                       {0.311, 0.10, false}, {0.433, 0.06, true}};
    const auto frames = static_cast<size_t>(kRate * kLong), sounding = static_cast<size_t>(kRate * kNote);
    std::vector<double> dry[2] = {std::vector<double>(frames), std::vector<double>(frames)};
    for (const Note& n : kNotes) {
        const double hz = 440.0 * std::pow(2.0, (n.midi - 69) / 12.0);
        const double left = n.level * std::cos(n.pan * M_PI / 2), right = n.level * std::sin(n.pan * M_PI / 2);
        for (size_t k = 0; k < std::size(kPartials); ++k) {
            const Partial& p = kPartials[k];
            const double step = 2 * M_PI * hz * p.times * (1 + kDetune * (k % 2 ? 1 : -1)) / kRate;
            for (size_t i = 0; i < sounding; ++i) {
                const double t = static_cast<double>(i) / kRate;
                const double in = 0.5 - 0.5 * std::cos(M_PI * std::min(1.0, t / kAttack));
                const double out = std::min(1.0, (kNote - t) / 0.25);   // (no click where it stops)
                const double s = std::sin(step * static_cast<double>(i)) * p.level * in * std::exp(-t / (kDecay * p.lasts)) * out;
                dry[0][i] += s * left;
                dry[1][i] += s * right;
            }
        }
    }
    std::vector<double> wet[2] = {dry[0], dry[1]};
    for (const Echo& e : kEchoes) {
        const auto by = static_cast<size_t>(e.after * kRate);
        for (int c = 0; c < 2; ++c) {
            const std::vector<double>& from = dry[e.crossed ? 1 - c : c];
            for (size_t i = by; i < frames; ++i) wet[c][i] += from[i - by] * e.level;
        }
    }
    double peak = 1e-9;
    for (const auto& side : wet) for (double v : side) peak = std::max(peak, std::abs(v));
    // Half of full: about as loud as a notification, and the volume is the desktop's.
    const double gain = 0.5 * 32767.0 / peak;
    std::vector<int16_t> out(frames * 2);
    for (size_t i = 0; i < frames; ++i) {
        out[i * 2] = static_cast<int16_t>(std::lround(wet[0][i] * gain));
        out[i * 2 + 1] = static_cast<int16_t>(std::lround(wet[1][i] * gain));
    }
    return out;
}

} // namespace fbx::xkit
