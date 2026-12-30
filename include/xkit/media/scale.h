// Our own picture scaling: an 8-bit picture of one to four channels (a plane of a video
// frame, or BGRA) to any other size. Each output pixel is a weighted sum of the input
// pixels around the place it falls, first along the rows, then down the columns; going
// down in size the weights spread over all the pixels an output covers, so nothing
// shimmers. The weights are worked out once for a pair of sizes: make a Scaler, and use it
// for every frame. MIT.
//
// A picture with see-through parts should have its colours already multiplied by its
// alpha (as ours are), or colour leaks in from pixels that can't be seen.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace fbx::media {

class Scaler {
public:
    enum class Filter {
        Box,        // the average of what an output pixel covers, each input pixel by how much of it is covered
        Linear,     // between the two nearest: quick, soft
        Cubic,      // Catmull-Rom: sharp without much ringing; the usual choice
        Lanczos,    // three lobes: the sharpest
    };

    Scaler(int from_w, int from_h, int to_w, int to_h, int channels, Filter filter = Filter::Cubic)
        : sw_(from_w), sh_(from_h), dw_(to_w), dh_(to_h), ch_(channels) {
        const int most = 16384;
        if (from_w < 1 || from_h < 1 || to_w < 1 || to_h < 1 || from_w > most || from_h > most || to_w > most || to_h > most || channels < 1 || channels > 4) return;
        ok_ = weights(from_w, to_w, filter, across_) && weights(from_h, to_h, filter, down_);
        if (!ok_) return;
        mid_.resize(static_cast<size_t>(sh_) * static_cast<size_t>(dw_) * static_cast<size_t>(ch_));
    }

    bool ok() const { return ok_; }

    // For tests: no quick paths.
    bool plain_only = false;

    // `from` holds from_h rows of from_w pixels, each row `from_stride` bytes after the last;
    // `to` likewise. The two must not overlap.
    void scale(const uint8_t* from, ptrdiff_t from_stride, uint8_t* to, ptrdiff_t to_stride) {
        if (!ok_) return;
        const size_t ch = static_cast<size_t>(ch_), row = static_cast<size_t>(dw_) * ch;
        if (sw_ == dw_ && sh_ == dh_) { for (int y = 0; y < sh_; ++y) std::memcpy(to + y * to_stride, from + y * from_stride, row); return; }
        // Along the rows: every input row to the new width, kept with six more bits.
        for (int y = 0; y < sh_; ++y) {
            const uint8_t* in = from + y * from_stride;
            int16_t* out = mid_.data() + static_cast<size_t>(y) * row;
            const int taps = across_.taps;
            for (int x = 0; x < dw_; ++x) {
                const uint8_t* p = in + static_cast<size_t>(across_.first[static_cast<size_t>(x)]) * ch;
                const int16_t* w = across_.weight.data() + static_cast<size_t>(x) * static_cast<size_t>(taps);
                if (ch == 4) {
#if defined(__SSE2__)
                    if (!plain_only) {
                        __m128i sum = _mm_set1_epi32(128);
                        const __m128i zero = _mm_setzero_si128();
                        for (int k = 0; k < taps; ++k) {
                            int32_t px;
                            std::memcpy(&px, p + 4 * k, 4);
                            const __m128i v = _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(px), zero), zero);      // four 32-bit numbers
                            sum = _mm_add_epi32(sum, _mm_madd_epi16(v, _mm_set1_epi32(static_cast<uint16_t>(w[k]))));
                        }
                        _mm_storel_epi64(reinterpret_cast<__m128i*>(out + 4 * x), _mm_packs_epi32(_mm_srai_epi32(sum, 8), zero));
                        continue;
                    }
#endif
                    int a = 128, b = 128, c = 128, d = 128;
                    for (int k = 0; k < taps; ++k) { a += w[k] * p[4 * k]; b += w[k] * p[4 * k + 1]; c += w[k] * p[4 * k + 2]; d += w[k] * p[4 * k + 3]; }
                    out[4 * x] = static_cast<int16_t>(a >> 8); out[4 * x + 1] = static_cast<int16_t>(b >> 8); out[4 * x + 2] = static_cast<int16_t>(c >> 8); out[4 * x + 3] = static_cast<int16_t>(d >> 8);
                } else {
                    for (size_t c = 0; c < ch; ++c) {
                        int sum = 128;
                        for (int k = 0; k < taps; ++k) sum += w[k] * p[static_cast<size_t>(k) * ch + c];
                        out[static_cast<size_t>(x) * ch + c] = static_cast<int16_t>(sum >> 8);
                    }
                }
            }
        }
        // Down the columns.
        for (int y = 0; y < dh_; ++y) {
            const int taps = down_.taps;
            const int16_t* w = down_.weight.data() + static_cast<size_t>(y) * static_cast<size_t>(taps);
            const int16_t* rows = mid_.data() + static_cast<size_t>(down_.first[static_cast<size_t>(y)]) * row;
            uint8_t* out = to + y * to_stride;
            size_t i = 0;
#if defined(__SSE2__)
            if (!plain_only) {
                const __m128i half = _mm_set1_epi32(1 << 19);
                for (; i + 8 <= row; i += 8) {
                    __m128i lo = half, hi = half;
                    int k = 0;
                    for (; k + 2 <= taps; k += 2) {              // two rows at a time: each pair of numbers times its pair of weights
                        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(rows + static_cast<size_t>(k) * row + i));
                        const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(rows + static_cast<size_t>(k + 1) * row + i));
                        const __m128i pair = _mm_set1_epi32(static_cast<int32_t>(static_cast<uint16_t>(w[k]) | static_cast<uint32_t>(static_cast<uint16_t>(w[k + 1])) << 16));
                        lo = _mm_add_epi32(lo, _mm_madd_epi16(_mm_unpacklo_epi16(a, b), pair));
                        hi = _mm_add_epi32(hi, _mm_madd_epi16(_mm_unpackhi_epi16(a, b), pair));
                    }
                    if (k < taps) {
                        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(rows + static_cast<size_t>(k) * row + i));
                        const __m128i pair = _mm_set1_epi32(static_cast<int32_t>(static_cast<uint16_t>(w[k])));
                        const __m128i zero = _mm_setzero_si128();
                        lo = _mm_add_epi32(lo, _mm_madd_epi16(_mm_unpacklo_epi16(a, zero), pair));
                        hi = _mm_add_epi32(hi, _mm_madd_epi16(_mm_unpackhi_epi16(a, zero), pair));
                    }
                    const __m128i v = _mm_packs_epi32(_mm_srai_epi32(lo, 20), _mm_srai_epi32(hi, 20));
                    _mm_storel_epi64(reinterpret_cast<__m128i*>(out + i), _mm_packus_epi16(v, v));
                }
            }
#endif
            for (; i < row; ++i) {
                int sum = 1 << 19;
                for (int k = 0; k < taps; ++k) sum += w[k] * rows[static_cast<size_t>(k) * row + i];
                out[i] = static_cast<uint8_t>(std::clamp(sum >> 20, 0, 255));
            }
        }
    }

private:
    // For each output place: the first input place it draws on, and `taps` weights that sum to 16384.
    struct Weights {
        int taps = 0;
        std::vector<int32_t> first;
        std::vector<int16_t> weight;
    };

    static double shape(Filter f, double x) {
        const double pi = 3.14159265358979323846;
        x = std::fabs(x);
        switch (f) {
            case Filter::Box: return 0;                 // (by overlap, in weights())
            case Filter::Linear: return x < 1 ? 1 - x : 0;
            case Filter::Cubic: return x < 1 ? 1.5 * x * x * x - 2.5 * x * x + 1 : x < 2 ? -0.5 * x * x * x + 2.5 * x * x - 4 * x + 2 : 0;
            case Filter::Lanczos: return x < 1e-9 ? 1 : x < 3 ? 3 * std::sin(pi * x) * std::sin(pi * x / 3) / (pi * pi * x * x) : 0;
        }
        return 0;
    }

    static bool weights(int from, int to, Filter filter, Weights& out) {
        const double step = static_cast<double>(from) / to, wide = std::max(step, 1.0);
        const double reach = filter == Filter::Box ? step / 2 + 0.5 : (filter == Filter::Linear ? 1 : filter == Filter::Cubic ? 2 : 3) * wide;
        // (Every filter is nothing at its reach: the pixels that count lie strictly within it.)
        const int taps = std::min(from, static_cast<int>(std::ceil(2 * reach)));
        out.taps = taps;
        out.first.assign(static_cast<size_t>(to), 0);
        out.weight.assign(static_cast<size_t>(to) * static_cast<size_t>(taps), 0);
        std::vector<double> w(static_cast<size_t>(taps));
        for (int i = 0; i < to; ++i) {
            // Where output i's middle falls among the input's pixels.
            const double middle = (i + 0.5) * step - 0.5;
            const int first = std::clamp(static_cast<int>(std::floor(middle - reach)) + 1, 0, from - taps);
            std::fill(w.begin(), w.end(), 0.0);
            double sum = 0;
            const int lo = static_cast<int>(std::floor(middle - reach)), hi = static_cast<int>(std::ceil(middle + reach));
            for (int j = lo; j <= hi; ++j) {
                // (Box: how much of pixel j, half a pixel each way, lies within the output pixel's span.)
                const double v = filter == Filter::Box ? std::max(0.0, std::min(j + 0.5, middle + step / 2) - std::max(j - 0.5, middle - step / 2)) : shape(filter, (j - middle) / wide);
                if (v == 0) continue;
                // (Past an edge the edge pixel stands in; past our run of taps there's nothing to speak of.)
                const int at = std::clamp(std::clamp(j, 0, from - 1) - first, 0, taps - 1);
                w[static_cast<size_t>(at)] += v; sum += v;
            }
            if (sum == 0) { w[static_cast<size_t>(std::clamp(static_cast<int>(std::lround(middle)) - first, 0, taps - 1))] = 1; sum = 1; }
            // To whole 16384ths that sum to exactly 16384: what rounding leaves over goes to the largest.
            int16_t* q = out.weight.data() + static_cast<size_t>(i) * static_cast<size_t>(taps);
            int total = 0, largest = 0;
            for (int k = 0; k < taps; ++k) {
                const long v = std::lround(w[static_cast<size_t>(k)] / sum * 16384);
                if (v > 32767 || v < -32768) return false;
                q[k] = static_cast<int16_t>(v); total += static_cast<int>(v);
                if (q[k] > q[largest]) largest = k;
            }
            const int fixed = q[largest] + (16384 - total);
            if (fixed > 32767) return false;
            q[largest] = static_cast<int16_t>(fixed);
            out.first[static_cast<size_t>(i)] = first;
        }
        return true;
    }

    int sw_, sh_, dw_, dh_, ch_;
    bool ok_ = false;
    Weights across_, down_;
    std::vector<int16_t> mid_;
};

}  // namespace fbx::media
