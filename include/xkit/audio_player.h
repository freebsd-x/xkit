#pragma once

#include "xkit/xbus_client.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include <expected>
#include <system_error>

namespace fbx::xkit {

class AudioPlayer {
public:
    explicit AudioPlayer(XBusClient& xbus) noexcept;
    ~AudioPlayer() noexcept;

    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    std::expected<void, std::error_code> playTone(float frequency, float duration_sec) noexcept;

    // Play a two-note notification chime (A5 → D6, ~250 ms, with fade envelope).
    // Each sound plays once; starting one closes the one before.
    std::expected<void, std::error_code> playChime() noexcept;

    // Plays a sound made elsewhere (speech, say): 44.1 kHz, 16-bit, left and
    // right interleaved. Like the others it plays once, and the one before stops.
    std::expected<void, std::error_code> play(const std::vector<int16_t>& stereo) noexcept;
    // Stops the sound playing, if there is one.
    void stop() noexcept { closeStream(); }

private:
    void closeStream() noexcept;

    XBusClient& xbus_;
    // The audio service's id for the sound playing; set by its reply.
    std::shared_ptr<std::atomic<uint32_t>> stream_id_ = std::make_shared<std::atomic<uint32_t>>(0);
};

} // namespace fbx::xkit
