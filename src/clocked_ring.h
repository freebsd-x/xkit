// The writing side of a clocked sound ring (kAudioStreamClocked): an
// AudioRingHeader, then interleaved 16-bit samples. The audio service plays it
// round, silences each sample it has played and counts them in played_samples;
// the writer puts sound a little ahead of that count and never so far that it
// would overwrite what hasn't played yet. Once nothing more is written, what's
// left plays once and then there is silence — an unclocked ring, which nothing
// silences, plays its last seconds round and round.
#pragma once

#include "shared/protocol/audio.h"
#include <cstdint>
#include <cstring>
#include <cstddef>

namespace fbx::xkit {

class ClockedRing {
public:
    // `mem`: the whole shared buffer (header included), `bytes` long.
    ClockedRing(void* mem, size_t bytes) noexcept
        : head_(static_cast<shared::AudioRingHeader*>(mem)),
          ring_(reinterpret_cast<int16_t*>(static_cast<uint8_t*>(mem) + sizeof(shared::AudioRingHeader))),
          n_((bytes - sizeof(shared::AudioRingHeader)) / sizeof(int16_t)) {}

    [[nodiscard]] uint64_t played() const noexcept {
        return __atomic_load_n(&head_->played_samples, __ATOMIC_ACQUIRE);
    }

    // How many samples are written and not played yet.
    [[nodiscard]] uint64_t ahead() const noexcept {
        const uint64_t now = played();
        return next_ > now ? next_ - now : 0;
    }

    // Writes `count` samples (times `gain`) after the last ones, or `lead` samples
    // ahead of what plays if those have been played already (a start, after a
    // pause, fallen behind). Returns how many fit: never more than the ring holds
    // ahead of what plays (less a margin).
    size_t write(const int16_t* pcm, size_t count, float gain, uint64_t lead) noexcept {
        const uint64_t now = played();
        if (next_ < now) next_ = now + lead;
        size_t done = 0;
        for (; done < count && next_ < now + n_ - kMargin; ++done, ++next_)
            ring_[next_ % n_] = static_cast<int16_t>(static_cast<float>(pcm[done]) * gain);
        return done;
    }

    // What was written ahead goes unheard (a pause, a seek); the next write starts
    // `lead` ahead of what plays again.
    void silenceAhead() noexcept {
        std::memset(ring_, 0, n_ * sizeof(int16_t));
        next_ = 0;
    }

    static constexpr uint64_t kMargin = 1024;

private:
    shared::AudioRingHeader* head_;
    int16_t* ring_;
    uint64_t n_;
    uint64_t next_ = 0;   // where the next sample goes, in samples since it opened
};

}  // namespace fbx::xkit
