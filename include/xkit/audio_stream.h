#pragma once

// Sound without an end, made as it plays: a game's effects and music, an instrument.
//
//   AudioStream sound(bus, [&mixer](int16_t* out, size_t frames) { mixer.mix(out, frames); return true; });
//
// (A sound known beforehand is AudioPlayer's: audio_player.h.)

#include "xkit/xbus_client.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace fbx::xkit {

class AudioStream {
public:
    static constexpr int kRate = 44100;     // frames a second, as the desktop mixes

    // Fills `stereo` with the next `frames` (16 bits, left and right in turn). False: silence
    // for now, and it's asked again a moment later. Called on a thread of the stream's own.
    using Fill = std::function<bool(int16_t* stereo, size_t frames)>;

    // Starts it, on the UI thread. What's heard was asked for about `ahead_ms` earlier: the
    // least that never runs dry is 60.
    AudioStream(XBusClient& xbus, Fill fill, int ahead_ms = 60);
    ~AudioStream();
    AudioStream(const AudioStream&) = delete;
    AudioStream& operator=(const AudioStream&) = delete;

    // Held: silent at once, and `fill` isn't called.
    void pause(bool on) noexcept;

private:
    struct Shared;
    XBusClient& xbus_;
    std::shared_ptr<Shared> shared_;
};

}  // namespace fbx::xkit
