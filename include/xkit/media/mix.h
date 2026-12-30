// Decoded sound into the shape that's played: samples of any usual kind (8, 16, 24 or 32-bit
// whole numbers, 32 or 64-bit fractions; each channel in a run of its own or all side by
// side) to 32-bit fractions side by side, and any arrangement of speakers down (or up) to
// one or two channels. Our own, in place of ffmpeg's swresample for this. MIT.
//
// Mixing down is by ITU-R BS.775's numbers: a speaker in the middle goes to both sides at
// 0.7071, those at the back and sides to their own side at 0.7071, the low-frequency
// channel isn't mixed in. All of it is then scaled so that every speaker at full strength
// together can't be louder than full strength (as ffmpeg does it too): 5.1 to stereo has
// each front speaker at 0.414.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace fbx::media {

enum class Samples { U8, S16, S32, F32, F64 };      // (24 bits come as S32, in the upper bits)

// `frames` of `channels`, to fractions side by side, added to `out`. `planes`: one pointer
// if they're side by side, else one for each channel. This machine's byte order.
inline void toFloat(const uint8_t* const* planes, bool apart, Samples kind, int channels, size_t frames, std::vector<float>& out) {
    const size_t ch = static_cast<size_t>(channels), start = out.size();
    out.resize(start + frames * ch);
    float* to = out.data() + start;
    const auto one = [kind](const uint8_t* at) -> float {
        switch (kind) {
            case Samples::U8: return (static_cast<float>(*at) - 128.0f) / 128.0f;
            case Samples::S16: { int16_t v; std::memcpy(&v, at, 2); return static_cast<float>(v) / 32768.0f; }
            case Samples::S32: { int32_t v; std::memcpy(&v, at, 4); return static_cast<float>(static_cast<double>(v) / 2147483648.0); }
            case Samples::F32: { float v; std::memcpy(&v, at, 4); return v; }
            case Samples::F64: { double v; std::memcpy(&v, at, 8); return static_cast<float>(v); }
        }
        return 0;
    };
    const size_t size = kind == Samples::U8 ? 1 : kind == Samples::S16 ? 2 : kind == Samples::F64 ? 8 : 4;
    if (!apart) {
        if (kind == Samples::F32) { std::memcpy(to, planes[0], frames * ch * 4); return; }
        for (size_t i = 0; i < frames * ch; ++i) to[i] = one(planes[0] + i * size);
        return;
    }
    for (size_t c = 0; c < ch; ++c) {
        const uint8_t* from = planes[c];
        for (size_t i = 0; i < frames; ++i) to[i * ch + c] = one(from + i * size);
    }
}

// Fractions to 16-bit whole numbers: to the nearest, held within what 16 bits can say. What isn't a number is silence.
inline void toS16(std::span<const float> from, int16_t* to) {
    for (size_t i = 0; i < from.size(); ++i) {
        const float v = from[i] * 32768.0f;
        to[i] = !(v == v) ? int16_t{0} : static_cast<int16_t>(std::lrintf(std::clamp(v, -32768.0f, 32767.0f)));
    }
}

// Where a channel's speaker stands. (The order and the names are those WAV, FLAC, AAC and Opus have in common.)
enum class Speaker { FrontLeft, FrontRight, FrontCentre, Low, BackLeft, BackRight, FrontLeftOfCentre, FrontRightOfCentre, BackCentre, SideLeft, SideRight, Other };

// The usual arrangement for a number of channels, where a file doesn't say (as WAV, FLAC and Vorbis have them, in SMPTE's order).
inline std::vector<Speaker> usualSpeakers(int channels) {
    using S = Speaker;
    switch (channels) {
        case 1: return {S::FrontCentre};
        case 2: return {S::FrontLeft, S::FrontRight};
        case 3: return {S::FrontLeft, S::FrontRight, S::FrontCentre};
        case 4: return {S::FrontLeft, S::FrontRight, S::BackLeft, S::BackRight};
        case 5: return {S::FrontLeft, S::FrontRight, S::FrontCentre, S::BackLeft, S::BackRight};
        case 6: return {S::FrontLeft, S::FrontRight, S::FrontCentre, S::Low, S::BackLeft, S::BackRight};
        case 7: return {S::FrontLeft, S::FrontRight, S::FrontCentre, S::Low, S::BackCentre, S::SideLeft, S::SideRight};
        case 8: return {S::FrontLeft, S::FrontRight, S::FrontCentre, S::Low, S::BackLeft, S::BackRight, S::SideLeft, S::SideRight};
        default: return std::vector<Speaker>(static_cast<size_t>(std::max(channels, 0)), S::Other);
    }
}

class Mixer {
public:
    // From these speakers (one for each channel, 1 to 64 of them) to `to` channels: 1, or 2 (left and right).
    Mixer(std::span<const Speaker> from, int to) : from_(static_cast<int>(from.size())), to_(to) {
        if (from.empty() || from.size() > 64 || (to != 1 && to != 2)) return;
        const double h = 0.70710678118654752;
        k_.assign(from.size() * 2, 0.0f);
        std::vector<double> left(from.size(), 0.0), right(from.size(), 0.0);
        bool any = false;
        for (size_t c = 0; c < from.size(); ++c) {
            switch (from[c]) {
                case Speaker::FrontLeft: left[c] = 1; break;
                case Speaker::FrontRight: right[c] = 1; break;
                case Speaker::FrontCentre: left[c] = right[c] = h; break;
                case Speaker::BackCentre: left[c] = right[c] = 0.5; break;
                case Speaker::BackLeft: case Speaker::SideLeft: case Speaker::FrontLeftOfCentre: left[c] = h; break;
                case Speaker::BackRight: case Speaker::SideRight: case Speaker::FrontRightOfCentre: right[c] = h; break;
                case Speaker::Low: case Speaker::Other: break;
            }
            any = any || left[c] != 0 || right[c] != 0;
        }
        // (Speakers nobody can place: each to both sides, rather than silence.)
        if (!any) for (size_t c = 0; c < from.size(); ++c) left[c] = right[c] = 1;
        double most = 0;
        if (to == 2) {
            double l = 0, r = 0;
            for (size_t c = 0; c < from.size(); ++c) { l += left[c]; r += right[c]; }
            most = std::max(l, r);
        } else {
            for (size_t c = 0; c < from.size(); ++c) { left[c] = (left[c] + right[c]) / 2; most += left[c]; }
        }
        if (most <= 0) return;
        // (Never louder than it was: one channel alone stays as it is.)
        const double scale = 1 / most;
        for (size_t c = 0; c < from.size(); ++c) { k_[c * 2] = static_cast<float>(left[c] * scale); k_[c * 2 + 1] = static_cast<float>(right[c] * scale); }
        same_ = to == 2 && from.size() == 2 && from[0] == Speaker::FrontLeft && from[1] == Speaker::FrontRight;
        ok_ = true;
    }
    bool ok() const { return ok_; }
    int from() const { return from_; }
    int to() const { return to_; }

    // Whole frames in (from() samples each), frames of to() samples added to `out`.
    void mix(std::span<const float> in, std::vector<float>& out) const {
        if (!ok_) return;
        const size_t ch = static_cast<size_t>(from_), frames = in.size() / ch, start = out.size();
        if (same_) { out.insert(out.end(), in.begin(), in.begin() + static_cast<std::ptrdiff_t>(frames * 2)); return; }
        out.resize(start + frames * static_cast<size_t>(to_));
        float* o = out.data() + start;
        for (size_t i = 0; i < frames; ++i) {
            const float* f = in.data() + i * ch;
            float l = 0, r = 0;
            for (size_t c = 0; c < ch; ++c) { l += f[c] * k_[c * 2]; r += f[c] * k_[c * 2 + 1]; }
            if (to_ == 2) { o[i * 2] = l; o[i * 2 + 1] = r; }
            else o[i] = l;
        }
    }

private:
    int from_, to_;
    bool ok_ = false, same_ = false;
    std::vector<float> k_;          // for each input channel: how much of it goes left (or to the one channel), and right
};

}  // namespace fbx::media
