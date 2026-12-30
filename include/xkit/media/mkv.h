// WebM and Matroska: the tracks, and the packets cluster by cluster as the file is walked.
// Written from RFC 8794 (EBML) and RFC 9559 (Matroska), and the WebM container guidelines.
//
// Read as it's walked, so nothing in the file can make us keep more than one element's
// head and the track list; each size is held against the file before it's followed.
#pragma once

#include "media.h"

#include <cmath>
#include <deque>

namespace fbx::media {

class MkvReader : public Reader {
public:
    static std::unique_ptr<MkvReader> open(Source& s) {
        auto r = std::unique_ptr<MkvReader>(new MkvReader(s));
        Element e;
        if (!r->element(0, s.size(), e) || e.id != 0x1A45DFA3 || e.unknown) return nullptr;
        uint64_t at = e.end;
        // The segment (the first one; what's before it and isn't one is passed over).
        for (int i = 0;; ++i) {
            if (i > 16 || !r->element(at, s.size(), e)) return nullptr;
            if (e.id == 0x18538067) break;
            if (e.unknown) return nullptr;
            at = e.end;
        }
        r->segment_end_ = e.end;
        // Up to the first cluster: what the file is (its clock, its tracks).
        uint64_t scale = 1'000'000;
        double duration = 0;
        std::vector<Bytes> entries;
        for (at = e.body; at < r->segment_end_;) {
            if (!r->element(at, r->segment_end_, e)) break;
            if (e.id == 0x1F43B675) break;                // the first cluster
            if (e.unknown) return nullptr;
            if (e.id == 0x1549A966 || e.id == 0x1654AE6B) {
                if (e.end - e.body > (16u << 20)) return nullptr;
                const auto body = s.bytes(e.body, static_cast<size_t>(e.end - e.body));
                if (!body) return nullptr;
                for (const In& c : children(*body)) {
                    if (e.id == 0x1549A966 && c.id == 0x2AD7B1) scale = number(c.body);
                    else if (e.id == 0x1549A966 && c.id == 0x4489) duration = real(c.body);
                    else if (e.id == 0x1654AE6B && c.id == 0xAE && entries.size() < 64) entries.emplace_back(c.body.begin(), c.body.end());
                }
            }
            at = e.end;
        }
        r->at_ = r->first_cluster_ = at;
        if (scale == 0 || scale > 1'000'000'000 || entries.empty()) return nullptr;
        for (const Bytes& entry : entries) {
            Track t;
            uint64_t number_of = 0, delay = 0, usual = 0;
            std::string id;
            bool packed = false;
            for (const In& c : children(entry)) {
                switch (c.id) {
                case 0xD7: number_of = number(c.body); break;
                case 0x83: { const uint64_t k = number(c.body); t.kind = k == 1 ? Track::Video : k == 2 ? Track::Audio : k == 17 ? Track::Subtitle : Track::Other; break; }
                case 0x86: id.assign(c.body.begin(), c.body.end()); break;
                case 0x63A2: if (c.body.size() <= (1u << 20)) t.extra.assign(c.body.begin(), c.body.end()); break;
                case 0x56AA: delay = number(c.body); break;
                case 0x23E383: usual = number(c.body); break;
                case 0x6D80: packed = true; break;        // (its packets are packed or encrypted in the file's own way)
                case 0xE0:
                    for (const In& v : children(c.body)) {
                        if (v.id == 0xB0) t.width = static_cast<int>(std::min<uint64_t>(number(v.body), 1 << 20));
                        else if (v.id == 0xBA) t.height = static_cast<int>(std::min<uint64_t>(number(v.body), 1 << 20));
                    }
                    break;
                case 0xE1:
                    t.sample_rate = 8000;
                    for (const In& a : children(c.body)) {
                        if (a.id == 0xB5) { const double hz = real(a.body); t.sample_rate = hz >= 1 && hz <= 768000 ? static_cast<int>(std::lround(hz)) : 0; }
                        else if (a.id == 0x9F) t.channels = static_cast<int>(std::min<uint64_t>(number(a.body), 64));
                        else if (a.id == 0x6264) t.bits = static_cast<int>(std::min<uint64_t>(number(a.body), 64));
                    }
                    if (t.channels == 0) t.channels = 1;
                    break;
                default: break;
                }
            }
            while (!id.empty() && id.back() == 0) id.pop_back();
            static const std::pair<const char*, const char*> kNames[] = {
                {"V_VP8", "vp8"}, {"V_VP9", "vp9"}, {"V_AV1", "av1"}, {"V_MPEG4/ISO/AVC", "h264"}, {"V_MPEGH/ISO/HEVC", "hevc"}, {"V_MPEG4/ISO/ASP", "mpeg4"},
                {"V_MJPEG", "mjpeg"}, {"V_THEORA", "theora"}, {"A_OPUS", "opus"}, {"A_VORBIS", "vorbis"}, {"A_AAC", "aac"}, {"A_FLAC", "flac"},
                {"A_MPEG/L3", "mp3"}, {"A_MPEG/L2", "mp2"}, {"A_AC3", "ac3"}, {"A_EAC3", "eac3"}, {"A_ALAC", "alac"}, {"A_PCM/FLOAT/IEEE", "pcm_f32le"},
                {"S_TEXT/UTF8", "subrip"}, {"S_TEXT/ASS", "ass"}, {"S_TEXT/SSA", "ass"}, {"S_TEXT/WEBVTT", "webvtt"}, {"S_HDMV/PGS", "hdmv_pgs_subtitle"}, {"S_VOBSUB", "dvd_subtitle"}};
            for (const auto& [theirs, ours] : kNames) if (id == theirs) t.codec = ours;
            if (id == "A_PCM/INT/LIT") t.codec = t.bits == 8 ? "pcm_u8" : t.bits == 24 ? "pcm_s24le" : t.bits == 32 ? "pcm_s32le" : "pcm_s16le";
            if (id == "A_PCM/INT/BIG") t.codec = t.bits == 24 ? "pcm_s24be" : t.bits == 32 ? "pcm_s32be" : "pcm_s16be";
            if (id == "A_PCM/FLOAT/IEEE" && t.bits == 64) t.codec = "pcm_f64le";
            t.is_protected = packed;
            // Times are in the file's clock ticks (a millisecond, unless it says otherwise).
            t.timescale = static_cast<uint32_t>(1'000'000'000 / scale);
            if (t.timescale == 0) return nullptr;
            t.duration = duration > 0 && duration < 9e15 ? static_cast<int64_t>(duration) : 0;
            r->numbers_.push_back(number_of);
            r->delays_.push_back(static_cast<int64_t>((std::min<uint64_t>(delay, 10'000'000'000ull) + scale / 2) / scale));
            r->usual_.push_back(static_cast<int64_t>(std::min<uint64_t>(usual, 10'000'000'000ull) / scale));
            r->tracks_.push_back(std::move(t));
        }
        return r;
    }

    const std::vector<Track>& tracks() const override { return tracks_; }

    bool next(Packet& p) override {
        for (int steps = 0; ready_.empty(); ++steps) {
            if (steps > 100'000) return false;            // (a file of nothing but empty elements)
            const uint64_t limit = in_group_ ? group_end_ : in_cluster_ ? cluster_end_ : segment_end_;
            Element e;
            if (at_ >= limit || !element(at_, limit, e)) {
                if (in_group_) { in_group_ = false; at_ = group_end_; flush(); continue; }
                if (in_cluster_ && at_ >= cluster_end_ && cluster_end_ < segment_end_) { in_cluster_ = false; continue; }
                return false;
            }
            if (in_group_) {
                if (e.id == 0xA1) block(e, false);
                else if (e.id == 0xFB) group_key_ = false;
                at_ = e.end;
                continue;
            }
            if (e.id == 0x1F43B675) {                     // a cluster (one of unknown length ends where the next begins)
                in_cluster_ = true;
                cluster_end_ = e.unknown ? segment_end_ : e.end;
                cluster_time_ = 0;
                at_ = e.body;
                continue;
            }
            if (e.unknown) return false;
            if (in_cluster_) {
                if (e.id == 0xE7) { uint8_t b[8]; const size_t n = static_cast<size_t>(e.end - e.body); if (n <= 8 && s_.read(e.body, b, n)) cluster_time_ = static_cast<int64_t>(number({b, n}) & 0x7FFFFFFFFFFFFFFFull); }
                else if (e.id == 0xA3) block(e, true);
                else if (e.id == 0xA0) { in_group_ = true; group_end_ = e.end; group_key_ = true; pending_.clear(); at_ = e.body; continue; }
            }
            at_ = e.end;
        }
        p = ready_.front();
        ready_.pop_front();
        return true;
    }

    // The clusters' heads are walked for the last that begins at or before `time` (their
    // bodies are passed over); from there the packets are read up to `time`, remembering
    // where the last key packet of the video stood. None there: one cluster further back.
    bool seek(double time) override {
        int video = -1;
        for (size_t i = 0; i < tracks_.size(); ++i) if (tracks_[i].kind == Track::Video && video < 0) video = static_cast<int>(i);
        const int64_t want = static_cast<int64_t>(std::max(0.0, time) * tracks_[0].timescale);
        std::vector<uint64_t> clusters;                   // those that begin at or before `want`
        for (uint64_t at = first_cluster_; at < segment_end_ && clusters.size() < 4'000'000;) {
            Element e;
            if (!element(at, segment_end_, e)) break;
            if (e.id == 0x1F43B675) {
                // (Its time is the first thing in it, or the second after a check sum, in every file a muxer writes.)
                int64_t begins = -1;
                Element t;
                uint64_t in = e.body;
                for (int k = 0; k < 4 && begins < 0 && element(in, e.end, t) && !t.unknown; ++k, in = t.end) {
                    if (t.id == 0xA3 || t.id == 0xA0) break;
                    if (t.id != 0xE7 || t.end - t.body > 8) continue;
                    uint8_t b[8];
                    const size_t n = static_cast<size_t>(t.end - t.body);
                    if (s_.read(t.body, b, n)) begins = static_cast<int64_t>(number({b, n}) & 0x7FFFFFFFFFFFFFFFull);
                }
                if (begins < 0) begins = 0;
                if (begins > want && !clusters.empty()) break;
                clusters.push_back(at);
                if (e.unknown) break;                     // (a live stream's: no telling where the next is but by reading)
            } else if (e.unknown) break;
            at = e.end;
        }
        if (clusters.empty()) return false;
        for (size_t back = clusters.size(); back-- > 0;) {
            reset(clusters[back]);
            State best = state();
            bool found = video < 0;                       // (sound alone: from the cluster's start, then up to `want` below)
            Packet p;
            for (;;) {
                const State before = state();
                if (!next(p)) break;
                const int64_t pts = p.pts;
                if (p.track == (video < 0 ? 0 : video) && pts > want) break;
                if (video < 0 ? p.track == 0 : (p.track == video && p.key)) { best = before; found = true; }
            }
            if (found || back == 0) { restore(best); return true; }
        }
        return false;
    }

private:
    struct State { uint64_t at, cluster_end, group_end; int64_t cluster_time; bool in_cluster, in_group, group_key; std::deque<Packet> ready; std::vector<Packet> pending; };
    State state() const { return {at_, cluster_end_, group_end_, cluster_time_, in_cluster_, in_group_, group_key_, ready_, pending_}; }
    void restore(const State& s) { at_ = s.at; cluster_end_ = s.cluster_end; group_end_ = s.group_end; cluster_time_ = s.cluster_time; in_cluster_ = s.in_cluster; in_group_ = s.in_group; group_key_ = s.group_key; ready_ = s.ready; pending_ = s.pending; }
    void reset(uint64_t at) { at_ = at; in_cluster_ = in_group_ = false; group_key_ = true; cluster_time_ = 0; ready_.clear(); pending_.clear(); }
    struct Element { uint32_t id = 0; uint64_t body = 0, end = 0; bool unknown = false; };
    struct In { uint32_t id = 0; std::span<const uint8_t> body; };

    explicit MkvReader(Source& s) : s_(s) {}

    // The element that begins at `at`, which must end by `limit`.
    bool element(uint64_t at, uint64_t limit, Element& e) {
        uint8_t h[12];
        if (at >= limit) return false;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(12, limit - at));
        if (!s_.read(at, h, n)) return false;
        size_t used = 0;
        bool unknown = false;
        uint64_t len = 0;
        if (!head({h, n}, e.id, len, unknown, used)) return false;
        e.body = at + used;
        e.unknown = unknown;
        if (unknown) { e.end = limit; return true; }
        if (len > limit - e.body) return false;
        e.end = e.body + len;
        return true;
    }
    // An element's id (1 to 4 bytes) and length (1 to 8) from the bytes it begins with.
    static bool head(std::span<const uint8_t> h, uint32_t& id, uint64_t& len, bool& unknown, size_t& used) {
        if (h.empty() || h[0] < 0x10) return false;
        const size_t idn = h[0] & 0x80 ? 1 : h[0] & 0x40 ? 2 : h[0] & 0x20 ? 3 : 4;
        if (h.size() < idn + 1) return false;
        id = 0;
        for (size_t i = 0; i < idn; ++i) id = id << 8 | h[i];
        const uint8_t first = h[idn];
        if (first == 0) return false;
        size_t ln = 1;
        while (!(first & (0x80 >> (ln - 1)))) ++ln;
        if (h.size() < idn + ln) return false;
        len = first & (0xFFu >> ln);
        bool ones = len == (0xFFu >> ln);
        for (size_t i = 1; i < ln; ++i) { len = len << 8 | h[idn + i]; ones = ones && h[idn + i] == 0xFF; }
        unknown = ones;
        used = idn + ln;
        return true;
    }
    // The elements that lie one after another in bytes already read.
    static std::vector<In> children(std::span<const uint8_t> in) {
        std::vector<In> out;
        for (size_t at = 0; at < in.size() && out.size() < 4096;) {
            uint32_t id = 0; uint64_t len = 0; bool unknown = false; size_t used = 0;
            if (!head(in.subspan(at), id, len, unknown, used) || unknown || len > in.size() - at - used) break;
            out.push_back({id, in.subspan(at + used, static_cast<size_t>(len))});
            at += used + static_cast<size_t>(len);
        }
        return out;
    }
    static uint64_t number(std::span<const uint8_t> b) {
        uint64_t v = 0;
        for (size_t i = 0; i < b.size() && i < 8; ++i) v = v << 8 | b[i];
        return v;
    }
    static double real(std::span<const uint8_t> b) {
        if (b.size() == 4) { const uint32_t v = be32(b.data()); float f; std::memcpy(&f, &v, 4); return std::isfinite(f) ? f : 0; }
        if (b.size() == 8) { const uint64_t v = be64(b.data()); double d; std::memcpy(&d, &v, 8); return std::isfinite(d) ? d : 0; }
        return 0;
    }

    // A block: which track, when (from its cluster's time), and its one frame or its several.
    void block(const Element& e, bool simple) {
        uint8_t h[1024];
        const uint64_t len = e.end - e.body;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(sizeof(h), len));
        if (n < 4 || !s_.read(e.body, h, n)) return;
        size_t at = 1;
        uint64_t number_of = h[0] & 0x7F;
        if (!(h[0] & 0x80)) { if (!(h[0] & 0x40)) return; number_of = (h[0] & 0x3Fu) << 8 | h[1]; at = 2; }
        if (n < at + 3) return;
        int track = -1;
        for (size_t i = 0; i < numbers_.size(); ++i) if (numbers_[i] == number_of) track = static_cast<int>(i);
        if (track < 0) return;
        const int16_t rel = static_cast<int16_t>(be16(h + at));
        const uint8_t flags = h[at + 2];
        at += 3;
        Packet p;
        p.track = track;
        p.pts = p.dts = cluster_time_ + rel - delays_[static_cast<size_t>(track)];
        p.key = simple ? (flags & 0x80) != 0 : true;
        std::vector<uint64_t> sizes;
        const int lacing = (flags >> 1) & 3;
        if (lacing == 0) sizes.push_back(len - at);
        else {
            if (n < at + 1) return;
            const size_t frames = size_t{h[at++]} + 1;
            uint64_t sum = 0;
            if (lacing == 2) { if ((len - at) % frames) return; sizes.assign(frames, (len - at) / frames); }
            else {
                int64_t last = 0;
                for (size_t f = 0; f + 1 < frames; ++f) {
                    uint64_t size = 0;
                    if (lacing == 1) {                    // (Xiph's: bytes of 255 added up to one that isn't)
                        for (;;) { if (at >= n) return; const uint8_t b = h[at++]; size += b; if (b != 255) break; }
                    } else {                              // (EBML's: the first a size, the rest each a difference)
                        if (at >= n || h[at] == 0) return;
                        size_t ln = 1;
                        while (!(h[at] & (0x80 >> (ln - 1)))) ++ln;
                        if (at + ln > n) return;
                        uint64_t v = h[at] & (0xFFu >> ln);
                        for (size_t i = 1; i < ln; ++i) v = v << 8 | h[at + i];
                        at += ln;
                        if (f == 0) last = static_cast<int64_t>(v);
                        else last += static_cast<int64_t>(v) - ((int64_t{1} << (7 * ln - 1)) - 1);
                        if (last < 0) return;
                        size = static_cast<uint64_t>(last);
                    }
                    if (size > len) return;
                    sizes.push_back(size);
                    sum += size;
                }
                if (sum > len - at) return;
                sizes.push_back(len - at - sum);
            }
        }
        uint64_t data = e.body + at;
        for (const uint64_t size : sizes) {
            if (size > 0xFFFFFFFFu || size > e.end - data) return;
            p.at = data; p.size = static_cast<uint32_t>(size);
            if (simple) ready_.push_back(p); else pending_.push_back(p);
            data += size;
            p.pts = p.dts = p.pts + usual_[static_cast<size_t>(track)];
        }
    }
    // A group's blocks, now that it's known whether the group leans on another frame.
    void flush() {
        for (Packet& p : pending_) { p.key = group_key_; ready_.push_back(p); }
        pending_.clear();
    }

    Source& s_;
    std::vector<Track> tracks_;
    std::vector<uint64_t> numbers_;
    std::vector<int64_t> delays_, usual_;
    std::deque<Packet> ready_;
    std::vector<Packet> pending_;
    uint64_t at_ = 0, segment_end_ = 0, cluster_end_ = 0, group_end_ = 0, first_cluster_ = 0;
    int64_t cluster_time_ = 0;
    bool in_cluster_ = false, in_group_ = false, group_key_ = true;
};

}  // namespace fbx::media
