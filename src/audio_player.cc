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
// chime used to beep on and on). The one before is closed, so they don't pile up.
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
    req.flags_       = shared::kAudioStreamClocked;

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

} // namespace fbx::xkit
