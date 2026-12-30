// Our own FLAC decoder: a frame in, its samples out, exactly as they were before encoding.
// Written from RFC 9639. MIT, as FreeBSD-X is.
//
// A frame comes from anywhere. Every count read from it is held against what the frame's
// header allows and against the bytes there are; a sample that doesn't fit the stream's
// bit depth ends the frame (so no sum here can overflow); and a frame whose check at its
// end doesn't agree gives nothing.
#pragma once

#include "flac.h"

namespace fbx::media {

class FlacDecoder {
public:
    // Set up from the stream's description (the 34 bytes the readers give as `extra`; for
    // FLAC in Ogg, those are 17 bytes in; in MP4's "dfLa", 8 bytes in).
    bool setUp(std::span<const uint8_t> info) {
        if (info.size() >= 51 && info[0] == 0x7F) info = info.subspan(17);
        else if (info.size() >= 42 && info.size() != 34) info = info.subspan(8);       // (dfLa: version and flags, then a block header)
        if (info.size() < 34) return false;
        const uint8_t* d = info.data();
        rate_ = d[10] << 12 | d[11] << 4 | d[12] >> 4;
        channels_ = ((d[12] >> 1) & 7) + 1;
        bits_ = ((d[12] & 1) << 4 | d[13] >> 4) + 1;
        most_block_ = be16(d + 2);
        return rate_ > 0 && bits_ >= 4;
    }
    int channels() const { return channels_; }
    int bits() const { return bits_; }
    int rate() const { return rate_; }
    // How often each way of coding was met (for the tests to see that all were).
    struct Met { long constant = 0, verbatim = 0, fixed = 0, lpc = 0, wasted = 0, escaped = 0, side[4] = {}; } met;

    // One frame: its samples, channel after channel within each moment (interleaved), each
    // as the stream has it (not scaled). False, and nothing, for a frame that isn't right.
    bool decode(std::span<const uint8_t> frame, std::vector<int32_t>& out) {
        out.clear();
        FlacReader::Head head;
        if (frame.size() < 8 || !FlacReader::header(frame, head)) return false;
        // The check over the whole frame first: nothing of a damaged one is read further.
        uint16_t crc = 0;
        for (size_t i = 0; i + 2 < frame.size(); ++i) crc = flacCrc16(crc, frame[i]);
        if (crc != be16(frame.data() + frame.size() - 2)) return false;
        const int assignment = frame[3] >> 4, size_code = (frame[3] >> 1) & 7;
        static const int kBits[8] = {0, 8, 12, 0, 16, 20, 24, 32};
        const int bits = size_code == 0 ? bits_ : kBits[size_code];
        const int channels = assignment < 8 ? assignment + 1 : 2;
        const uint32_t block = head.block;
        if (bits == 0 || channels != channels_ || bits != bits_ || block == 0 || block > 65535 || (most_block_ && block > most_block_)) return false;
        // Where the subframes begin: after the header, whose length depends on what it holds.
        size_t at = 4;
        { const uint8_t lead = frame[4]; at += lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : (lead & 0xFC) == 0xF8 ? 5 : (lead & 0xFE) == 0xFC ? 6 : 7; }
        const int block_code = frame[2] >> 4, rate_code = frame[2] & 0x0F;
        at += block_code == 6 ? 1 : block_code == 7 ? 2 : 0;
        at += rate_code == 12 ? 1 : rate_code >= 13 ? 2 : 0;
        at += 1;                                           // the header's own check byte
        Bits in{frame.first(frame.size() - 2), at * 8};
        ++met.side[assignment < 8 ? 0 : assignment - 7];
        work_.resize(static_cast<size_t>(channels) * block);
        for (int c = 0; c < channels; ++c) {
            // (The "side" channel, a difference of two, needs one bit more.)
            const int wide = bits + ((assignment == 8 && c == 1) || (assignment == 9 && c == 0) || (assignment == 10 && c == 1) ? 1 : 0);
            if (!subframe(in, wide, block, work_.data() + static_cast<size_t>(c) * block)) return false;
        }
        if (!in.ok) return false;
        // What's left is padding to a whole byte, and then the check.
        if ((in.at + 7) / 8 != frame.size() - 2) return false;
        out.resize(static_cast<size_t>(channels) * block);
        int64_t* a = work_.data();
        int64_t* b = work_.data() + block;
        const int64_t low = -(int64_t{1} << (bits - 1)), high = (int64_t{1} << (bits - 1)) - 1;
        for (uint32_t i = 0; i < block; ++i) {
            if (assignment == 8) b[i] = a[i] - b[i];                       // left, side
            else if (assignment == 9) a[i] = a[i] + b[i];                  // side, right
            else if (assignment == 10) {                                   // mid, side
                const int64_t mid = (a[i] << 1) | (b[i] & 1), side = b[i];
                a[i] = (mid + side) >> 1;
                b[i] = (mid - side) >> 1;
            }
            for (int c = 0; c < channels; ++c) {
                const int64_t v = work_[static_cast<size_t>(c) * block + i];
                if (v < low || v > high) { out.clear(); return false; }
                out[static_cast<size_t>(i) * static_cast<size_t>(channels) + static_cast<size_t>(c)] = static_cast<int32_t>(v);
            }
        }
        return true;
    }

private:
    // Bits from the frame, the high ones of each byte first. Past the end: `ok` goes false
    // and zeros come, so a caller needn't look after every read, only before it trusts.
    struct Bits {
        std::span<const uint8_t> b;
        size_t at = 0;
        bool ok = true;
        uint64_t get(int n) {
            uint64_t v = 0;
            for (; n > 0;) {
                if (at / 8 >= b.size()) { ok = false; return 0; }
                const int have = 8 - static_cast<int>(at % 8), take = std::min(have, n);
                v = v << take | ((b[at / 8] >> (have - take)) & ((1u << take) - 1));
                at += static_cast<size_t>(take);
                n -= take;
            }
            return v;
        }
        int64_t getSigned(int n) {
            if (n <= 0) return 0;
            const uint64_t v = get(n);
            return n < 64 && (v >> (n - 1)) ? static_cast<int64_t>(v) - (int64_t{1} << n) : static_cast<int64_t>(v);
        }
        // How many 0 bits before the next 1 (which is taken too).
        bool unary(uint32_t& zeros) {
            zeros = 0;
            for (;;) {
                if (at / 8 >= b.size()) { ok = false; return false; }
                const int have = 8 - static_cast<int>(at % 8);
                const uint8_t rest = static_cast<uint8_t>(b[at / 8] & ((1u << have) - 1));
                if (rest == 0) { zeros += static_cast<uint32_t>(have); at += static_cast<size_t>(have); if (zeros > (1u << 26)) { ok = false; return false; } continue; }
                int lead = 0;
                while (!(rest & (1u << (have - 1 - lead)))) ++lead;
                zeros += static_cast<uint32_t>(lead);
                at += static_cast<size_t>(lead) + 1;
                return true;
            }
        }
    };

    bool subframe(Bits& in, int bits, uint32_t block, int64_t* s) {
        if (in.get(1) != 0) return false;
        const int type = static_cast<int>(in.get(6));
        int wasted = 0;
        if (in.get(1)) { ++met.wasted; uint32_t z = 0; if (!in.unary(z) || z + 1 >= static_cast<uint32_t>(bits)) return false; wasted = static_cast<int>(z) + 1; bits -= wasted; }
        const int64_t limit = int64_t{1} << bits;          // a sample is within ±this, or the frame isn't right
        if (type == 0) {
            ++met.constant;
            const int64_t v = in.getSigned(bits);
            std::fill(s, s + block, v);
        } else if (type == 1) {
            ++met.verbatim;
            for (uint32_t i = 0; i < block; ++i) s[i] = in.getSigned(bits);
        } else if (type >= 8 && type <= 12) {
            const uint32_t order = static_cast<uint32_t>(type - 8);
            ++met.fixed;
            if (order > block) return false;
            for (uint32_t i = 0; i < order; ++i) s[i] = in.getSigned(bits);
            if (!residual(in, order, block, s)) return false;
            for (uint32_t i = order; i < block; ++i) {
                int64_t p = 0;
                switch (order) {
                case 1: p = s[i - 1]; break;
                case 2: p = 2 * s[i - 1] - s[i - 2]; break;
                case 3: p = 3 * s[i - 1] - 3 * s[i - 2] + s[i - 3]; break;
                case 4: p = 4 * s[i - 1] - 6 * s[i - 2] + 4 * s[i - 3] - s[i - 4]; break;
                default: break;
                }
                s[i] += p;
                if (s[i] < -limit || s[i] >= limit) return false;
            }
        } else if (type >= 32) {
            const uint32_t order = static_cast<uint32_t>(type - 31);
            ++met.lpc;
            if (order > block) return false;
            for (uint32_t i = 0; i < order; ++i) s[i] = in.getSigned(bits);
            const int precision = static_cast<int>(in.get(4)) + 1;
            if (precision == 16) return false;
            const int shift = static_cast<int>(in.getSigned(5));
            if (shift < 0) return false;
            int64_t coef[32];
            for (uint32_t j = 0; j < order; ++j) coef[j] = in.getSigned(precision);
            if (!residual(in, order, block, s)) return false;
            for (uint32_t i = order; i < block; ++i) {
                int64_t sum = 0;                           // (32 terms of under 2^15 by under 2^33: well within 64 bits)
                for (uint32_t j = 0; j < order; ++j) sum += coef[j] * s[i - 1 - j];
                s[i] += sum >> shift;
                if (s[i] < -limit || s[i] >= limit) return false;
            }
        } else return false;                               // (kinds the format keeps for later)
        if (!in.ok) return false;
        if (wasted) for (uint32_t i = 0; i < block; ++i) s[i] = s[i] * (int64_t{1} << wasted);
        return true;
    }

    // What the prediction missed by, for samples `order` to the block's end, into `s`.
    bool residual(Bits& in, uint32_t order, uint32_t block, int64_t* s) {
        const int method = static_cast<int>(in.get(2));
        if (method > 1) return false;
        const int param_bits = method == 0 ? 4 : 5;
        const uint32_t escape = method == 0 ? 15 : 31;
        const int part_order = static_cast<int>(in.get(4));
        const uint32_t parts = 1u << part_order;
        if ((block >> part_order) << part_order != block || (block >> part_order) < order) return false;
        uint32_t i = order;
        for (uint32_t p = 0; p < parts; ++p) {
            const uint32_t n = (block >> part_order) - (p == 0 ? order : 0);
            const uint32_t k = static_cast<uint32_t>(in.get(param_bits));
            if (k == escape) {
                ++met.escaped;
                const int raw = static_cast<int>(in.get(5));
                for (uint32_t e = 0; e < n; ++e) s[i++] = in.getSigned(raw);
            } else {
                for (uint32_t e = 0; e < n; ++e) {
                    uint32_t q = 0;
                    if (!in.unary(q)) return false;
                    const uint64_t v = (uint64_t{q} << k) | in.get(static_cast<int>(k));
                    s[i++] = static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1);
                }
            }
            if (!in.ok) return false;
        }
        return true;
    }

    int rate_ = 0, channels_ = 0, bits_ = 0;
    uint32_t most_block_ = 0;
    std::vector<int64_t> work_;
};

}  // namespace fbx::media
