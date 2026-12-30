// MP3 (MPEG-1, 2 and 2.5 sound, layers I to III) as a file of frames: each frame a packet.
// Written from ISO/IEC 11172-3 and 13818-3 (the frame header), the ID3v2 specification (the
// tag before the sound) and the Xing/LAME header's description (the frame that only counts).
#pragma once

#include "media.h"

namespace fbx::media {

struct Mp3Frame { uint32_t size = 0, samples = 0; int rate = 0, channels = 0, version = 0, layer = 0; };

// A frame's four first bytes, if they can be one.
inline std::optional<Mp3Frame> mp3Frame(const uint8_t* h) {
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return std::nullopt;
    const int version = (h[1] >> 3) & 3, layer = 4 - ((h[1] >> 1) & 3), bitrate = h[2] >> 4, rate = (h[2] >> 2) & 3, pad = (h[2] >> 1) & 1;
    if (version == 1 || layer == 4 || bitrate == 0 || bitrate == 15 || rate == 3) return std::nullopt;
    static const int kRates[3] = {44100, 48000, 32000};
    static const int kKbps[2][3][16] = {
        {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448}, {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384}, {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}},
        {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256}, {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}, {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}}};
    Mp3Frame f;
    f.version = version == 3 ? 1 : version == 2 ? 2 : 25;
    f.layer = layer;
    f.rate = kRates[rate] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
    f.channels = (h[3] >> 6) == 3 ? 1 : 2;
    const int bps = kKbps[version == 3 ? 0 : 1][layer - 1][bitrate] * 1000;
    if (layer == 1) { f.size = static_cast<uint32_t>((12 * bps / f.rate + pad) * 4); f.samples = 384; }
    else if (layer == 2 || version == 3) { f.size = static_cast<uint32_t>(144 * bps / f.rate + pad); f.samples = 1152; }
    else { f.size = static_cast<uint32_t>(72 * bps / f.rate + pad); f.samples = 576; }
    if (f.size < 4) return std::nullopt;
    return f;
}

class Mp3Reader : public Reader {
public:
    static std::unique_ptr<Mp3Reader> open(Source& s) {
        auto r = std::unique_ptr<Mp3Reader>(new Mp3Reader(s));
        uint64_t at = 0;
        // Tags before the sound (there can be more than one), and the old one after it.
        for (int i = 0; i < 8; ++i) {
            uint8_t t[10];
            if (!s.read(at, t, 10) || std::memcmp(t, "ID3", 3) != 0 || (t[6] | t[7] | t[8] | t[9]) & 0x80) break;
            const uint64_t len = uint64_t{t[6]} << 21 | uint64_t{t[7]} << 14 | uint64_t{t[8]} << 7 | t[9];
            at += 10 + len + ((t[5] & 0x10) ? 10 : 0);
        }
        r->end_ = s.size();
        uint8_t tag[3];
        if (r->end_ >= 128 && s.read(r->end_ - 128, tag, 3) && std::memcmp(tag, "TAG", 3) == 0) r->end_ -= 128;
        if (at >= r->end_) return nullptr;
        // The first frame: one that is followed by another like it.
        const auto first = r->sync(at, 64 * 1024);
        if (!first) return nullptr;
        at = first->first;
        const Mp3Frame f = first->second;
        Track t;
        t.kind = Track::Audio;
        t.codec = f.layer == 3 ? "mp3" : f.layer == 2 ? "mp2" : "mp1";
        t.sample_rate = f.rate; t.channels = f.channels;
        t.timescale = static_cast<uint32_t>(f.rate);
        r->like_ = f;
        // A first frame that holds no sound, only the count of the others (Xing, Info, VBRI): not a packet.
        if (const auto whole = s.bytes(at, f.size)) {
            const size_t side = f.version == 1 ? (f.channels == 1 ? 17 : 32) : (f.channels == 1 ? 9 : 17);
            const uint8_t* d = whole->data();
            uint32_t frames = 0;
            bool counts = false;
            if (f.layer == 3 && 4 + side + 12 <= whole->size() && (std::memcmp(d + 4 + side, "Xing", 4) == 0 || std::memcmp(d + 4 + side, "Info", 4) == 0)) {
                counts = true;
                if (be32(d + 4 + side + 4) & 1) frames = be32(d + 4 + side + 8);
            } else if (f.layer == 3 && 36 + 18 <= whole->size() && std::memcmp(d + 36, "VBRI", 4) == 0) {
                counts = true;
                frames = be32(d + 36 + 14);
            }
            if (counts) { at += f.size; t.duration = static_cast<int64_t>(uint64_t{frames} * f.samples); }
        }
        r->at_ = r->first_ = at;
        r->tracks_.push_back(std::move(t));
        return r;
    }
    const std::vector<Track>& tracks() const override { return tracks_; }
    bool next(Packet& p) override {
        const auto f = sync(at_, 64 * 1024);
        if (!f) return false;
        p = Packet{};
        p.at = f->first;
        p.size = static_cast<uint32_t>(std::min<uint64_t>(f->second.size, end_ - f->first));
        p.pts = p.dts = samples_;
        p.key = true;
        samples_ += f->second.samples;
        at_ = f->first + p.size;
        return true;
    }
    // The frame that holds `time`: found by walking the frames' heads from the start (four
    // bytes each; an hour of sound is a fraction of a second). A decoder should be given a
    // frame or two before what it plays: MP3 frames lean on the bytes of those before.
    bool seek(double time) override {
        const int64_t want = static_cast<int64_t>(std::max(0.0, time) * tracks_[0].sample_rate);
        at_ = first_;
        samples_ = 0;
        for (;;) {
            const auto f = sync(at_, 64 * 1024);
            if (!f || samples_ + f->second.samples > want) return true;
            const uint64_t after = f->first + std::min<uint64_t>(f->second.size, end_ - f->first);
            if (after + 4 > end_) return true;            // (the last frame: it's what there is)
            samples_ += f->second.samples;
            at_ = after;
        }
    }

private:
    explicit Mp3Reader(Source& s) : s_(s) {}
    // The next frame at or after `from`, looked for over at most `far` bytes. One counts if
    // it is like the first, and another like it follows (or the file ends with it).
    std::optional<std::pair<uint64_t, Mp3Frame>> sync(uint64_t from, uint64_t far) {
        uint8_t buf[4096];
        for (uint64_t at = from; at + 4 <= end_ && at <= from + far;) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(sizeof(buf), end_ - at));
            if (!s_.read(at, buf, n)) return std::nullopt;
            for (size_t i = 0; i + 4 <= n; ++i) {
                const auto f = mp3Frame(buf + i);
                if (!f || (like_.rate && (f->rate != like_.rate || f->layer != like_.layer || f->version != like_.version))) continue;
                const uint64_t here = at + i, after = here + f->size;
                if (after + 4 > end_) return std::pair{here, *f};        // (the last one)
                uint8_t nh[4];
                if (!s_.read(after, nh, 4)) return std::nullopt;
                const auto g = mp3Frame(nh);
                if (g && g->rate == f->rate && g->layer == f->layer && g->version == f->version) return std::pair{here, *f};
            }
            if (n < 4) break;
            at += n - 3;
        }
        return std::nullopt;
    }
    Source& s_;
    std::vector<Track> tracks_;
    uint64_t at_ = 0, end_ = 0, first_ = 0;
    int64_t samples_ = 0;
    Mp3Frame like_{};
};

}  // namespace fbx::media
