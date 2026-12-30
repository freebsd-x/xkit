// FLAC as its own file: the stream's description, then each frame a packet. Written from
// RFC 9639. A frame begins where a header with a right check byte stands, and ends where
// the next such header does and the check over the whole frame (its last two bytes) agrees:
// sound that happens to look like a header doesn't cut a frame in two.
#pragma once

#include "media.h"

namespace fbx::media {

// The frame check's next step (CRC-16, polynomial 0x8005), by a table made once.
inline uint16_t flacCrc16(uint16_t crc, uint8_t b) {
    static const auto table = [] {
        std::array<uint16_t, 256> t{};
        for (unsigned i = 0; i < 256; ++i) {
            uint16_t c = static_cast<uint16_t>(i << 8);
            for (int k = 0; k < 8; ++k) c = static_cast<uint16_t>(c & 0x8000 ? (c << 1) ^ 0x8005 : c << 1);
            t[i] = c;
        }
        return t;
    }();
    return static_cast<uint16_t>(crc << 8) ^ table[(crc >> 8) ^ b];
}

class FlacReader : public Reader {
public:
    static std::unique_ptr<FlacReader> open(Source& s) {
        uint64_t at = 0;
        uint8_t h[10];
        // (A tag before it, as MP3s have, is passed over.)
        if (s.read(0, h, 10) && std::memcmp(h, "ID3", 3) == 0 && !((h[6] | h[7] | h[8] | h[9]) & 0x80))
            at = 10 + (uint64_t{h[6]} << 21 | uint64_t{h[7]} << 14 | uint64_t{h[8]} << 7 | h[9]);
        if (!s.read(at, h, 4) || std::memcmp(h, "fLaC", 4) != 0) return nullptr;
        at += 4;
        auto r = std::unique_ptr<FlacReader>(new FlacReader(s));
        Track t;
        t.kind = Track::Audio;
        t.codec = "flac";
        bool info = false;
        for (int i = 0; i < 1024; ++i) {
            if (!s.read(at, h, 4)) return nullptr;
            const uint32_t len = uint32_t{h[1]} << 16 | uint32_t{h[2]} << 8 | h[3];
            if (len > s.size() - at - 4) return nullptr;
            if ((h[0] & 0x7F) == 0) {
                if (len != 34 || info) return nullptr;
                const auto b = s.bytes(at + 4, 34);
                if (!b) return nullptr;
                const uint8_t* d = b->data();
                t.sample_rate = d[10] << 12 | d[11] << 4 | d[12] >> 4;
                t.channels = ((d[12] >> 1) & 7) + 1;
                t.bits = ((d[12] & 1) << 4 | d[13] >> 4) + 1;
                t.duration = static_cast<int64_t>(uint64_t{d[13] & 0x0Fu} << 32 | be32(d + 14));
                r->most_ = uint32_t{d[7]} << 16 | uint32_t{d[8]} << 8 | d[9];
                if (be16(d) == be16(d + 2)) r->block_ = be16(d);          // (every frame as long: a frame's number times this is its time)
                t.extra = *b;
                if (t.sample_rate == 0) return nullptr;
                info = true;
            }
            at += 4 + len;
            if (h[0] & 0x80) break;
        }
        if (!info) return nullptr;
        t.timescale = static_cast<uint32_t>(t.sample_rate);
        r->tracks_.push_back(std::move(t));
        r->at_ = r->first_ = at;
        return r;
    }
    const std::vector<Track>& tracks() const override { return tracks_; }

    bool next(Packet& p) override {
        const uint64_t end = s_.size();
        // The frame's start: the next right header from here (at once, in a whole file).
        Head first;
        uint64_t start = at_;
        uint8_t h[16];
        for (int skipped = 0;; ++start, ++skipped) {
            if (start + 6 > end || skipped > (1 << 20)) return false;
            const size_t n = static_cast<size_t>(std::min<uint64_t>(16, end - start));
            if (!s_.read(start, h, n)) return false;
            if (header({h, n}, first)) break;
        }
        // Its end: the next right header before which the frame's check agrees, or the file's end.
        uint64_t stop = end;
        uint16_t crc = 0;
        uint64_t crc_to = start;
        uint8_t prev[2] = {0, 0};                          // the two bytes before `at`, not yet in the check
        Bytes buf(65536);
        const uint64_t far = std::min<uint64_t>(end, start + std::max<uint64_t>(most_ ? most_ + 16 : 0, kMostFrame));
        for (uint64_t at = start; at < far;) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(buf.size(), far - at));
            if (!s_.read(at, buf.data(), n)) return false;
            for (size_t i = 0; i < n; ++i) {
                const uint64_t here = at + i;
                if (here >= start + 8 && buf[i] == 0xFF && (i + 1 < n ? (buf[i + 1] & 0xFE) == 0xF8 : true)) {
                    uint8_t c[16];
                    const size_t cn = static_cast<size_t>(std::min<uint64_t>(16, end - here));
                    Head hd;
                    if (s_.read(here, c, cn) && header({c, cn}, hd) && crc == static_cast<uint16_t>(prev[0] << 8 | prev[1])) { stop = here; goto found; }
                }
                // (The check runs two bytes behind: the last two of a frame are the check itself.)
                if (here >= start + 2) crc = step(crc, prev[0]);
                prev[0] = prev[1]; prev[1] = buf[i];
                crc_to = here;
            }
            at += n;
        }
        if (far < end) return false;                      // (no end within what a frame can be: not a FLAC frame)
    found:
        (void)crc_to;
        p = Packet{};
        p.at = start;
        p.size = static_cast<uint32_t>(stop - start);
        if (block_ == 0) block_ = first.block;
        p.pts = p.dts = first.variable ? static_cast<int64_t>(first.number) : static_cast<int64_t>(first.number * block_);
        p.key = true;
        at_ = stop;
        return true;
    }

    // The frame that holds `time`: the file is halved until the place is within 64 KB (a
    // frame found anywhere says when it is), then walked.
    bool seek(double time) override {
        const int64_t want = static_cast<int64_t>(std::max(0.0, time) * tracks_[0].sample_rate);
        uint64_t lo = first_, hi = s_.size();
        Packet p;
        while (hi - lo > 65536) {
            const uint64_t mid = lo + (hi - lo) / 2;
            at_ = mid;
            if (next(p) && p.pts <= want && p.at > lo) lo = p.at; else hi = mid;
        }
        at_ = lo;
        uint64_t last = lo;                               // the frame before the one just read
        for (bool any = false;; any = true) {
            if (!next(p) || p.pts > want) { at_ = any ? last : lo; return true; }      // (past the end: the last frame)
            last = p.at;
        }
    }

    struct Head { uint32_t block = 0; uint64_t number = 0; bool variable = false; };
    static bool header(std::span<const uint8_t> b, Head& out);

private:
    static constexpr uint64_t kMostFrame = 4u << 20;

    explicit FlacReader(Source& s) : s_(s) {}
    static uint16_t step(uint16_t crc, uint8_t b) { return flacCrc16(crc, b); }
    Source& s_;
    std::vector<Track> tracks_;
    uint64_t at_ = 0, first_ = 0;
    uint32_t most_ = 0, block_ = 0;
};

// A frame's header, if these bytes are one: the fields allowed, and its check byte right.
inline bool FlacReader::header(std::span<const uint8_t> b, Head& out) {
    if (b.size() < 6 || b[0] != 0xFF || (b[1] & 0xFE) != 0xF8) return false;
    const int size_code = b[2] >> 4, rate_code = b[2] & 0x0F, channels = b[3] >> 4, bits = (b[3] >> 1) & 7;
    if (size_code == 0 || rate_code == 15 || channels > 10 || bits == 3 || (b[3] & 1)) return false;
    out.variable = b[1] & 1;
    // The frame's (or its first sample's) number, written as UTF-8 writes a letter.
    size_t at = 4;
    const uint8_t lead = b[at++];
    int more = lead < 0x80 ? 0 : (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 : (lead & 0xF8) == 0xF0 ? 3 : (lead & 0xFC) == 0xF8 ? 4 : (lead & 0xFE) == 0xFC ? 5 : lead == 0xFE ? 6 : -1;
    if (more < 0) return false;
    out.number = more == 0 ? lead : lead & (0x3Fu >> more);
    for (int i = 0; i < more; ++i) {
        if (at >= b.size() || (b[at] & 0xC0) != 0x80) return false;
        out.number = out.number << 6 | (b[at++] & 0x3F);
    }
    if (size_code == 6) { if (at >= b.size()) return false; out.block = uint32_t{b[at++]} + 1; }
    else if (size_code == 7) { if (at + 2 > b.size()) return false; out.block = uint32_t{be16(b.data() + at)} + 1; at += 2; }
    else out.block = size_code == 1 ? 192 : size_code <= 5 ? 576u << (size_code - 2) : 256u << (size_code - 8);
    if (rate_code == 12) at += 1; else if (rate_code >= 13) at += 2;
    if (at >= b.size()) return false;
    uint8_t crc = 0;
    for (size_t i = 0; i < at; ++i) {
        crc ^= b[i];
        for (int k = 0; k < 8; ++k) crc = static_cast<uint8_t>(crc & 0x80 ? (crc << 1) ^ 0x07 : crc << 1);
    }
    return crc == b[at];
}

}  // namespace fbx::media
