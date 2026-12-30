// Our own sound resampler: any rate to any rate, by a windowed-sinc filter held as a table
// of phases (Kaiser window). Samples are floats, the channels side by side. It works on a
// stream: push() what there is, finish() at the end; the output is in step with the input
// (no delay to take off), and its length is the input's times to/from, rounded up. MIT.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>
#include <vector>

namespace fbx::media {

class Resampler {
public:
    // How many of the sinc's zero crossings the filter spans on each side: the more, the
    // nearer the passband comes to half the lower rate.
    enum class Quality { Fast = 16, Good = 32, Best = 64 };

    Resampler(int from, int to, int channels, Quality quality = Quality::Good) : channels_(channels) {
        if (from < 1 || to < 1 || channels < 1 || channels > 8 || from > 768000 || to > 768000) return;
        if (static_cast<int64_t>(from) > 256 * static_cast<int64_t>(to) || static_cast<int64_t>(to) > 256 * static_cast<int64_t>(from)) return;
        const int g = std::gcd(from, to);
        up_ = to / g; down_ = from / g;
        ok_ = true;
        if (up_ == down_) return;                         // (the same rate: samples pass as they are)
        // The filter cuts at half the lower of the two rates; going down it is that much longer.
        const double scale = std::min(1.0, static_cast<double>(to) / from);
        half_ = static_cast<int>(std::ceil(static_cast<int>(quality) / scale));
        half_ += half_ & 1;                             // (even: the taps come in fours)
        taps_ = 2 * half_;
        // With few enough phases the table holds each one exactly; else 1024 (fewer for a very
        // long filter), and each output's taps are drawn between the two nearest.
        phases_ = up_ <= 1024 ? up_ : 1024;
        while (phases_ > 128 && static_cast<int64_t>(phases_) * taps_ > (1 << 20) && phases_ != up_) phases_ /= 2;
        const double pi = 3.14159265358979323846, beta = 9.0, loss = 92.0;      // (the window's side lobes: about 92 dB down)
        // The band the filter takes to fall (in cycles per input sample), ending at half the lower rate.
        const double fall = (loss - 8) / (2.285 * 2 * pi * (taps_ - 1));
        const double cut = std::max(0.5 * scale - fall / 2, 0.25 * scale);
        table_.assign(static_cast<size_t>(phases_ + 1) * static_cast<size_t>(taps_), 0.0f);
        const double i0_beta = bessel(beta);
        std::vector<double> row(static_cast<size_t>(taps_));
        for (int p = 0; p <= phases_; ++p) {
            const double shift = static_cast<double>(p) / phases_;
            double sum = 0;
            for (int j = 0; j < taps_; ++j) {
                const double t = (j - half_ + 1) - shift, x = 2 * cut * t, edge = t / half_;
                const double sinc = std::fabs(x) < 1e-12 ? 1.0 : std::sin(pi * x) / (pi * x);
                const double window = std::fabs(edge) >= 1 ? 0.0 : bessel(beta * std::sqrt(1 - edge * edge)) / i0_beta;
                row[static_cast<size_t>(j)] = 2 * cut * sinc * window;
                sum += row[static_cast<size_t>(j)];
            }
            // (Each phase sums to one: a steady level comes out as it went in.)
            for (int j = 0; j < taps_; ++j) table_[static_cast<size_t>(p) * static_cast<size_t>(taps_) + static_cast<size_t>(j)] = static_cast<float>(row[static_cast<size_t>(j)] / sum);
        }
        mixed_.resize(static_cast<size_t>(taps_));
        reset();
    }

    bool ok() const { return ok_; }

    // Forget the stream so far (after a seek).
    void reset() {
        held_.assign(static_cast<size_t>(std::max(half_ - 1, 0)) * static_cast<size_t>(channels_), 0.0f);
        at_ = 0; part_ = 0;
    }

    // More of the stream in (whole frames: a sample for every channel); what can be made of it is added to `out`.
    void push(std::span<const float> in, std::vector<float>& out) {
        if (!ok_) return;
        const size_t ch = static_cast<size_t>(channels_), frames = in.size() / ch;
        if (up_ == down_) { out.insert(out.end(), in.begin(), in.begin() + static_cast<ptrdiff_t>(frames * ch)); return; }
        held_.insert(held_.end(), in.begin(), in.begin() + static_cast<ptrdiff_t>(frames * ch));
        make(out);
    }

    // The end of the stream: the last outputs, which lean on silence after it.
    void finish(std::vector<float>& out) {
        if (!ok_ || up_ == down_) return;
        held_.insert(held_.end(), static_cast<size_t>(half_) * static_cast<size_t>(channels_), 0.0f);
        make(out);
        reset();
    }

private:
    static double bessel(double x) {                  // (the modified Bessel function of order nothing, by its series)
        double sum = 1, term = 1;
        for (int k = 1; k < 200; ++k) { term *= (x / (2 * k)) * (x / (2 * k)); sum += term; if (term < sum * 1e-17) break; }
        return sum;
    }

    void make(std::vector<float>& out) {
        const size_t ch = static_cast<size_t>(channels_), taps = static_cast<size_t>(taps_);
        const size_t have = held_.size() / ch;
        while (at_ + taps <= have) {
            // Where between two input samples this output falls: part_ of up_.
            const float* co;
            if (phases_ == up_) co = table_.data() + static_cast<size_t>(part_) * taps;
            else {
                const int64_t fine = part_ * phases_;
                const size_t p = static_cast<size_t>(fine / up_);
                const float w = static_cast<float>(static_cast<double>(fine % up_) / up_);
                const float* a = table_.data() + p * taps;
                const float* b = a + taps;
                for (size_t j = 0; j < taps; ++j) mixed_[j] = a[j] + (b[j] - a[j]) * w;
                co = mixed_.data();
            }
            const float* in = held_.data() + at_ * ch;
            if (ch == 1) {
                float sum[4] = {0, 0, 0, 0};
                for (size_t j = 0; j < taps; j += 4) for (size_t k = 0; k < 4; ++k) sum[k] += in[j + k] * co[j + k];      // (the taps come in fours)
                out.push_back((sum[0] + sum[1]) + (sum[2] + sum[3]));
            } else if (ch == 2) {
                float l[2] = {0, 0}, r[2] = {0, 0};
                for (size_t j = 0; j < taps; j += 2) for (size_t k = 0; k < 2; ++k) { l[k] += in[2 * (j + k)] * co[j + k]; r[k] += in[2 * (j + k) + 1] * co[j + k]; }
                out.push_back(l[0] + l[1]); out.push_back(r[0] + r[1]);
            } else {
                float sum[8] = {};
                for (size_t j = 0; j < taps; ++j) for (size_t c = 0; c < ch; ++c) sum[c] += in[j * ch + c] * co[j];
                out.insert(out.end(), sum, sum + ch);
            }
            part_ += down_;
            at_ += static_cast<size_t>(part_ / up_);
            part_ %= up_;
        }
        // What no later output needs goes. (at_ may be past all we hold, going far down.)
        const size_t drop = std::min(at_, have);
        held_.erase(held_.begin(), held_.begin() + static_cast<ptrdiff_t>(drop * ch));
        at_ -= drop;
    }

    int channels_ = 0, half_ = 0, taps_ = 0, phases_ = 0;
    int64_t up_ = 1, down_ = 1, part_ = 0;
    size_t at_ = 0;                              // the frame in held_ where the next output's taps begin
    bool ok_ = false;
    std::vector<float> table_, held_, mixed_;
};

}  // namespace fbx::media
