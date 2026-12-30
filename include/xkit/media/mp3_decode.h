// Our own MP3 decoder: MPEG-1, MPEG-2 and MPEG-2.5 audio layer III, a frame in, samples out.
// Written from ISO/IEC 11172-3 and 13818-3, each step as the standard has it and by the
// plain formula (the transforms are short; a frame is a few hundred thousand multiplies).
// The standard's fixed tables are in mp3_tables.h, which says where they're from. MIT.
//
// A frame comes from anywhere: every count in it is held against what a frame can hold,
// reading past the bits there are gives zeros and ends the granule, and nothing indexes a
// table by a number from the file that hasn't been held against the table's size.
#pragma once

#include "mp3_tables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace fbx::media {

class Mp3Decoder {
public:
    int channels() const { return channels_; }
    int rate() const { return rate_; }

    // One frame (its four header bytes first): 1152 or 576 samples for each channel, side by
    // side, within ±1. A frame that leans on bytes of frames we weren't given (the first
    // after a seek) gives silence of the right length. False for what isn't a layer III frame.
    bool decode(std::span<const uint8_t> f, std::vector<float>& out) {
        out.clear();
        if (f.size() < 4 || f[0] != 0xFF || (f[1] & 0xE0) != 0xE0) return false;
        const int version = (f[1] >> 3) & 3, layer = 4 - ((f[1] >> 1) & 3), rate_i = (f[2] >> 2) & 3, mode = f[3] >> 6, ext = (f[3] >> 4) & 3;
        if (version == 1 || layer != 3 || rate_i == 3 || (f[2] >> 4) == 15) return false;
        const bool mpeg1 = version == 3, crc = !(f[1] & 1);
        static const int kRates[3] = {44100, 48000, 32000};
        rate_ = kRates[rate_i] >> (mpeg1 ? 0 : version == 2 ? 1 : 2);
        channels_ = mode == 3 ? 1 : 2;
        // Which row of the band tables: 0 for 11.025 and 12 kHz, 1 for 8, then 22.05, 24, 16, 44.1, 48, 32.
        const int my_rate = rate_i + (((f[1] >> 3) & 1) + ((f[1] >> 4) & 1)) * 3, row = my_rate - (my_rate != 0);
        const int granules = mpeg1 ? 2 : 1, nch = channels_;
        const size_t side = mpeg1 ? (nch == 1 ? 17 : 32) : (nch == 1 ? 9 : 17), head = 4 + (crc ? 2 : 0);
        if (f.size() < head + side) return false;
        out.assign(static_cast<size_t>(granules) * 576 * static_cast<size_t>(nch), 0.0f);

        // The side information: where this frame's sound begins in the bytes kept from
        // earlier frames, and how each granule of each channel is packed.
        Bits s{f.subspan(head, side)};
        const int begin = static_cast<int>(s.get(mpeg1 ? 9 : 8));
        s.get(mpeg1 ? (nch == 1 ? 5 : 3) : (nch == 1 ? 1 : 2));
        int share[2] = {0, 0};
        if (mpeg1) for (int c = 0; c < nch; ++c) share[c] = static_cast<int>(s.get(4));
        Granule g[2][2];
        bool ok = true;
        for (int gr = 0; gr < granules; ++gr) for (int c = 0; c < nch; ++c) {
            Granule& x = g[gr][c];
            x.bits = static_cast<int>(s.get(12));
            x.big = static_cast<int>(s.get(9));
            x.gain = static_cast<int>(s.get(8));
            x.compress = static_cast<int>(s.get(mpeg1 ? 4 : 9));
            x.bands = mp3::kLong[row]; x.n_long = 22; x.n_short = 0;
            if (x.big > 288) ok = false;
            if (s.get(1)) {
                x.block = static_cast<int>(s.get(2));
                if (x.block == 0) ok = false;
                x.mixed = s.get(1) != 0;
                x.region0 = 7; x.region1 = 255;
                if (x.block == 2) {
                    if (!x.mixed) { x.region0 = 8; x.bands = mp3::kShort[row]; x.n_long = 0; x.n_short = 39; }
                    else { x.bands = mp3::kMixed[row]; x.n_long = mpeg1 ? 8 : 6; x.n_short = 30; }
                }
                x.table[0] = static_cast<int>(s.get(5)); x.table[1] = static_cast<int>(s.get(5)); x.table[2] = 0;
                for (int& w : x.sub_gain) w = static_cast<int>(s.get(3));
            } else {
                for (int& t : x.table) t = static_cast<int>(s.get(5));
                x.region0 = static_cast<int>(s.get(4)); x.region1 = static_cast<int>(s.get(3));
            }
            x.preflag = mpeg1 ? s.get(1) != 0 : x.compress >= 500;
            x.scale = static_cast<int>(s.get(1));
            x.quad_b = s.get(1) != 0;
        }
        // The second granule may take runs of scale factors from the first; never where
        // either holds short blocks (11172-3, 2.4.2.7, scfsi).
        if (mpeg1) for (int c = 0; c < nch; ++c) g[1][c].share = g[0][c].block != 2 && g[1][c].block != 2 ? share[c] : 0;

        // This frame's bytes join those kept; the sound begins `begin` bytes before them.
        const auto mine = f.subspan(head + side);
        const bool have = static_cast<size_t>(begin) <= kept_.size();
        std::vector<uint8_t> data;
        if (have) data.assign(kept_.end() - begin, kept_.end());
        data.insert(data.end(), mine.begin(), mine.end());
        kept_.insert(kept_.end(), mine.begin(), mine.end());
        if (kept_.size() > 2048) kept_.erase(kept_.begin(), kept_.end() - 1024);
        if (!ok || !have) { fresh(); return ok; }         // (silence, and nothing carried over into the next frame's sound)

        Bits in{data};
        const bool joint = mode == 1, intensity = joint && (ext & 1), mid_side = joint && (ext & 2);
        for (int gr = 0; gr < granules; ++gr) {
            for (int c = 0; c < nch; ++c) {
                Granule& x = g[gr][c];
                const size_t end = in.at + static_cast<size_t>(x.bits);
                scalefactors(in, x, c, mpeg1, intensity && c == 1);
                huffman(in, x, end, lines_[c]);
                in.at = end;
                requantize(x, c, mid_side, lines_[c]);
            }
            if (nch == 2) {
                if (intensity) intensityStereo(g[gr][0], g[gr][1], mpeg1, mid_side);
                else if (mid_side) for (int i = 0; i < 576; ++i) { const float a = lines_[0][i], b = lines_[1][i]; lines_[0][i] = a + b; lines_[1][i] = a - b; }
            }
            for (int c = 0; c < nch; ++c) {
                const Granule& x = g[gr][c];
                float* l = lines_[c];
                // How many of the 32 bands, from the bottom, are long ones in a block of short ones.
                const int long_bands = x.block == 2 ? ((x.mixed ? 2 : 0) << (my_rate == 2 ? 1 : 0)) : 32;
                if (x.n_short) reorder(l, x);
                // The bands' edges smoothed into each other (between long bands only).
                for (int b = 1; b < long_bands; ++b) for (int i = 0; i < 8; ++i) {
                    const float up = l[18 * b + i], down = l[18 * b - 1 - i];
                    l[18 * b + i] = up * t().cs[i] - down * t().ca[i];
                    l[18 * b - 1 - i] = up * t().ca[i] + down * t().cs[i];
                }
                hybrid(l, x.block, long_bands, c);
                synthesis(l, c, out.data() + static_cast<size_t>(gr) * 576 * static_cast<size_t>(nch) + static_cast<size_t>(c), nch);
            }
        }
        return true;
    }

    // For tests: every transform by its plain formula, to hold the quick ways against.
    bool plain = false;

    // Forget what's carried from frame to frame (after a seek).
    void reset() { kept_.clear(); fresh(); }

private:
    struct Bits {                                // (the high bits of each byte first; past the end, zeros)
        std::span<const uint8_t> b;
        size_t at = 0;
        uint32_t get(int n) {
            uint32_t v = 0;
            for (int i = 0; i < n; ++i, ++at) v = v << 1 | (at / 8 < b.size() ? (b[at / 8] >> (7 - at % 8)) & 1u : 0u);
            return v;
        }
    };
    struct Granule {
        int bits = 0, big = 0, gain = 0, compress = 0, block = 0, region0 = 0, region1 = 0, scale = 0, share = 0;
        int table[3] = {0, 0, 0}, sub_gain[3] = {0, 0, 0};
        bool mixed = false, preflag = false, quad_b = false;
        const uint8_t* bands = nullptr;          // each band's length, in the order of the stream; a 0 ends them
        int n_long = 0, n_short = 0;
        int factor[40] = {};                     // each band's scale factor
    };

    // What's worked out once: the cosines, the windows, the 4/3 powers, the code trees.
    struct Tables {
        float cs[8], ca[8], window[4][36], cos36[36][18], cos12[12][6], matrix[64][32], d[512];
        float lee[5][16];                        // 1 / (2 cos((2i + 1) pi / 2n)) for n = 2, 4, 8, 16, 32
        std::vector<float> pow43;
        std::vector<std::array<int16_t, 2>> tree[32];      // a node's two ways on; below zero: -(1 + (x << 4 | y))
        std::vector<std::array<int16_t, 2>> quad_a;
        Tables() {
            static const double c[8] = {-0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037};
            for (int i = 0; i < 8; ++i) { cs[i] = static_cast<float>(1 / std::sqrt(1 + c[i] * c[i])); ca[i] = static_cast<float>(-c[i] / std::sqrt(1 + c[i] * c[i])); }
            const double pi = 3.14159265358979323846;
            for (int i = 0; i < 36; ++i) {
                window[0][i] = static_cast<float>(std::sin(pi / 36 * (i + 0.5)));
                window[1][i] = static_cast<float>(i < 18 ? std::sin(pi / 36 * (i + 0.5)) : i < 24 ? 1 : i < 30 ? std::sin(pi / 12 * (i - 18 + 0.5)) : 0);
                window[2][i] = static_cast<float>(i < 12 ? std::sin(pi / 12 * (i + 0.5)) : 0);
                window[3][i] = static_cast<float>(i < 6 ? 0 : i < 12 ? std::sin(pi / 12 * (i - 6 + 0.5)) : i < 18 ? 1 : std::sin(pi / 36 * (i + 0.5)));
                for (int k = 0; k < 18; ++k) cos36[i][k] = static_cast<float>(std::cos(pi / 72 * (2 * i + 1 + 18) * (2 * k + 1)));
            }
            for (int i = 0; i < 12; ++i) for (int k = 0; k < 6; ++k) cos12[i][k] = static_cast<float>(std::cos(pi / 24 * (2 * i + 1 + 6) * (2 * k + 1)));
            for (int i = 0; i < 64; ++i) for (int k = 0; k < 32; ++k) matrix[i][k] = static_cast<float>(std::cos(pi / 64 * (16 + i) * (2 * k + 1)));
            for (int level = 0; level < 5; ++level) for (int i = 0; i < (1 << level); ++i) lee[level][i] = static_cast<float>(1 / (2 * std::cos(pi * (2 * i + 1) / (4 << level))));
            for (int i = 0; i < 512; ++i) d[i] = static_cast<float>(mp3::kWindow[i] / 65536.0);
            pow43.resize(8192 + 15);
            for (size_t i = 0; i < pow43.size(); ++i) pow43[i] = static_cast<float>(std::pow(static_cast<double>(i), 4.0 / 3.0));
            const auto grow = [](std::vector<std::array<int16_t, 2>>& tree, const mp3::Code* codes, int count) {
                tree.push_back({0, 0});
                for (int k = 0; k < count; ++k) {
                    size_t node = 0;
                    for (int bit = codes[k].length - 1; bit >= 0; --bit) {
                        const int way = (codes[k].code >> bit) & 1;
                        if (bit == 0) { tree[node][static_cast<size_t>(way)] = static_cast<int16_t>(-(1 + (codes[k].x << 4 | codes[k].y))); break; }
                        if (tree[node][static_cast<size_t>(way)] == 0) { tree[node][static_cast<size_t>(way)] = static_cast<int16_t>(tree.size()); tree.push_back({0, 0}); }
                        node = static_cast<size_t>(tree[node][static_cast<size_t>(way)]);
                    }
                }
            };
            for (int n = 0; n < 32; ++n) if (mp3::kBooks[n].count) grow(tree[n], mp3::kBooks[n].codes, mp3::kBooks[n].count);
            grow(quad_a, mp3::kQuadA, 16);
        }
    };
    static const Tables& t() { static const Tables tables; return tables; }

    // One code: down the tree a bit at a time. Below zero if the bits run out or lead nowhere.
    static int code(Bits& in, const std::vector<std::array<int16_t, 2>>& tree, size_t end) {
        size_t node = 0;
        for (int steps = 0; steps < 24; ++steps) {
            if (in.at >= end) return -1;
            const int next = tree[node][in.get(1)];
            if (next < 0) return -next - 1;
            if (next == 0) return -1;
            node = static_cast<size_t>(next);
        }
        return -1;
    }

    void scalefactors(Bits& in, Granule& x, int c, bool mpeg1, bool intensity_right) {
        // How many factors each of the four runs holds, for a long, a mixed and a short block:
        // the first row for MPEG-1, the six after it for MPEG-2's ways of packing (13818-3, 2.4.3.2).
        static const uint8_t kRuns[3][28] = {
            {6, 5, 5, 5, 6, 5, 5, 5, 6, 5, 7, 3, 11, 10, 0, 0, 7, 7, 7, 0, 6, 6, 6, 3, 8, 8, 5, 0},
            {8, 9, 6, 12, 6, 9, 9, 9, 6, 9, 12, 6, 15, 18, 0, 0, 6, 15, 12, 0, 6, 12, 9, 6, 6, 18, 9, 0},
            {9, 9, 6, 12, 9, 9, 9, 9, 9, 9, 12, 6, 18, 18, 0, 0, 12, 12, 12, 0, 12, 9, 9, 6, 15, 12, 9, 0}};
        const uint8_t* runs = kRuns[!x.n_short ? 0 : x.n_long ? 1 : 2];
        int size[4] = {0, 0, 0, 0};
        bool second = false;                     // (MPEG-2: a factor of all ones in the right channel means "no intensity here")
        if (mpeg1) {
            static const uint8_t kFirst[16] = {0, 0, 0, 0, 3, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4}, kSecond[16] = {0, 1, 2, 3, 0, 1, 2, 3, 1, 2, 3, 1, 2, 3, 2, 3};
            size[0] = size[1] = kFirst[x.compress]; size[2] = size[3] = kSecond[x.compress];
        } else {
            second = true;
            int v = x.compress, way = 0;
            if (!intensity_right) {
                if (v < 400) { size[0] = (v >> 4) / 5; size[1] = (v >> 4) % 5; size[2] = (v % 16) >> 2; size[3] = v % 4; way = 0; }
                else if (v < 500) { v -= 400; size[0] = (v >> 2) / 5; size[1] = (v >> 2) % 5; size[2] = v % 4; way = 1; }
                else { v -= 500; size[0] = v / 3; size[1] = v % 3; way = 2; }
            } else {
                v >>= 1;
                if (v < 180) { size[0] = v / 36; size[1] = (v % 36) / 6; size[2] = v % 6; way = 3; }
                else if (v < 244) { v -= 180; size[0] = (v % 64) >> 4; size[1] = (v % 16) >> 2; size[2] = v % 4; way = 4; }
                else { v -= 244; size[0] = v / 3; size[1] = v % 3; way = 5; }
            }
            runs += 4 + 4 * way;
        }
        int at = 0;
        std::fill(std::begin(x.factor), std::end(x.factor), 0);
        for (int run = 0; run < 4 && runs[run]; ++run) {
            const bool as_before = x.share & (8 >> run);      // (the same as in the granule before)
            for (int k = 0; k < runs[run] && at < 40; ++k, ++at) {
                if (as_before) { x.factor[at] = last_factor_[c][at]; continue; }
                const int v = size[run] ? static_cast<int>(in.get(size[run])) : 0;
                x.factor[at] = last_factor_[c][at] = v;
                // Where the sound lies, should this band be shared out between the ears.
                where_[c][at] = second && size[run] && v == (1 << size[run]) - 1 ? -1 : v;
            }
        }
        if (!second) for (int i = 0; i < 40; ++i) where_[c][i] = x.factor[i];
    }

    // The whole numbers of a granule's 576 lines, as the stream has them.
    void huffman(Bits& in, const Granule& x, size_t end, float* lines) {
        int* v = whole_;
        std::fill(v, v + 576, 0);
        int line = 0, band = 0, left_in_band = x.bands[0], pairs = x.big;
        while (pairs > 0 && line < 576 && left_in_band) {
            const int region = band <= x.region0 ? 0 : band <= x.region0 + x.region1 + 1 ? 1 : 2;
            const int table = x.table[region], linbits = mp3::kBooks[table].linbits;
            const auto& tree = t().tree[table];
            for (; left_in_band > 0 && pairs > 0 && line < 576; left_in_band -= 2, --pairs, line += 2) {
                if (tree.empty()) continue;                 // (table 0: nothing but zeros, and no bits)
                const int xy = code(in, tree, end);
                if (xy < 0) { pairs = 0; break; }
                for (int k = 0; k < 2; ++k) {
                    int a = k == 0 ? xy >> 4 : xy & 15;
                    if (a == 15 && linbits) a += static_cast<int>(in.get(linbits));
                    if (a && in.get(1)) a = -a;
                    v[line + k] = a;
                }
            }
            if (left_in_band <= 0) { ++band; left_in_band = band < 40 ? x.bands[band] : 0; }
        }
        // The last, small ones (each -1, 0 or 1), four at a time, for as long as there are bits.
        for (; line + 4 <= 576 && in.at < end; line += 4) {
            const size_t before = in.at;
            int q;
            if (x.quad_b) q = static_cast<int>(in.get(4)) ^ 15;
            else { q = code(in, t().quad_a, end); if (q < 0) break; q >>= 4; }
            int four[4];
            for (int k = 0; k < 4; ++k) four[k] = (q & (8 >> k)) ? (in.get(1) ? -1 : 1) : 0;
            if (in.at > end) { in.at = before; break; }      // (it ran past the granule's end: not part of it)
            for (int k = 0; k < 4; ++k) v[line + k] = four[k];
        }
        (void)lines;
    }

    // Whole numbers to sizes: each to the power 4/3, times its band's gain.
    void requantize(const Granule& x, int c, bool mid_side, float* lines) {
        static const uint8_t kPre[22] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 3, 2, 0};
        const int shift = x.scale + 1;
        int line = 0;
        for (int band = 0; band < 40 && x.bands[band] && line < 576; ++band) {
            // In quarter powers of two.
            int q = x.gain - 210 - (mid_side ? 2 : 0) - (x.factor[band] << shift);
            if (band >= x.n_long && x.n_short) q -= 8 * x.sub_gain[(band - x.n_long) % 3];
            else if (x.preflag && !x.n_short && band < 22) q -= kPre[band] << shift;
            const float gain = static_cast<float>(std::pow(2.0, q / 4.0));
            for (int k = 0; k < x.bands[band] && line < 576; ++k, ++line) {
                const int v = whole_[line];
                const float size = t().pow43[static_cast<size_t>(std::min(v < 0 ? -v : v, 8206))] * gain;
                lines[line] = v < 0 ? -size : size;
            }
        }
        for (; line < 576; ++line) lines[line] = 0;
        (void)c;
    }

    // Bands where the right channel holds nothing but where the sound lies between the two
    // (11172-3, 2.4.3.4.9.3; 13818-3, 2.4.3.2): the left's lines are shared out by the place
    // the right channel's scale factor names. Below the last band the right channel uses,
    // the two are as they are, or sum and difference.
    void intensityStereo(const Granule& l, const Granule& r, bool mpeg1, bool mid_side) {
        const int n = l.n_long + l.n_short, blocks = l.n_short ? 3 : 1;
        int top[3] = {-1, -1, -1};
        for (int band = 0, line = 0; band < n && band < 40; line += l.bands[band], ++band)
            for (int k = 0; k < l.bands[band] && line + k < 576; ++k) if (lines_[1][line + k] != 0) { top[band % 3] = band; break; }
        if (l.n_long) top[0] = top[1] = top[2] = std::max({top[0], top[1], top[2]});
        int* where = where_[1];
        for (int i = 0; i < blocks; ++i) {                // (the top band has no factor of its own: as the one below, or "the middle")
            const int at = n - blocks + i, below = at - blocks;
            if (at < 0 || at >= 40) continue;
            where[at] = top[i] >= below || below < 0 ? (mpeg1 ? 3 : 0) : where[below];
        }
        static const float kPan[7][2] = {{0, 1}, {0.21132487f, 0.78867513f}, {0.36602540f, 0.63397460f}, {0.5f, 0.5f}, {0.63397460f, 0.36602540f}, {0.78867513f, 0.21132487f}, {1, 0}};
        const int most = mpeg1 ? 7 : 64, lower = r.compress & 1;
        for (int band = 0, line = 0; band < 40 && l.bands[band] && line < 576; line += l.bands[band], ++band) {
            const int width = std::min<int>(l.bands[band], 576 - line), place = where[band];
            if (band > top[band % 3] && place >= 0 && place < most) {
                float kl, kr;
                const float both = mid_side ? 1.41421356f : 1;
                if (mpeg1) { kl = kPan[place][0]; kr = kPan[place][1]; }
                else {
                    kl = 1;
                    kr = static_cast<float>(std::pow(2.0, -(((place + 1) >> 1) << lower) / 4.0));
                    if (place & 1) { kl = kr; kr = 1; }
                }
                for (int k = 0; k < width; ++k) { lines_[1][line + k] = lines_[0][line + k] * kr * both; lines_[0][line + k] *= kl * both; }
            } else if (mid_side) {
                for (int k = 0; k < width; ++k) { const float a = lines_[0][line + k], b = lines_[1][line + k]; lines_[0][line + k] = a + b; lines_[1][line + k] = a - b; }
            }
        }
    }

    // Short blocks come one window after another within each band: put side by side, three
    // by three, as the transform wants them.
    void reorder(float* lines, const Granule& x) {
        int from = 0;
        for (int band = 0; band < x.n_long; ++band) from += x.bands[band];
        float sorted[576];
        int to = 0, line = from;
        for (int band = x.n_long; band + 2 < 40 && x.bands[band] && line + 3 * x.bands[band] <= 576; band += 3) {
            const int n = x.bands[band];
            for (int k = 0; k < n; ++k) for (int w = 0; w < 3; ++w) sorted[to++] = lines[line + w * n + k];
            line += 3 * n;
        }
        std::memcpy(lines + from, sorted, static_cast<size_t>(to) * sizeof(float));
    }

    // Each band's 18 lines to 36 samples in time, the first 18 added to what the block
    // before left over; then every other sample of every other band turned over.
    void hybrid(float* lines, int block, int long_bands, int c) {
        for (int band = 0; band < 32; ++band) {
            float* x = lines + 18 * band;
            float* over = overlap_[c][band];
            float y[36] = {};
            bool empty = !plain;
            for (int k = 0; k < 18 && empty; ++k) empty = x[k] == 0;
            if (empty) {
            } else if (block == 2 && band >= long_bands) {
                for (int w = 0; w < 3; ++w) for (int i = 0; i < 12; ++i) {
                    float sum = 0;
                    for (int k = 0; k < 6; ++k) sum += x[3 * k + w] * t().cos12[i][k];
                    y[6 + 6 * w + i] += sum * t().window[2][i];
                }
            } else {
                const float* window = t().window[block == 2 ? 0 : block];
                if (plain) {
                    for (int i = 0; i < 36; ++i) {
                        float sum = 0;
                        for (int k = 0; k < 18; ++k) sum += x[k] * t().cos36[i][k];
                        y[i] = sum * window[i];
                    }
                } else if (!empty) {
                    // The first half of the 36 mirrors itself turned over, the second as it is: 18 sums do.
                    for (int i = 0; i < 9; ++i) {
                        float first = 0, second = 0;
                        for (int k = 0; k < 18; ++k) { first += x[k] * t().cos36[i][k]; second += x[k] * t().cos36[18 + i][k]; }
                        y[i] = first * window[i]; y[17 - i] = -first * window[17 - i];
                        y[18 + i] = second * window[18 + i]; y[35 - i] = second * window[35 - i];
                    }
                }
            }
            for (int i = 0; i < 18; ++i) {
                const float v = y[i] + over[i];
                over[i] = y[18 + i];
                x[i] = (band & 1) && (i & 1) ? -v : v;
            }
        }
    }

    // The sums of n numbers each times cos((2i + 1) k pi / 2n), for k = 0 to n - 1, by halves
    // (Lee's way): the sums of the pairs from both ends give the even ones, their
    // differences the odd.
    static void cosines(const float* x, float* out, int n, int level) {
        if (n == 1) { out[0] = x[0]; return; }
        float a[16], b[16], even[16], odd[16];
        const float* scale = t().lee[level];
        for (int i = 0; i < n / 2; ++i) { a[i] = x[i] + x[n - 1 - i]; b[i] = (x[i] - x[n - 1 - i]) * scale[i]; }
        cosines(a, even, n / 2, level - 1);
        cosines(b, odd, n / 2, level - 1);
        for (int i = 0; i < n / 2; ++i) { out[2 * i] = even[i]; out[2 * i + 1] = odd[i] + (i + 1 < n / 2 ? odd[i + 1] : 0); }
    }

    // The 32 bands back to sound, 32 samples for each of the 18 moments (11172-3, figure 3-A.2).
    void synthesis(const float* lines, int c, float* out, int step) {
        float* v = v_[c];
        for (int moment = 0; moment < 18; ++moment) {
            at_[c] = (at_[c] - 64) & 1023;
            const int base = at_[c];                      // (a multiple of 64: 64 in a row never wrap)
            float* now = v + base;
            if (plain) {
                for (int i = 0; i < 64; ++i) {
                    float sum = 0;
                    for (int k = 0; k < 32; ++k) sum += t().matrix[i][k] * lines[18 * k + moment];
                    now[i] = sum;
                }
            } else {
                // The 64 sums are 32 cosine sums and their mirrors: the one at 16 + i.
                float in[32], x[32];
                for (int k = 0; k < 32; ++k) in[k] = lines[18 * k + moment];
                cosines(in, x, 32, 4);
                for (int i = 0; i < 16; ++i) now[i] = x[16 + i];
                now[16] = 0;
                for (int i = 17; i < 48; ++i) now[i] = -x[48 - i];
                now[48] = -x[0];
                for (int i = 49; i < 64; ++i) now[i] = -x[i - 48];
            }
            float sum[32] = {};
            for (int i = 0; i < 8; ++i) {
                const float* a = v + ((base + 128 * i) & 1023);
                const float* b = v + ((base + 128 * i + 96) & 1023);
                const float* da = t().d + 64 * i;
                const float* db = da + 32;
                for (int j = 0; j < 32; ++j) { sum[j] += a[j] * da[j]; sum[j] += b[j] * db[j]; }
            }
            for (int j = 0; j < 32; ++j) out[static_cast<size_t>(32 * moment + j) * static_cast<size_t>(step)] = sum[j];
        }
    }

    void fresh() {
        std::memset(overlap_, 0, sizeof(overlap_));
        std::memset(v_, 0, sizeof(v_));
        std::memset(last_factor_, 0, sizeof(last_factor_));
        std::memset(where_, 0, sizeof(where_));
    }

    int channels_ = 0, rate_ = 0;
    std::vector<uint8_t> kept_;                  // the sound bytes of the frames before
    float lines_[2][576] = {};
    int whole_[576] = {};
    float overlap_[2][32][18] = {};
    float v_[2][1024] = {};
    int at_[2] = {0, 0};
    int last_factor_[2][40] = {}, where_[2][40] = {};
};

}  // namespace fbx::media
