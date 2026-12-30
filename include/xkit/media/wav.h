// WAV (RIFF/WAVE, and RF64 for more than 4 GB): sound as it is, in pieces of up to 4096
// bytes that end between samples. Written from Microsoft's "Multimedia Programming Interface
// and Data Specifications 1.0" and EBU Tech 3306 (RF64).
#pragma once

#include "media.h"

namespace fbx::media {

class WavReader : public Reader {
public:
    static std::unique_ptr<WavReader> open(Source& s) {
        uint8_t head[12];
        if (!s.read(0, head, 12) || (std::memcmp(head, "RIFF", 4) != 0 && std::memcmp(head, "RF64", 4) != 0) || std::memcmp(head + 8, "WAVE", 4) != 0) return nullptr;
        const bool rf64 = head[1] == 'F' && head[2] == '6';
        auto r = std::unique_ptr<WavReader>(new WavReader());
        Track t;
        t.kind = Track::Audio;
        bool fmt = false, data = false;
        uint64_t data64 = 0;
        for (uint64_t at = 12; at + 8 <= s.size();) {
            uint8_t c[8];
            if (!s.read(at, c, 8)) return nullptr;
            uint64_t len = le32(c + 4);
            const uint64_t body = at + 8;
            if (std::memcmp(c, "ds64", 4) == 0 && rf64 && len >= 24) {
                uint8_t d[24];
                if (!s.read(body, d, 24)) return nullptr;
                data64 = uint64_t{le32(d + 8)} | uint64_t{le32(d + 12)} << 32;
            } else if (std::memcmp(c, "fmt ", 4) == 0) {
                if (len < 16 || len > 4096) return nullptr;
                const auto f = s.bytes(body, static_cast<size_t>(len));
                if (!f) return nullptr;
                uint16_t format = le16(f->data());
                t.channels = le16(f->data() + 2);
                t.sample_rate = static_cast<int>(le32(f->data() + 4));
                r->block_ = le16(f->data() + 12);
                t.bits = le16(f->data() + 14);
                if (format == 0xFFFE && len >= 40) format = le16(f->data() + 24);     // (the real kind is in the longer form)
                if (format == 1) t.codec = t.bits == 8 ? "pcm_u8" : t.bits == 16 ? "pcm_s16le" : t.bits == 24 ? "pcm_s24le" : t.bits == 32 ? "pcm_s32le" : "";
                else if (format == 3) t.codec = t.bits == 32 ? "pcm_f32le" : t.bits == 64 ? "pcm_f64le" : "";
                else if (format == 6) t.codec = "pcm_alaw";
                else if (format == 7) t.codec = "pcm_mulaw";
                if (t.channels < 1 || t.channels > 64 || t.sample_rate < 1 || t.sample_rate > 768000 || r->block_ == 0) return nullptr;
                // (Plain samples: a block is one sample of each channel, whatever the file says.)
                if (!t.codec.empty() && t.codec != "pcm_alaw" && t.codec != "pcm_mulaw" && r->block_ != static_cast<uint32_t>(t.channels * t.bits / 8)) return nullptr;
                fmt = true;
            } else if (std::memcmp(c, "data", 4) == 0) {
                if (!fmt) return nullptr;
                if (len == 0xFFFFFFFFu && data64) len = data64;
                // (A file cut short, or written by something that never went back to say how long: to its end.)
                if (len == 0 || len > s.size() - body) len = s.size() - body;
                r->at_ = body;
                r->end_ = body + len / r->block_ * r->block_;
                data = true;
                break;
            }
            if (len > s.size() - body) break;
            at = body + len + (len & 1);
        }
        if (!fmt || !data) return nullptr;
        t.timescale = static_cast<uint32_t>(t.sample_rate);
        t.duration = static_cast<int64_t>((r->end_ - r->at_) / r->block_);
        r->tracks_.push_back(std::move(t));
        r->piece_ = std::max<uint32_t>(4096 / r->block_, 1) * r->block_;
        r->start_ = r->at_;
        return r;
    }
    const std::vector<Track>& tracks() const override { return tracks_; }
    bool next(Packet& p) override {
        if (at_ >= end_) return false;
        p = Packet{};
        p.at = at_;
        p.size = static_cast<uint32_t>(std::min<uint64_t>(piece_, end_ - at_));
        p.pts = p.dts = static_cast<int64_t>((at_ - start_) / block_);
        p.key = true;
        at_ += p.size;
        return true;
    }
    bool seek(double time) override {
        const uint64_t blocks = (end_ - start_) / block_;
        const double want = std::max(0.0, time) * tracks_[0].sample_rate;
        const uint64_t to = want >= static_cast<double>(blocks) ? blocks : static_cast<uint64_t>(want);
        at_ = start_ + to * block_;
        return true;
    }
private:
    WavReader() = default;
    std::vector<Track> tracks_;
    uint64_t at_ = 0, end_ = 0, start_ = 0;
    uint32_t block_ = 0, piece_ = 0;
};

}  // namespace fbx::media
