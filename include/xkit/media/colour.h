// Decoded video to the screen's pixels: Y'CbCr (4:2:0, 4:2:2, 4:4:4 or grey; 8 to 16 bits)
// to BGRA, 8 bits each. Our own, in place of ffmpeg's swscale for this. MIT.
//
// The numbers are the standards' own: Kr and Kb from ITU-R BT.601, BT.709 and BT.2020, the
// "limited" range's 16..235 / 16..240 (scaled for deeper samples) or the full range. Chroma
// that's coarser than the picture is spread with the weights of where its samples sit: at
// the left of each pair across (as MPEG-2, H.264, VP9 and AV1 have it by default), and
// between the two rows down. Whole-number arithmetic throughout, so every machine gives
// the same picture; within one step of the exact answer.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace fbx::media {

enum class Matrix { Bt601, Bt709, Bt2020 };

struct Planes {
    const uint8_t* y = nullptr; const uint8_t* u = nullptr; const uint8_t* v = nullptr;     // (u, v null: grey)
    ptrdiff_t y_stride = 0, c_stride = 0;       // in bytes
    int w = 0, h = 0;
    int sx = 1, sy = 1;                         // chroma is 1/2^sx across and 1/2^sy down
    int bits = 8;                               // above 8: samples are 16-bit, this machine's order
    Matrix matrix = Matrix::Bt709;
    bool full_range = false;
    bool red_first = false;                     // RGBA out, not BGRA
    // Where a colour sample lies across, when there's one to two columns (sx): on the left
    // one of its pair, as video has it, or between the two (`centred`), as JPEG and WebP do.
    // (Down, it lies between its two rows for all of them.)
    bool centred = false;
};

class ToBgra {
public:
    // `to` gets h rows of w*4 bytes, `stride` apart. False if what's asked can't be.
    bool convert(const Planes& given, uint8_t* to, ptrdiff_t stride) {
        // (Red first: blue's place gets what red's would, which is the same sum with the two colour planes and their numbers changed over.)
        Planes p = given;
        if (p.red_first) std::swap(p.u, p.v);
        if (!p.y || p.w <= 0 || p.h <= 0 || p.w > 16384 || p.h > 16384 || p.bits < 8 || p.bits > 16 || p.sx < 0 || p.sx > 1 || p.sy < 0 || p.sy > 1) return false;
        const bool grey = !p.u || !p.v;
        const int cw = (p.w + p.sx) >> p.sx, ch = (p.h + p.sy) >> p.sy;
        // The standard's numbers as whole numbers, for samples of this depth.
        double kr = p.matrix == Matrix::Bt601 ? 0.299 : p.matrix == Matrix::Bt709 ? 0.2126 : 0.2627;
        double kb = p.matrix == Matrix::Bt601 ? 0.114 : p.matrix == Matrix::Bt709 ? 0.0722 : 0.0593;
        if (p.red_first) std::swap(kr, kb);
        const double kg = 1 - kr - kb, top = static_cast<double>((1 << p.bits) - 1), unit = static_cast<double>(1 << (p.bits - 8));
        const double y_span = p.full_range ? top : 219 * unit, c_span = p.full_range ? top : 224 * unit;
        const int y_off = p.full_range ? 0 : 16 << (p.bits - 8), c_mid = 1 << (p.bits - 1);
        // (Deeper samples have smaller numbers to multiply by: as many more bits after the point, to be as exact.)
        // (Up to 12 bits, nearly all video: one bit fewer, so that every number fits the 16-bit steps the fast path takes.)
        const int frac = p.bits <= 12 ? 13 + (p.bits - 8) : 14 + (p.bits - 8);
        const auto fixed = [frac](double v) { return static_cast<int64_t>(v * static_cast<double>(int64_t{1} << frac) + (v < 0 ? -0.5 : 0.5)); };
        const int64_t ky = fixed(255 / y_span);
        const int64_t rv = fixed(255 * 2 * (1 - kr) / c_span), bu = fixed(255 * 2 * (1 - kb) / c_span);
        const int64_t gu = fixed(-255 * 2 * (1 - kb) * kb / kg / c_span), gv = fixed(-255 * 2 * (1 - kr) * kr / kg / c_span);
        row_u_.assign(static_cast<size_t>(p.w) + 1, 0);
        row_v_.assign(static_cast<size_t>(p.w) + 1, 0);
        const K k{ky, rv, bu, gu, gv, y_off, c_mid, frac + 3};
        if (p.bits == 8) rowsFast<uint8_t>(p, k, grey, cw, ch, to, stride);
        else if (p.bits <= 12) rowsFast<uint16_t>(p, k, grey, cw, ch, to, stride);
        else rows<uint16_t, int64_t>(p, k, grey, cw, ch, to, stride);
        return true;
    }

private:
    struct K { int64_t ky, rv, bu, gu, gv; int y_off, c_mid, shift; };

public:
    bool plain_only = false;                    // (for the tests: the one-pixel-at-a-time path alone, to hold the fast one against)

private:
    // Samples of up to 12 bits. The same whole-number sums as below, eight pixels at a time where the
    // processor can (SSE2, which every amd64 has), and one at a time for the rest of a row
    // and elsewhere: both give the same bytes.
    template <typename S>
    void rowsFast(const Planes& p, const K& k, bool grey, int cw, int ch, uint8_t* to, ptrdiff_t stride) {
        const int32_t ky = static_cast<int32_t>(k.ky), rv = static_cast<int32_t>(k.rv), bu = static_cast<int32_t>(k.bu), gu = static_cast<int32_t>(k.gu), gv = static_cast<int32_t>(k.gv);
        const int32_t half = 1 << (k.shift - 1), y_off = k.y_off;
        const int shift = k.shift, w = p.w, mid8 = 8 * k.c_mid;
        u16_.assign(static_cast<size_t>(w) + 16, 0);
        mix_.assign(static_cast<size_t>(w) + 17, 0);
        v16_.assign(static_cast<size_t>(w) + 16, 0);
        for (int y = 0; y < p.h; ++y) {
            if (!grey) {
                int r0 = y, r1 = y, w0 = 4, w1 = 0;
                if (p.sy) {
                    r0 = y / 2; w0 = 3; w1 = 1;
                    r1 = std::clamp((y & 1) ? r0 + 1 : r0 - 1, 0, ch - 1);
                }
                for (int c = 0; c < 2; ++c) {
                    const uint8_t* plane = c == 0 ? p.u : p.v;
                    const S* __restrict a = static_cast<const S*>(static_cast<const void*>(plane + r0 * p.c_stride));
                    const S* __restrict b = static_cast<const S*>(static_cast<const void*>(plane + r1 * p.c_stride));
                    int16_t* __restrict out = c == 0 ? u16_.data() : v16_.data();
                    // The two rows weighed into one (4 times the value), with its last sample once more after it.
                    int16_t* __restrict t = mix_.data() + 1;      // (room for the first sample once more before it)
                    const int n = p.sx ? cw : w;
                    int i = 0;
#if defined(__SSE2__)
                    if (!plain_only) {
                        const __m128i zero = _mm_setzero_si128(), k0 = _mm_set1_epi16(static_cast<int16_t>(w0)), k1 = _mm_set1_epi16(static_cast<int16_t>(w1));
                        for (; i + 8 <= n; i += 8) {
                            const __m128i a16 = eight(a + i, zero), b16 = eight(b + i, zero);
                            _mm_storeu_si128(reinterpret_cast<__m128i*>(t + i), _mm_add_epi16(_mm_mullo_epi16(a16, k0), _mm_mullo_epi16(b16, k1)));
                        }
                    }
#endif
                    for (; i < n; ++i) t[i] = static_cast<int16_t>(w0 * a[i] + w1 * b[i]);
                    t[n] = t[n - 1];
                    t[-1] = t[0];
                    // Spread across to 8 times the value, less 8 times the middle (within ±1024). Even
                    // columns sit on a chroma sample; odd ones lie midway to the next, the last to itself.
                    i = 0;
#if defined(__SSE2__)
                    if (!plain_only) {
                        const __m128i mid = _mm_set1_epi16(static_cast<int16_t>(mid8));
                        if (!p.sx) for (; i + 8 <= n; i += 8) {
                            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i));
                            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), _mm_sub_epi16(_mm_slli_epi16(v, 1), mid));
                        }
                        else if (p.centred) for (const __m128i one = _mm_set1_epi16(1); i + 8 <= n; i += 8) {
                            // (A quarter of the way to the sample before, and to the one after: 3 and 1, halved to 8 times the value.)
                            const __m128i here = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i)), next = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i + 1)),
                                          before = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i - 1));
                            const __m128i three = _mm_add_epi16(_mm_add_epi16(here, _mm_slli_epi16(here, 1)), one);
                            const __m128i even = _mm_sub_epi16(_mm_srli_epi16(_mm_add_epi16(three, before), 1), mid), odd = _mm_sub_epi16(_mm_srli_epi16(_mm_add_epi16(three, next), 1), mid);
                            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 2 * i), _mm_unpacklo_epi16(even, odd));
                            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 2 * i + 8), _mm_unpackhi_epi16(even, odd));
                        }
                        else for (; i + 8 <= n; i += 8) {
                            const __m128i here = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i)), next = _mm_loadu_si128(reinterpret_cast<const __m128i*>(t + i + 1));
                            const __m128i even = _mm_sub_epi16(_mm_slli_epi16(here, 1), mid), odd = _mm_sub_epi16(_mm_add_epi16(here, next), mid);
                            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 2 * i), _mm_unpacklo_epi16(even, odd));
                            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 2 * i + 8), _mm_unpackhi_epi16(even, odd));
                        }
                    }
#endif
                    if (!p.sx) for (; i < n; ++i) out[i] = static_cast<int16_t>(2 * t[i] - mid8);
                    else if (p.centred) for (; i < n; ++i) {
                        out[2 * i] = static_cast<int16_t>(((3 * t[i] + t[i - 1] + 1) >> 1) - mid8);
                        out[2 * i + 1] = static_cast<int16_t>(((3 * t[i] + t[i + 1] + 1) >> 1) - mid8);
                    }
                    else for (; i < n; ++i) {
                        out[2 * i] = static_cast<int16_t>(2 * t[i] - mid8);
                        out[2 * i + 1] = static_cast<int16_t>(t[i] + t[i + 1] - mid8);      // (one past an odd width's end: there's room, and it isn't used)
                    }
                }
            }
            const S* __restrict yr = static_cast<const S*>(static_cast<const void*>(p.y + y * p.y_stride));
            uint8_t* __restrict o = to + y * stride;
            const int16_t* __restrict ur = u16_.data();
            const int16_t* __restrict vr = v16_.data();
            int x = 0;
            // Samples of 8 bits (nearly all video) by 16-bit steps, twice as many at once: each product keeps
            // 4 bits after the point, so the sum is within an eighth of the exact one before it's rounded.
            if constexpr (sizeof(S) == 1) {
                const auto k16 = [](int32_t v) { return static_cast<int16_t>(v); };
#if defined(__SSE2__)
                if (!plain_only) {
                    const __m128i zero = _mm_setzero_si128(), off = _mm_set1_epi16(static_cast<int16_t>(y_off)), round = _mm_set1_epi16(9), ones = _mm_set1_epi8(static_cast<char>(0xFF));
                    const __m128i kY = _mm_set1_epi16(k16(ky)), kRV = _mm_set1_epi16(k16(rv)), kBU = _mm_set1_epi16(k16(bu)), kGU = _mm_set1_epi16(k16(gu)), kGV = _mm_set1_epi16(k16(gv));
                    for (; x + 8 <= w; x += 8) {
                        const __m128i y16 = _mm_slli_epi16(_mm_sub_epi16(eight(yr + x, zero), off), 7);
                        const __m128i u = _mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ur + x)), 4), v = _mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(vr + x)), 4);
                        const __m128i luma = _mm_add_epi16(_mm_mulhi_epi16(y16, kY), round);
                        const __m128i r = _mm_srai_epi16(_mm_add_epi16(luma, _mm_mulhi_epi16(v, kRV)), 4);
                        const __m128i g = _mm_srai_epi16(_mm_add_epi16(luma, _mm_add_epi16(_mm_mulhi_epi16(u, kGU), _mm_mulhi_epi16(v, kGV))), 4);
                        const __m128i b = _mm_srai_epi16(_mm_add_epi16(luma, _mm_mulhi_epi16(u, kBU)), 4);
                        const __m128i r8 = _mm_packus_epi16(r, zero), g8 = _mm_packus_epi16(g, zero), b8 = _mm_packus_epi16(b, zero);
                        const __m128i bg = _mm_unpacklo_epi8(b8, g8), ra = _mm_unpacklo_epi8(r8, ones);
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(o + 4 * x), _mm_unpacklo_epi16(bg, ra));
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(o + 4 * x + 16), _mm_unpackhi_epi16(bg, ra));
                    }
                }
#endif
                for (; x < w; ++x) {
                    const auto high = [](int32_t a, int32_t by) { return (a * by) >> 16; };
                    const int32_t luma = high((static_cast<int32_t>(yr[x]) - y_off) * 128, k16(ky)) + 9;
                    const int32_t u = ur[x] * 16, v = vr[x] * 16;
                    const int32_t r = (luma + high(v, k16(rv))) >> 4, g = (luma + high(u, k16(gu)) + high(v, k16(gv))) >> 4, b = (luma + high(u, k16(bu))) >> 4;
                    o[4 * x] = static_cast<uint8_t>(std::clamp(b, 0, 255));
                    o[4 * x + 1] = static_cast<uint8_t>(std::clamp(g, 0, 255));
                    o[4 * x + 2] = static_cast<uint8_t>(std::clamp(r, 0, 255));
                    o[4 * x + 3] = 255;
                }
                continue;
            }
#if defined(__SSE2__)
            if (!plain_only) {
                const __m128i zero = _mm_setzero_si128(), off = _mm_set1_epi16(static_cast<int16_t>(y_off));
                const __m128i kY = _mm_set1_epi32(ky & 0xFFFF), kHalf = _mm_set1_epi32(half);
                const auto pair = [](int32_t lo, int32_t hi) { return _mm_set1_epi32(static_cast<int32_t>((static_cast<uint32_t>(hi) & 0xFFFF) << 16 | (static_cast<uint32_t>(lo) & 0xFFFF))); };
                const __m128i kR = pair(0, rv), kG = pair(gu, gv), kB = pair(bu, 0), ones = _mm_set1_epi8(static_cast<char>(0xFF));
                const __m128i count = _mm_cvtsi32_si128(shift);
                for (; x + 8 <= w; x += 8) {
                    const __m128i y16 = _mm_sub_epi16(eight(yr + x, zero), off);
                    const __m128i u = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ur + x)), v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(vr + x));
                    __m128i rgb[3];
                    for (int half_of = 0; half_of < 2; ++half_of) {
                        // Four pixels: each sample beside a zero (luma) or its pair (u beside v), so one
                        // multiply-and-add gives the 32-bit sum.
                        const __m128i yy = half_of ? _mm_unpackhi_epi16(y16, zero) : _mm_unpacklo_epi16(y16, zero);
                        const __m128i uv = half_of ? _mm_unpackhi_epi16(u, v) : _mm_unpacklo_epi16(u, v);
                        const __m128i luma = _mm_add_epi32(_mm_slli_epi32(_mm_madd_epi16(yy, kY), 3), kHalf);
                        const __m128i r = _mm_sra_epi32(_mm_add_epi32(luma, _mm_madd_epi16(uv, kR)), count);
                        const __m128i g = _mm_sra_epi32(_mm_add_epi32(luma, _mm_madd_epi16(uv, kG)), count);
                        const __m128i b = _mm_sra_epi32(_mm_add_epi32(luma, _mm_madd_epi16(uv, kB)), count);
                        if (!half_of) { rgb[0] = r; rgb[1] = g; rgb[2] = b; }
                        else { rgb[0] = _mm_packs_epi32(rgb[0], r); rgb[1] = _mm_packs_epi32(rgb[1], g); rgb[2] = _mm_packs_epi32(rgb[2], b); }
                    }
                    // To bytes (which holds them within 0..255), then b, g, r, 255 side by side.
                    const __m128i r8 = _mm_packus_epi16(rgb[0], zero), g8 = _mm_packus_epi16(rgb[1], zero), b8 = _mm_packus_epi16(rgb[2], zero);
                    const __m128i bg = _mm_unpacklo_epi8(b8, g8), ra = _mm_unpacklo_epi8(r8, ones);
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(o + 4 * x), _mm_unpacklo_epi16(bg, ra));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(o + 4 * x + 16), _mm_unpackhi_epi16(bg, ra));
                }
            }
#endif
            for (; x < w; ++x) {
                const int32_t luma = (static_cast<int32_t>(yr[x]) - y_off) * ky * 8 + half;
                const int32_t u = ur[x], v = vr[x];
                const int32_t r = (luma + v * rv) >> shift, g = (luma + u * gu + v * gv) >> shift, b = (luma + u * bu) >> shift;
                o[4 * x] = static_cast<uint8_t>(std::clamp(b, 0, 255));
                o[4 * x + 1] = static_cast<uint8_t>(std::clamp(g, 0, 255));
                o[4 * x + 2] = static_cast<uint8_t>(std::clamp(r, 0, 255));
                o[4 * x + 3] = 255;
            }
        }
    }
#if defined(__SSE2__)
    // Eight samples as eight 16-bit numbers.
    static __m128i eight(const uint8_t* at, __m128i zero) { return _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(at)), zero); }
    static __m128i eight(const uint16_t* at, __m128i) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(at)); }
#endif
    std::vector<int16_t> u16_, v16_, mix_;

    // S: a sample as it lies in memory; I: what the sums are kept in.
    template <typename S, typename I>
    void rows(const Planes& p, const K& k, bool grey, int cw, int ch, uint8_t* to, ptrdiff_t stride) {
        const I ky = static_cast<I>(k.ky), rv = static_cast<I>(k.rv), bu = static_cast<I>(k.bu), gu = static_cast<I>(k.gu), gv = static_cast<I>(k.gv);
        const I half = I{1} << (k.shift - 1), mid8 = static_cast<I>(8 * k.c_mid), y_off = static_cast<I>(k.y_off);
        const int shift = k.shift, w = p.w;              // (kept here: bytes written to the picture could be anything, as the compiler sees it)
        const auto samples = [](const uint8_t* row) { return static_cast<const S*>(static_cast<const void*>(row)); };
        int* us = row_u_.data();
        int* vs = row_v_.data();
        for (int y = 0; y < p.h; ++y) {
            if (!grey) {
                // The two chroma rows this picture row lies between, and how near each (in quarters);
                // then spread across, to 8 times the value (the rounding is done once, at the end).
                int r0 = y, r1 = y, w0 = 4, w1 = 0;
                if (p.sy) {
                    r0 = y / 2; w0 = 3; w1 = 1;
                    r1 = std::clamp((y & 1) ? r0 + 1 : r0 - 1, 0, ch - 1);
                }
                for (int c = 0; c < 2; ++c) {
                    const uint8_t* plane = c == 0 ? p.u : p.v;
                    const S* a = samples(plane + r0 * p.c_stride);
                    const S* b = samples(plane + r1 * p.c_stride);
                    int* out = c == 0 ? us : vs;
                    if (!p.sx) for (int x = 0; x < p.w; ++x) out[x] = 2 * (w0 * a[x] + w1 * b[x]);
                    else if (p.centred) {
                        // (Each column a quarter of the way from its own sample to the one before, or after.)
                        for (int i = 0; i < cw; ++i) {
                            const int here = w0 * a[i] + w1 * b[i];
                            const int h = std::max(i - 1, 0), j = std::min(i + 1, cw - 1), before = w0 * a[h] + w1 * b[h], next = w0 * a[j] + w1 * b[j];
                            out[2 * i] = (3 * here + before + 1) >> 1;
                            if (2 * i + 1 < p.w) out[2 * i + 1] = (3 * here + next + 1) >> 1;
                        }
                    }
                    else {
                        // (Even columns sit on a chroma sample; odd ones lie midway to the next, the last to itself.)
                        for (int i = 0; i < cw; ++i) {
                            const int here = w0 * a[i] + w1 * b[i];
                            const int j = std::min(i + 1, cw - 1), next = w0 * a[j] + w1 * b[j];
                            out[2 * i] = 2 * here;
                            if (2 * i + 1 < p.w) out[2 * i + 1] = here + next;
                        }
                    }
                }
            }
            const S* __restrict yr = samples(p.y + y * p.y_stride);
            uint8_t* __restrict o = to + y * stride;
            const int* __restrict ur = us;
            const int* __restrict vr = vs;
            if (grey) { std::fill(us, us + w, static_cast<int>(mid8)); std::fill(vs, vs + w, static_cast<int>(mid8)); }
            for (int x = 0; x < w; ++x) {
                const I luma = (static_cast<I>(yr[x]) - y_off) * ky * 8 + half;
                const I u = static_cast<I>(ur[x]) - mid8, v = static_cast<I>(vr[x]) - mid8;
                const I r = (luma + v * rv) >> shift, g = (luma + u * gu + v * gv) >> shift, b = (luma + u * bu) >> shift;
                o[4 * x] = static_cast<uint8_t>(std::clamp<I>(b, 0, 255));
                o[4 * x + 1] = static_cast<uint8_t>(std::clamp<I>(g, 0, 255));
                o[4 * x + 2] = static_cast<uint8_t>(std::clamp<I>(r, 0, 255));
                o[4 * x + 3] = 255;
            }
        }
    }
    std::vector<int> row_u_, row_v_;
};

// The other way, for what an encoder is given: BGRA to Y'CbCr planes, 8 bits, chroma halved
// both ways (4:2:0, as H.264's encoders take). The same standards' numbers, and chroma
// taken where ToBgra expects it to sit: over each pair of rows, and at the left pixel of
// each pair across (so with the pixel on either side at half weight). Whole numbers
// throughout; white, black and every grey come out exactly so (chroma 128 for all greys).
struct PlanesOut {
    uint8_t* y = nullptr; uint8_t* u = nullptr; uint8_t* v = nullptr;
    ptrdiff_t y_stride = 0, c_stride = 0;       // in bytes; chroma is (w + 1) / 2 by (h + 1) / 2
    Matrix matrix = Matrix::Bt709;
    bool full_range = false;
};

class FromBgra {
public:
    bool plain_only = false;                    // (for the tests)

    // `from` holds h rows of w*4 bytes (blue, green, red, and a fourth that's ignored), `stride` apart.
    bool convert(const uint8_t* from, ptrdiff_t stride, int w, int h, const PlanesOut& p) {
        if (!from || !p.y || !p.u || !p.v || w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
        const double kr = p.matrix == Matrix::Bt601 ? 0.299 : p.matrix == Matrix::Bt709 ? 0.2126 : 0.2627;
        const double kb = p.matrix == Matrix::Bt601 ? 0.114 : p.matrix == Matrix::Bt709 ? 0.0722 : 0.0593;
        const double kg = 1 - kr - kb, y_span = p.full_range ? 255 : 219, c_span = p.full_range ? 255 : 224;
        const int y_off = p.full_range ? 0 : 16;
        const auto fixed = [](double v) { return static_cast<int>(v * (1 << 15) + (v < 0 ? -0.5 : 0.5)); };
        // Luma's three numbers sum to exactly the span, chroma's to exactly nothing: what rounding leaves goes to green.
        const int yr = fixed(kr * y_span / 255), yb = fixed(kb * y_span / 255), yg = fixed(y_span / 255) - yr - yb;
        const int ub = fixed(0.5 * c_span / 255), ur = fixed(-kr / (2 * (1 - kb)) * c_span / 255), ug = -ub - ur;
        const int vr = fixed(0.5 * c_span / 255), vb = fixed(-kb / (2 * (1 - kr)) * c_span / 255), vg = -vr - vb;
        (void)kg;
        const int y_round = (y_off << 15) + (1 << 14);
        for (int y = 0; y < h; ++y) {
            const uint8_t* in = from + y * stride;
            uint8_t* out = p.y + y * p.y_stride;
            int x = 0;
#if defined(__SSE2__)
            if (!plain_only) {
                const __m128i zero = _mm_setzero_si128(), round = _mm_set1_epi32(y_round);
                const __m128i k = _mm_setr_epi16(static_cast<short>(yb), static_cast<short>(yg), static_cast<short>(yr), 0, static_cast<short>(yb), static_cast<short>(yg), static_cast<short>(yr), 0);
                for (; x + 8 <= w; x += 8) {
                    __m128i sums[2];
                    for (int half = 0; half < 2; ++half) {
                        const __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 4 * (x + 4 * half)));
                        // Each pixel: blue's and green's products in one 32-bit number, red's in the next; the two added.
                        const __m128i a = _mm_madd_epi16(_mm_unpacklo_epi8(px, zero), k), b = _mm_madd_epi16(_mm_unpackhi_epi8(px, zero), k);
                        const __m128i lo = _mm_add_epi32(a, _mm_srli_epi64(a, 32)), hi = _mm_add_epi32(b, _mm_srli_epi64(b, 32));      // (in lanes 0 and 2)
                        const __m128i four = _mm_unpacklo_epi64(_mm_shuffle_epi32(lo, _MM_SHUFFLE(3, 3, 2, 0)), _mm_shuffle_epi32(hi, _MM_SHUFFLE(3, 3, 2, 0)));
                        sums[half] = _mm_srai_epi32(_mm_add_epi32(four, round), 15);
                    }
                    const __m128i v = _mm_packs_epi32(sums[0], sums[1]);
                    _mm_storel_epi64(reinterpret_cast<__m128i*>(out + x), _mm_packus_epi16(v, v));
                }
            }
#endif
            for (; x < w; ++x) out[x] = static_cast<uint8_t>((yb * in[4 * x] + yg * in[4 * x + 1] + yr * in[4 * x + 2] + y_round) >> 15);
        }
        // Chroma: each pair of rows added (per colour), then across with weights 1, 2, 1: eight pixels' worth.
        const int cw = (w + 1) / 2, ch = (h + 1) / 2;
        pair_.resize(static_cast<size_t>(w) * 4);
        const int c_round = (128 << 18) + (1 << 17);
        for (int cy = 0; cy < ch; ++cy) {
            const uint8_t* a = from + (2 * cy) * stride;
            const uint8_t* b = from + std::min(2 * cy + 1, h - 1) * stride;
            uint16_t* s = pair_.data();
            for (int i = 0; i < 4 * w; ++i) s[i] = static_cast<uint16_t>(a[i] + b[i]);
            uint8_t* u = p.u + cy * p.c_stride;
            uint8_t* v = p.v + cy * p.c_stride;
            for (int cx = 0; cx < cw; ++cx) {
                const uint16_t* m = s + 8 * cx;
                const uint16_t* l = cx ? m - 4 : m;
                const uint16_t* r = 2 * cx + 1 < w ? m + 4 : m;
                const int blue = l[0] + 2 * m[0] + r[0], green = l[1] + 2 * m[1] + r[1], red = l[2] + 2 * m[2] + r[2];
                u[cx] = static_cast<uint8_t>(std::clamp((ub * blue + ug * green + ur * red + c_round) >> 18, 0, 255));
                v[cx] = static_cast<uint8_t>(std::clamp((vb * blue + vg * green + vr * red + c_round) >> 18, 0, 255));
            }
        }
        return true;
    }

private:
    std::vector<uint16_t> pair_;
};

}  // namespace fbx::media
