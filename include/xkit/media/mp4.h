// MP4 and QuickTime (MOV, M4A, M4V): the tracks and their packets, from the tables in the
// file's "moov". Written from ISO/IEC 14496-12 (the base format), 14496-14 and -1 (esds),
// and Apple's QuickTime File Format specification. Files in pieces ("fragmented", as the
// Browser's streams are) are read too: each piece's packets join its track's.
//
// Every table's count is held against the table's own size, every packet's place against
// the file's, and the index as a whole against a limit, before anything is kept.
#pragma once

#include "media.h"

namespace fbx::media {

class Mp4Reader : public Reader {
public:
    static std::unique_ptr<Mp4Reader> open(Source& s) {
        // The top boxes: "moov" is the index, wherever it is.
        std::optional<Bytes> moov;
        std::vector<std::pair<uint64_t, uint64_t>> pieces;     // each "moof": where it starts, how long
        bool known = false;
        for (uint64_t at = 0; at + 8 <= s.size();) {
            uint8_t h[16];
            if (!s.read(at, h, 8)) return nullptr;
            uint64_t len = be32(h), head = 8;
            if (len == 1) { if (!s.read(at + 8, h + 8, 8)) return nullptr; len = be64(h + 8); head = 16; }
            else if (len == 0) len = s.size() - at;
            if (len < head || len > s.size() - at) { if (!known) return nullptr; break; }
            const uint32_t type = be32(h + 4);
            if (type == fourcc("ftyp") || type == fourcc("styp") || type == fourcc("moov") || type == fourcc("mdat") || type == fourcc("free") || type == fourcc("wide") || type == fourcc("skip")) known = true;
            else if (!known) return nullptr;              // (not this kind of file)
            if (type == fourcc("moov")) {
                if (len - head > kMostHeader) return nullptr;
                // (A second index, as a stream that changes its picture size has: the first stands.)
                if (!moov) { moov = s.bytes(at + head, static_cast<size_t>(len - head)); if (!moov) return nullptr; }
            } else if (type == fourcc("moof")) {
                if (pieces.size() >= 1'000'000) return nullptr;
                pieces.push_back({at, len});
            }
            at += len;
        }
        if (!moov) return nullptr;
        auto r = std::unique_ptr<Mp4Reader>(new Mp4Reader());
        size_t total = 0;
        uint32_t movie_scale = 0;
        if (const auto mvhd = find(*moov, "mvhd")) {
            if (!mvhd->empty() && (*mvhd)[0] == 1 && mvhd->size() >= 24) movie_scale = be32(mvhd->data() + 20);
            else if (mvhd->size() >= 16) movie_scale = be32(mvhd->data() + 12);
        }
        for (const Box& b : boxes(*moov)) {
            if (b.type != fourcc("trak")) continue;
            Trak t;
            if (!trak(b.body, s.size(), movie_scale, t, total)) continue;      // (a track we can't read is left out, the others stay)
            r->tracks_.push_back(std::move(t.track));
            r->traks_.push_back(std::move(t));
            if (r->traks_.size() >= 64) break;
        }
        if (r->tracks_.empty()) return nullptr;
        if (!pieces.empty()) {
            if (const auto mvex = find(*moov, "mvex"))
                for (const Box& b : boxes(*mvex)) {
                    if (b.type != fourcc("trex") || b.body.size() < 24) continue;
                    for (Trak& t : r->traks_) if (t.id == be32(b.body.data() + 4)) { t.usual_duration = be32(b.body.data() + 12); t.usual_size = be32(b.body.data() + 16); t.usual_flags = be32(b.body.data() + 20); }
                }
            size_t held = 0;
            for (const auto& [at, len] : pieces) {
                if (len > kMostHeader || (held += static_cast<size_t>(len)) > 4 * kMostHeader) return nullptr;
                const auto moof = s.bytes(at + 8, static_cast<size_t>(len - 8));
                if (!moof || !r->piece(*moof, at, s.size(), total)) return nullptr;
                if (r->cut_short_) break;
            }
        }
        r->at_.assign(r->traks_.size(), 0);
        return r;
    }

    const std::vector<Track>& tracks() const override { return tracks_; }

    // In the order they lie in the file, so that reading goes forward; but a track that has
    // fallen more than a second behind the others comes first.
    bool next(Packet& p) override {
        int best = -1;
        double best_time = 0;
        for (size_t i = 0; i < traks_.size(); ++i) {
            if (at_[i] >= traks_[i].samples.size()) continue;
            const Sample& c = traks_[i].samples[at_[i]];
            const double time = static_cast<double>(c.dts) / tracks_[i].timescale;
            if (best < 0) { best = static_cast<int>(i); best_time = time; continue; }
            const Sample& b = traks_[static_cast<size_t>(best)].samples[at_[static_cast<size_t>(best)]];
            const double apart = time - best_time;
            if ((apart <= 1.0 && apart >= -1.0) ? c.at < b.at : apart < 0) { best = static_cast<int>(i); best_time = time; }
        }
        if (best < 0) return false;
        const auto i = static_cast<size_t>(best);
        const Sample& c = traks_[i].samples[at_[i]++];
        p.track = best;
        p.at = c.at; p.size = c.size; p.key = c.key;
        p.dts = c.dts + traks_[i].shift;
        p.pts = c.dts + c.later + traks_[i].shift;
        return true;
    }

    bool seek(double time) override {
        time = std::max(0.0, time);
        // The video's key packet to start from: the last shown at or before `time`.
        double from = time;
        for (size_t i = 0; i < traks_.size(); ++i) {
            if (tracks_[i].kind != Track::Video || traks_[i].samples.empty()) continue;
            const auto& ss = traks_[i].samples;
            const int64_t want = static_cast<int64_t>(time * tracks_[i].timescale) - traks_[i].shift;
            // (Decode times rise; show times needn't. The last packet decoded by `want`, then back to a key shown by it.)
            size_t k = static_cast<size_t>(std::upper_bound(ss.begin(), ss.end(), want, [](int64_t t, const Sample& s) { return t < s.dts; }) - ss.begin());
            while (k > 0 && !(ss[k - 1].key && ss[k - 1].dts + ss[k - 1].later <= want)) --k;
            k = k > 0 ? k - 1 : 0;
            at_[i] = k;
            from = std::min(from, static_cast<double>(ss[k].dts + ss[k].later + traks_[i].shift) / tracks_[i].timescale);
            break;                                        // (the first video track leads)
        }
        // The others: the last packet that begins at or before where the video starts.
        bool led = false;
        for (size_t i = 0; i < traks_.size(); ++i) {
            if (tracks_[i].kind == Track::Video && !led) { led = !traks_[i].samples.empty(); if (led) continue; }
            const auto& ss = traks_[i].samples;
            const int64_t want = static_cast<int64_t>(from * tracks_[i].timescale) - traks_[i].shift;
            size_t k = static_cast<size_t>(std::upper_bound(ss.begin(), ss.end(), want, [](int64_t t, const Sample& s) { return t < s.dts; }) - ss.begin());
            at_[i] = k > 0 ? k - 1 : 0;
        }
        return true;
    }

private:
    struct Box { uint32_t type = 0; std::span<const uint8_t> body; };
    struct Sample { uint64_t at = 0; int64_t dts = 0; uint32_t size = 0; int32_t later = 0; bool key = false; };
    struct Trak {
        Track track; std::vector<Sample> samples; int64_t shift = 0;
        uint32_t id = 0, usual_duration = 0, usual_size = 0, usual_flags = 0;
        int64_t next_dts = 0;                             // where the next piece goes on, if it doesn't say
    };

    // One "moof": for each track in it, the packets it adds.
    bool piece(std::span<const uint8_t> moof, uint64_t moof_at, uint64_t file_size, size_t& total) {
        uint64_t after_last = moof_at;                    // where the track before this one's data ended
        bool first = true;
        for (const Box& traf : boxes(moof)) {
            if (traf.type != fourcc("traf")) continue;
            const auto tfhd = find(traf.body, "tfhd");
            if (!tfhd || tfhd->size() < 8) return false;
            const uint32_t flags = be32(tfhd->data()) & 0xFFFFFF, id = be32(tfhd->data() + 4);
            Trak* t = nullptr;
            for (Trak& k : traks_) if (k.id == id) t = &k;
            if (!t) continue;                             // (for a track we don't have)
            size_t at = 8;
            const auto take = [&](size_t n, uint64_t& v) {
                if (tfhd->size() - at < n) return false;
                v = n == 8 ? be64(tfhd->data() + at) : be32(tfhd->data() + at);
                at += n;
                return true;
            };
            uint64_t base = (flags & 0x020000) || first ? moof_at : after_last, v = 0;
            uint32_t duration = t->usual_duration, size = t->usual_size, usual = t->usual_flags;
            if ((flags & 0x1) && !take(8, base)) return false;
            if ((flags & 0x2) && !take(4, v)) return false;
            if (flags & 0x8) { if (!take(4, v)) return false; duration = static_cast<uint32_t>(v); }
            if (flags & 0x10) { if (!take(4, v)) return false; size = static_cast<uint32_t>(v); }
            if (flags & 0x20) { if (!take(4, v)) return false; usual = static_cast<uint32_t>(v); }
            first = false;
            int64_t dts = t->next_dts;
            if (const auto tfdt = find(traf.body, "tfdt")) {
                if (tfdt->size() >= 12 && (*tfdt)[0] == 1) dts = static_cast<int64_t>(be64(tfdt->data() + 4) & 0x7FFFFFFFFFFFFFFFull);
                else if (tfdt->size() >= 8) dts = be32(tfdt->data() + 4);
            }
            uint64_t data = base;
            for (const Box& trun : boxes(traf.body)) {
                if (trun.type != fourcc("trun")) continue;
                const auto& b = trun.body;
                if (b.size() < 8) return false;
                const uint32_t f = be32(b.data()) & 0xFFFFFF, n = be32(b.data() + 4);
                const bool later_signed = b[0] != 0;
                size_t p = 8;
                if (f & 0x1) { if (b.size() - p < 4) return false; data = base + static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(be32(b.data() + p)))); p += 4; }
                uint32_t first_flags = usual;
                const bool has_first = f & 0x4;
                if (has_first) { if (b.size() - p < 4) return false; first_flags = be32(b.data() + p); p += 4; }
                const size_t each = ((f & 0x100) ? 4u : 0u) + ((f & 0x200) ? 4u : 0u) + ((f & 0x400) ? 4u : 0u) + ((f & 0x800) ? 4u : 0u);
                if (each ? n > (b.size() - p) / each : n > kMostSamples) return false;
                if (n > kMostSamples || total + n > kMostSamples) return false;
                total += n;
                for (uint32_t i = 0; i < n; ++i) {
                    uint32_t d = duration, sz = size, fl = i == 0 && has_first ? first_flags : usual;
                    int32_t later = 0;
                    if (f & 0x100) { d = be32(b.data() + p); p += 4; }
                    if (f & 0x200) { sz = be32(b.data() + p); p += 4; }
                    if (f & 0x400) { fl = be32(b.data() + p); p += 4; }
                    if (f & 0x800) { const uint32_t c = be32(b.data() + p); p += 4; later = later_signed || c <= 0x7FFFFFFF ? static_cast<int32_t>(c) : 0; }
                    // (A file cut short, as a recording a crash ended: what's whole is read, and no more.)
                    if (data > file_size || sz > file_size - data) { cut_short_ = true; break; }
                    Sample sm;
                    sm.at = data; sm.size = sz; sm.dts = dts; sm.later = later;
                    sm.key = !(fl & 0x10000);
                    t->samples.push_back(sm);
                    data += sz;
                    dts += d;
                }
            }
            t->next_dts = dts;
            after_last = data;
        }
        return true;
    }

    static constexpr uint32_t fourcc(const char* s) {
        return uint32_t{static_cast<uint8_t>(s[0])} << 24 | uint32_t{static_cast<uint8_t>(s[1])} << 16 | uint32_t{static_cast<uint8_t>(s[2])} << 8 | static_cast<uint8_t>(s[3]);
    }

    // The boxes that lie one after another in `in`. One that says it's longer than what's
    // there ends the list.
    static std::vector<Box> boxes(std::span<const uint8_t> in) {
        std::vector<Box> out;
        for (size_t at = 0; in.size() - at >= 8 && out.size() < 4096;) {
            uint64_t len = be32(in.data() + at);
            size_t head = 8;
            if (len == 1) { if (in.size() - at < 16) break; len = be64(in.data() + at + 8); head = 16; }
            else if (len == 0) len = in.size() - at;
            if (len < head || len > in.size() - at) break;
            out.push_back({be32(in.data() + at + 4), in.subspan(at + head, static_cast<size_t>(len) - head)});
            at += static_cast<size_t>(len);
        }
        return out;
    }
    static std::optional<std::span<const uint8_t>> find(std::span<const uint8_t> in, const char* type) {
        for (const Box& b : boxes(in)) if (b.type == fourcc(type)) return b.body;
        return std::nullopt;
    }
    // A table that begins with a version, flags and a count, each entry `each` bytes: the
    // entries, if there's room for as many as it says.
    static std::optional<std::pair<uint32_t, const uint8_t*>> table(std::optional<std::span<const uint8_t>> box, size_t each, size_t before = 8) {
        if (!box || box->size() < before) return std::nullopt;
        const uint32_t n = be32(box->data() + before - 4);
        if (each && n > (box->size() - before) / each) return std::nullopt;
        return std::pair{n, box->data() + before};
    }

    // What an "esds" says: the kind of stream, and the decoder's own configuration.
    static void esds(std::span<const uint8_t> b, Track& t) {
        if (b.size() < 4) return;
        size_t at = 4;
        const auto piece = [&](uint8_t& tag, size_t& len) {
            if (at >= b.size()) return false;
            tag = b[at++];
            len = 0;
            for (int i = 0; i < 4; ++i) {
                if (at >= b.size()) return false;
                const uint8_t c = b[at++];
                len = len << 7 | (c & 0x7F);
                if (!(c & 0x80)) break;
            }
            return len <= b.size() - at;
        };
        uint8_t tag = 0; size_t len = 0;
        if (!piece(tag, len) || tag != 3 || len < 3) return;
        const uint8_t flags = b[at + 2];
        at += 3;
        if (flags & 0x80) at += 2;
        if (flags & 0x40) { if (at >= b.size()) return; at += 1u + b[at]; }
        if (flags & 0x20) at += 2;
        if (!piece(tag, len) || tag != 4 || len < 13) return;
        const uint8_t kind = b[at];
        at += 13;
        switch (kind) {
        case 0x40: case 0x66: case 0x67: case 0x68: t.codec = "aac"; break;
        case 0x69: case 0x6B: t.codec = "mp3"; break;
        case 0x20: t.codec = "mpeg4"; break;
        case 0x21: t.codec = "h264"; break;
        case 0x6C: t.codec = "mjpeg"; break;
        case 0xA5: t.codec = "ac3"; break;
        case 0xAD: t.codec = "opus"; break;
        default: break;
        }
        if (piece(tag, len) && tag == 5 && len <= 4096) t.extra.assign(b.begin() + static_cast<long>(at), b.begin() + static_cast<long>(at + len));
    }

    // The first entry of "stsd": what the track is coded as, and how it's set up.
    static bool description(std::span<const uint8_t> stsd, bool video, bool audio, Track& t) {
        if (stsd.size() < 16 || be32(stsd.data() + 4) < 1) return false;
        const auto entries = boxes(stsd.subspan(8));
        if (entries.empty()) return false;
        uint32_t type = entries[0].type;
        const auto e = entries[0].body;
        // A protected track says what it is underneath ("sinf" > "frma"); it's told as that, and marked.
        const auto underneath = [&](std::span<const uint8_t> more) {
            if (type != fourcc("encv") && type != fourcc("enca")) return;
            t.is_protected = true;
            if (const auto sinf = find(more, "sinf")) if (const auto frma = find(*sinf, "frma")) if (frma->size() >= 4) type = be32(frma->data());
        };
        std::span<const uint8_t> more;
        const auto is = [&](const char* a) { return type == fourcc(a); };
        if (video) {
            if (e.size() < 78) return false;
            t.width = be16(e.data() + 24); t.height = be16(e.data() + 26);
            more = e.subspan(78);
            underneath(more);
            if (is("avc1") || is("avc3")) t.codec = "h264";
            else if (is("hvc1") || is("hev1")) t.codec = "hevc";
            else if (is("av01")) t.codec = "av1";
            else if (is("vp09")) t.codec = "vp9";
            else if (is("vp08")) t.codec = "vp8";
            else if (is("mp4v")) t.codec = "mpeg4";
            else if (is("jpeg") || is("mjpa") || is("mjpb")) t.codec = "mjpeg";
        } else if (audio) {
            if (e.size() < 28) return false;
            const uint16_t version = be16(e.data() + 8);
            t.channels = be16(e.data() + 16); t.bits = be16(e.data() + 18);
            t.sample_rate = static_cast<int>(be32(e.data() + 24) >> 16);
            size_t head = 28;
            if (version == 1) head = 44;
            else if (version == 2) {
                if (e.size() < 64) return false;
                head = 64;
                uint64_t rate = be64(e.data() + 32);
                double d = 0;
                std::memcpy(&d, &rate, 8);
                if (d >= 1 && d <= 768000) t.sample_rate = static_cast<int>(d);
                t.channels = static_cast<int>(be32(e.data() + 40));
                t.bits = static_cast<int>(be32(e.data() + 48));
            }
            if (e.size() < head) return false;
            more = e.subspan(head);
            underneath(more);
            if (is("mp4a")) t.codec = "aac";
            else if (is(".mp3")) t.codec = "mp3";
            else if (is("Opus")) t.codec = "opus";
            else if (is("fLaC")) t.codec = "flac";
            else if (is("alac")) t.codec = "alac";
            else if (is("ac-3")) t.codec = "ac3";
            else if (is("sowt")) t.codec = t.bits == 8 ? "pcm_s8" : "pcm_s16le";
            else if (is("twos")) t.codec = t.bits == 8 ? "pcm_s8" : "pcm_s16be";
            else if (is("in24")) t.codec = "pcm_s24be";
            else if (is("in32")) t.codec = "pcm_s32be";
            else if (is("fl32")) t.codec = "pcm_f32be";
            else if (is("lpcm")) t.codec = "pcm";
            else if (is("ipcm")) t.codec = "pcm_s16le";         // (pcmC, below, says which it is)
            if (t.channels < 0 || t.channels > 64) return false;
        } else {
            if (is("tx3g") || is("text")) t.codec = "mov_text";
            else if (is("wvtt")) t.codec = "webvtt";
            else if (is("stpp")) t.codec = "ttml";
            return true;
        }
        // How the decoder is set up: the one box that says so for its kind. (QuickTime puts
        // sound's inside a "wave".)
        auto inner = boxes(more);
        if (audio) for (const Box& b : inner) if (b.type == fourcc("wave")) { inner = boxes(b.body); break; }
        for (const Box& b : inner) {
            if (b.body.size() > (1u << 20)) continue;
            if (b.type == fourcc("esds")) esds(b.body, t);
            else if (b.type == fourcc("pcmC") && audio && b.body.size() >= 6 && is("ipcm")) {
                const int bits = b.body[5];
                if (bits == 16 || bits == 24 || bits == 32) { t.bits = bits; t.codec = "pcm_s" + std::to_string(bits) + ((b.body[4] & 1) ? "le" : "be"); }
            }
            else if (b.type == fourcc("avcC") || b.type == fourcc("hvcC") || b.type == fourcc("av1C") || b.type == fourcc("vpcC") ||
                     b.type == fourcc("dOps") || b.type == fourcc("dfLa") || (b.type == fourcc("alac") && audio))
                t.extra.assign(b.body.begin(), b.body.end());
        }
        return true;
    }

    static bool trak(std::span<const uint8_t> in, uint64_t file_size, uint32_t movie_scale, Trak& out, size_t& total) {
        const auto mdia = find(in, "mdia");
        const auto mdhd = mdia ? find(*mdia, "mdhd") : std::nullopt;
        const auto hdlr = mdia ? find(*mdia, "hdlr") : std::nullopt;
        const auto minf = mdia ? find(*mdia, "minf") : std::nullopt;
        const auto stbl = minf ? find(*minf, "stbl") : std::nullopt;
        if (!mdhd || !hdlr || !stbl || mdhd->size() < 24 || hdlr->size() < 12) return false;
        Track& t = out.track;
        if (const auto tkhd = find(in, "tkhd")) {
            if (!tkhd->empty() && (*tkhd)[0] == 1 && tkhd->size() >= 24) out.id = be32(tkhd->data() + 20);
            else if (tkhd->size() >= 16) out.id = be32(tkhd->data() + 12);
        }
        if ((*mdhd)[0] == 1) {
            if (mdhd->size() < 36) return false;
            t.timescale = be32(mdhd->data() + 20);
            t.duration = static_cast<int64_t>(be64(mdhd->data() + 24) & 0x7FFFFFFFFFFFFFFFull);
        } else { t.timescale = be32(mdhd->data() + 12); t.duration = be32(mdhd->data() + 16); }
        if (t.timescale == 0) return false;
        const uint32_t handler = be32(hdlr->data() + 8);
        t.kind = handler == fourcc("vide") ? Track::Video : handler == fourcc("soun") ? Track::Audio : handler == fourcc("text") || handler == fourcc("sbtl") || handler == fourcc("subt") ? Track::Subtitle : Track::Other;
        const auto stsd = find(*stbl, "stsd");
        if (!stsd || !description(*stsd, t.kind == Track::Video, t.kind == Track::Audio, t)) return false;

        // How many packets, and how big each.
        uint32_t count = 0, same_size = 0;
        bool plain = false;
        const uint8_t* sizes = nullptr;
        int size_bits = 32;
        if (const auto stsz = find(*stbl, "stsz")) {
            if (stsz->size() < 12) return false;
            same_size = be32(stsz->data() + 4); count = be32(stsz->data() + 8);
            if (!same_size) { if (count > (stsz->size() - 12) / 4) return false; sizes = stsz->data() + 12; }
        } else if (const auto stz2 = find(*stbl, "stz2")) {
            if (stz2->size() < 12) return false;
            size_bits = (*stz2)[7]; count = be32(stz2->data() + 8);
            if ((size_bits != 4 && size_bits != 8 && size_bits != 16) || uint64_t{count} * static_cast<unsigned>(size_bits) > (stz2->size() - 12) * 8ull) return false;
            sizes = stz2->data() + 12;
        } else return false;
        if (count > kMostSamples || total + count > kMostSamples) return false;
        total += count;

        // Where the chunks are, and how many packets each holds.
        auto chunks = table(find(*stbl, "stco"), 4);
        bool wide = false;
        if (!chunks) { chunks = table(find(*stbl, "co64"), 8); wide = true; }
        const auto in_chunk = table(find(*stbl, "stsc"), 12);
        const auto times = table(find(*stbl, "stts"), 8);
        if (!chunks || !in_chunk || !times) return count == 0;
        const auto later = table(find(*stbl, "ctts"), 8);
        const bool later_signed = later && (*find(*stbl, "ctts"))[0] == 1;
        const auto keys = table(find(*stbl, "stss"), 4);

        out.samples.resize(count);
        const auto size_of = [&](uint32_t i) -> uint32_t {
            if (same_size) return same_size == 1 && t.codec.starts_with("pcm") && t.bits >= 8 ? static_cast<uint32_t>(t.channels * (t.bits / 8)) : same_size;
            if (size_bits == 32) return be32(sizes + i * 4ull);
            if (size_bits == 16) return be16(sizes + i * 2ull);
            if (size_bits == 8) return sizes[i];
            return (i & 1) ? sizes[i / 2] & 0x0F : sizes[i / 2] >> 4;
        };
        uint32_t i = 0;
        for (uint32_t run = 0; run < in_chunk->first && i < count; ++run) {
            const uint8_t* e = in_chunk->second + run * 12ull;
            const uint32_t first = be32(e), per = be32(e + 4);
            const uint32_t until = run + 1 < in_chunk->first ? be32(e + 12) : chunks->first + 1;
            if (first < 1 || until < first || until > chunks->first + 1 || per == 0) return false;
            for (uint32_t c = first; c < until && i < count; ++c) {
                uint64_t at = wide ? be64(chunks->second + (c - 1) * 8ull) : be32(chunks->second + (c - 1) * 4ull);
                for (uint32_t k = 0; k < per && i < count; ++k, ++i) {
                    const uint32_t n = size_of(i);
                    if (at > file_size || n > file_size - at) return false;
                    out.samples[i].at = at; out.samples[i].size = n;
                    at += n;
                }
            }
        }
        if (i != count) return false;                     // (fewer places than packets)
        plain = t.kind == Track::Audio && t.codec.starts_with("pcm") && same_size && times->first == 1 && be32(times->second + 4) == 1;
        // When each is decoded: runs of packets a same time apart.
        i = 0;
        int64_t dts = 0;
        for (uint32_t run = 0; run < times->first && i < count; ++run) {
            const uint32_t n = be32(times->second + run * 8ull), step = be32(times->second + run * 8ull + 4);
            for (uint32_t k = 0; k < n && i < count; ++k, ++i) { out.samples[i].dts = dts; dts += step; }
        }
        for (; i < count; ++i) out.samples[i].dts = dts;
        // When each is shown, where that's later (or, in the newer form, earlier).
        if (later) {
            i = 0;
            for (uint32_t run = 0; run < later->first && i < count; ++run) {
                const uint32_t n = be32(later->second + run * 8ull), by = be32(later->second + run * 8ull + 4);
                for (uint32_t k = 0; k < n && i < count; ++k, ++i) out.samples[i].later = later_signed || by <= 0x7FFFFFFF ? static_cast<int32_t>(by) : 0;
            }
        }
        // Plain sound is listed sample by sample: joined here into packets of up to 1024 that
        // lie one after another, or there would be millions.
        if (plain) {
            std::vector<Sample> joined;
            for (uint32_t k = 0; k < count;) {
                Sample j = out.samples[k];
                uint32_t n = 1;
                while (k + n < count && n < 1024 && out.samples[k + n].at == j.at + j.size) { j.size += out.samples[k + n].size; ++n; }
                j.key = true;
                joined.push_back(j);
                k += n;
            }
            out.samples = std::move(joined);
            count = static_cast<uint32_t>(out.samples.size());
        }
        // Which can be decoded by themselves: those listed, or, with no list, all.
        if (keys) {
            for (uint32_t k = 0; k < keys->first; ++k) {
                const uint32_t n = be32(keys->second + k * 4ull);
                if (n >= 1 && n <= count) out.samples[n - 1].key = true;
            }
        } else if (!plain) for (Sample& sm : out.samples) sm.key = true;

        // The track's own start ("edit list"): where its first packet to be played lies in
        // it, and how long nothing plays before. One edit, perhaps after an empty one; more
        // than that is played as if there were none.
        if (const auto edts = find(in, "edts")) if (const auto elst = find(*edts, "elst")) {
            const bool v1 = !elst->empty() && (*elst)[0] == 1;
            const auto list = table(elst, v1 ? 20 : 12);
            if (list && list->first >= 1 && list->first <= 2) {
                int64_t empty = 0, start = 0;
                bool ok = true;
                for (uint32_t k = 0; k < list->first; ++k) {
                    const uint8_t* e = list->second + k * (v1 ? 20ull : 12ull);
                    const int64_t length = v1 ? static_cast<int64_t>(be64(e)) : be32(e);
                    const int64_t media = v1 ? static_cast<int64_t>(be64(e + 8)) : static_cast<int32_t>(be32(e + 4));
                    if (media == -1 && k == 0 && list->first == 2) empty = length;
                    else if (media >= 0 && k == list->first - 1) start = media;
                    else ok = false;
                }
                // (An empty edit's length is in the movie's scale, the rest in the track's.)
                if (ok) out.shift = -start + (movie_scale ? static_cast<int64_t>(static_cast<__int128>(empty) * t.timescale / movie_scale) : 0);
            }
        }
        return true;
    }

    Mp4Reader() = default;
    std::vector<Track> tracks_;
    std::vector<Trak> traks_;
    bool cut_short_ = false;                 // the file ends before its last piece does
    std::vector<size_t> at_;
};

}  // namespace fbx::media
