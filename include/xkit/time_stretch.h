#pragma once
// Sound played faster or slower at the pitch it has (speech at 1.5× isn't a chipmunk's):
// short pieces of it, taken closer together or further apart, each where it fits the last
// one best, faded one into the next. Stereo, 16 bits.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace fbx::xkit {

class TimeStretch {
public:
    explicit TimeStretch(int sample_rate = 44100) noexcept
        : overlap_(static_cast<size_t>(sample_rate) / 100), piece_(static_cast<size_t>(sample_rate) / 25),
          search_(static_cast<size_t>(sample_rate) * 12 / 1000) {}

    void reset(double rate) {
        rate_ = std::clamp(rate, 0.25, 4.0);
        in_.clear();
        tail_.clear();
        skip_ = 0;
    }

    // `frames` more of it in; what's ready of it, appended to `out` (interleaved).
    void feed(const int16_t* samples, size_t frames, std::vector<int16_t>& out) {
        in_.insert(in_.end(), samples, samples + frames * 2);
        for (;;) {
            const size_t have = in_.size() / 2;
            const size_t start = static_cast<size_t>(skip_);
            if (start + search_ + piece_ > have) break;
            const size_t at = start + (tail_.empty() ? 0 : best(start));
            const int16_t* p = in_.data() + at * 2;
            if (tail_.empty()) {
                out.insert(out.end(), p, p + (piece_ - overlap_) * 2);
            } else {
                for (size_t i = 0; i < overlap_; ++i)
                    for (size_t c = 0; c < 2; ++c) {
                        const auto a = static_cast<int64_t>(tail_[i * 2 + c]), b = static_cast<int64_t>(p[i * 2 + c]);
                        const auto n = static_cast<int64_t>(overlap_), k = static_cast<int64_t>(i);
                        out.push_back(static_cast<int16_t>((a * (n - k) + b * k) / n));
                    }
                out.insert(out.end(), p + overlap_ * 2, p + (piece_ - overlap_) * 2);
            }
            tail_.assign(p + (piece_ - overlap_) * 2, p + piece_ * 2);
            skip_ += static_cast<double>(piece_ - overlap_) * rate_;
            const size_t done = std::min(static_cast<size_t>(skip_), have);
            in_.erase(in_.begin(), in_.begin() + static_cast<std::ptrdiff_t>(done * 2));
            skip_ -= static_cast<double>(done);
        }
    }

private:
    // Where, from `start` on, the sound is most like what the last piece ended with.
    [[nodiscard]] size_t best(size_t start) const noexcept {
        size_t found = 0;
        double most = -2;
        for (size_t off = 0; off < search_; off += 4) {
            const int16_t* p = in_.data() + (start + off) * 2;
            double both = 0, its = 1;
            for (size_t i = 0; i < overlap_; i += 4) {
                const double a = tail_[i * 2] + tail_[i * 2 + 1], b = p[i * 2] + p[i * 2 + 1];
                both += a * b;
                its += b * b;
            }
            if (const double like = both / std::sqrt(its); off == 0 || like > most) { most = like; found = off; }
        }
        return found;
    }

    size_t overlap_, piece_, search_;
    double rate_ = 1, skip_ = 0;
    std::vector<int16_t> in_, tail_;
};

}  // namespace fbx::xkit
