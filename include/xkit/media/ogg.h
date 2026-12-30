// Ogg: pages put back together into packets, for the sound that lives in it (Opus, Vorbis,
// FLAC). Written from RFC 3533 (Ogg), RFC 7845 (Opus in Ogg) and RFC 6716 (how long an Opus
// packet is). One stream per file: the first that begins; others' pages are passed over.
//
// Every packet is timed. Opus and FLAC packets say how long, or which, they are. A Vorbis
// packet says only which "mode" it's in: how long each mode's block is stands at the end of
// the stream's third header, which is read through for it (Vorbis I specification, 4.2.4);
// a packet then adds a quarter of its block and the one before. A stream that doesn't
// begin at its start is timed from nothing all the same: the pages' own counts aren't
// used to shift it. If the third header can't be read, times are kNoTime except where a
// page ends with a packet.
#pragma once

#include "flac.h"

namespace fbx::media {

class OggReader : public Reader {
public:
    static std::unique_ptr<OggReader> open(Source& s) {
        uint8_t h[4];
        if (!s.read(0, h, 4) || std::memcmp(h, "OggS", 4) != 0) return nullptr;
        auto r = std::unique_ptr<OggReader>(new OggReader(s));
        // The stream's first packets say what it is; how many of them are headers depends on that.
        Packet p;
        if (!r->raw(p)) return nullptr;
        const Bytes& b = r->held_;
        Track t;
        t.kind = Track::Audio;
        int headers = 0;
        if (b.size() >= 19 && std::memcmp(b.data(), "OpusHead", 8) == 0) {
            t.codec = "opus"; t.channels = b[9]; t.sample_rate = 48000;
            r->skip_ = le16(b.data() + 10);
            r->opus_ = true;
            headers = 1;
        } else if (b.size() >= 30 && std::memcmp(b.data(), "\x01vorbis", 7) == 0) {
            t.codec = "vorbis"; t.channels = b[11]; t.sample_rate = static_cast<int>(le32(b.data() + 12));
            headers = 2;
        } else if (b.size() >= 51 && std::memcmp(b.data(), "\x7F" "FLAC", 5) == 0 && std::memcmp(b.data() + 9, "fLaC", 4) == 0) {
            t.codec = "flac";
            const uint8_t* d = b.data() + 17;
            t.sample_rate = d[10] << 12 | d[11] << 4 | d[12] >> 4;
            t.channels = ((d[12] >> 1) & 7) + 1;
            t.bits = ((d[12] & 1) << 4 | d[13] >> 4) + 1;
            headers = be16(b.data() + 7);
            if (headers == 0) headers = -1;               // (not said: those that begin like a header block)
        } else return nullptr;
        if (t.sample_rate < 1 || t.sample_rate > 768000 || t.channels < 1) return nullptr;
        t.extra = b;
        t.timescale = static_cast<uint32_t>(t.sample_rate);
        r->tracks_.push_back(std::move(t));
        r->headers_ = headers;
        // The other headers now, so that it's known where the sound begins.
        while (r->headers_ > 0) { if (!r->raw(p)) return nullptr; r->header(); }
        if (r->headers_ == 0 && r->seg_ >= r->segs_.size()) r->first_data_ = r->next_;
        return r;
    }
    const std::vector<Track>& tracks() const override { return tracks_; }
    const Bytes* held() const override { return &held_; }

    bool next(Packet& p) override {
        for (;;) {
            if (!raw(p)) return false;
            if (headers_ > 0) { header(); continue; }
            if (quiet_) {
                // After a seek: the rest of the page landed on is read without being given, for
                // what the next packet leans on (Vorbis: the length of the block before); the
                // page's own count then says exactly when the next packet begins.
                // (Those that end on the page landed on; the first that ends after it begins at that page's count.)
                if (done_on_ == land_) { if (!modes_.empty()) (void)vorbisLength(false); continue; }
                quiet_ = false;
                time_ = land_count_;
            }
            if (headers_ < 0) { if (!held_.empty() && held_[0] != 0xFF) continue; headers_ = 0; }
            break;
        }
        p.key = true;
        if (opus_) {
            const int64_t long_ = opusLength(held_);
            // The first page's count says where its last packet ends: the start is that less
            // what the page holds. Worked out once the page is whole; here packets are timed
            // from nothing on, less what the stream says to throw away at its start.
            p.pts = p.dts = time_ - skip_;
            time_ += long_;
        } else if (FlacReader::Head h; tracks_[0].codec == "flac" && FlacReader::header(held_, h)) {
            if (block_ == 0) block_ = h.block;
            p.pts = p.dts = static_cast<int64_t>(h.variable ? h.number : h.number * block_);
        } else if (!modes_.empty()) {
            const int64_t long_ = vorbisLength(true);
            p.pts = p.dts = time_;
            time_ += long_;
        } else {
            p.pts = p.dts = ends_page_ && granule_ != UINT64_MAX ? static_cast<int64_t>(granule_ & 0x7FFFFFFFFFFFFFFFull) : kNoTime;
        }
        return true;
    }
    // To the page that ends at or before `time` (found by halving the file: a page says
    // when it ends), so the next packets begin there: at most a page before `time`.
    bool seek(double time) override {
        if (!first_data_) return false;
        const int64_t want = static_cast<int64_t>(std::max(0.0, time) * tracks_[0].sample_rate) + (opus_ ? skip_ : 0);
        uint64_t lo = first_data_, hi = s_.size(), off = 0, g = 0;
        bool lo_ends_before = false;                      // whether the page at `lo` is known to end by `want`
        while (hi - lo > 65536) {
            const uint64_t mid = lo + (hi - lo) / 2;
            if (pageFrom(mid, hi, off, g) && static_cast<int64_t>(g) <= want) { lo = off; lo_ends_before = true; } else hi = mid;
        }
        // From there, page by page, to the last that ends by `want`.
        uint64_t land = 0, land_g = 0;
        bool have = false;
        for (uint64_t at = lo; pageFrom(at, s_.size(), off, g); at = off + 27) {
            if (static_cast<int64_t>(g) > want) break;
            land = off; land_g = g; have = true;
        }
        (void)lo_ends_before;
        segs_.clear(); seg_ = 0; continued_ = false; held_.clear();
        if (!have) { next_ = first_data_; time_ = 0; last_block_ = 0; quiet_ = sought_ = false; return true; }      // (before the first page's end: from the start)
        next_ = land_ = land;
        land_count_ = static_cast<int64_t>(land_g & 0x7FFFFFFFFFFFFFFFull);
        quiet_ = sought_ = true;
        last_block_ = 0;
        return true;
    }
    // Vorbis's other two headers (the decoder is set up with all three).
    const std::vector<Bytes>& moreHeaders() const { return more_; }

    // How many samples (at 48 kHz) an Opus packet holds, from its first bytes.
    static int64_t opusLength(std::span<const uint8_t> b) {
        if (b.empty()) return 0;
        const int config = b[0] >> 3, code = b[0] & 3;
        static const int kSilk[4] = {480, 960, 1920, 2880};       // 10, 20, 40 and 60 ms
        const int size = config < 12 ? kSilk[config & 3] : config < 16 ? 480 << (config & 1) : 120 << (config & 3);
        const int frames = code == 0 ? 1 : code < 3 ? 2 : b.size() > 1 ? b[1] & 0x3F : 0;
        return int64_t{size} * frames;
    }

    // Which of a Vorbis stream's modes use the long block, from its third ("setup") header:
    // everything before the modes is read through, as that's the only way to where they
    // are. False (and nothing in `modes`) if the header isn't as the specification has it.
    static bool vorbisModes(std::span<const uint8_t> b, int channels, std::vector<bool>& modes) {
        modes.clear();
        if (b.size() < 8 || std::memcmp(b.data(), "\x05vorbis", 7) != 0 || channels < 1) return false;
        size_t at = 56;                                   // in bits
        bool ok = true;
        const auto get = [&](int n) -> uint32_t {         // (the low bits first, as Vorbis packs them)
            uint32_t v = 0;
            for (int i = 0; i < n; ++i, ++at) {
                if (at / 8 >= b.size()) { ok = false; return 0; }
                v |= static_cast<uint32_t>((b[at / 8] >> (at % 8)) & 1) << i;
            }
            return v;
        };
        const auto ilog = [](uint32_t v) { int n = 0; for (; v; v >>= 1) ++n; return n; };
        const auto skip = [&](uint64_t n) { if (n > b.size() * 8 - std::min(at, b.size() * 8)) ok = false; else at += static_cast<size_t>(n); };
        // The codebooks.
        for (uint32_t books = get(8) + 1, i = 0; i < books && ok; ++i) {
            if (get(24) != 0x564342) return false;
            const uint32_t dimensions = get(16), entries = get(24);
            if (get(1)) {                                 // (lengths in order: runs of entries of a same length)
                skip(5);
                for (uint32_t e = 0; e < entries && ok;) e += get(ilog(entries - e));
            } else if (get(1)) { for (uint32_t e = 0; e < entries && ok; ++e) if (get(1)) skip(5); }
            else skip(uint64_t{entries} * 5);
            const uint32_t lookup = get(4);
            if (lookup > 2) return false;
            if (lookup) {
                skip(64);
                const uint32_t value_bits = get(4) + 1;
                skip(1);
                uint64_t values = uint64_t{entries} * dimensions;
                if (lookup == 1) {                        // (the largest whole number whose `dimensions`-th power isn't over `entries`)
                    values = 0;
                    if (dimensions) for (;;) {
                        long double pw = 1;
                        for (uint32_t d = 0; d < dimensions && pw <= entries; ++d) pw *= static_cast<long double>(values + 1);
                        if (pw > entries) break;
                        ++values;
                    }
                }
                skip(values * value_bits);
            }
        }
        // The "time" placeholders (each must be nothing).
        for (uint32_t n = get(6) + 1, i = 0; i < n && ok; ++i) if (get(16) != 0) return false;
        // The floors.
        for (uint32_t n = get(6) + 1, i = 0; i < n && ok; ++i) {
            const uint32_t type = get(16);
            if (type == 0) { skip(8 + 16 + 16 + 6 + 8); const uint32_t k = get(4) + 1; skip(uint64_t{k} * 8); }
            else if (type == 1) {
                const uint32_t parts = get(5);
                uint32_t classes[32] = {}, dims[16] = {}, most = 0;
                bool any = false;
                for (uint32_t k = 0; k < parts; ++k) { classes[k] = get(4); most = std::max(most, classes[k]); any = true; }
                for (uint32_t c = 0; any && c <= most && ok; ++c) {
                    dims[c] = get(3) + 1;
                    const uint32_t sub = get(2);
                    if (sub) skip(8);
                    skip(uint64_t{8} << sub);
                }
                skip(2);
                const uint32_t range = get(4);
                for (uint32_t k = 0; k < parts; ++k) skip(uint64_t{dims[classes[k]]} * range);
            } else return false;
        }
        // The residues.
        for (uint32_t n = get(6) + 1, i = 0; i < n && ok; ++i) {
            if (get(16) > 2) return false;
            skip(24 + 24 + 24);
            const uint32_t kinds = get(6) + 1;
            skip(8);
            uint32_t stages = 0;
            for (uint32_t k = 0; k < kinds && ok; ++k) {
                uint32_t cascade = get(3);
                if (get(1)) cascade |= get(5) << 3;
                for (; cascade; cascade >>= 1) stages += cascade & 1;
            }
            skip(uint64_t{stages} * 8);
        }
        // The mappings.
        for (uint32_t n = get(6) + 1, i = 0; i < n && ok; ++i) {
            if (get(16) != 0) return false;
            const uint32_t submaps = get(1) ? get(4) + 1 : 1;
            if (get(1)) { const uint32_t steps = get(8) + 1; skip(uint64_t{steps} * 2 * static_cast<unsigned>(ilog(static_cast<uint32_t>(channels) - 1))); }
            if (get(2) != 0) return false;
            if (submaps > 1) skip(uint64_t{4} * static_cast<unsigned>(channels));
            skip(uint64_t{submaps} * 24);
        }
        // And the modes: for each, whether its block is the long one.
        const uint32_t count = get(6) + 1;
        std::vector<bool> out;
        for (uint32_t i = 0; i < count && ok; ++i) {
            out.push_back(get(1));
            if (get(16) != 0 || get(16) != 0) return false;
            skip(8);
        }
        if (!ok || get(1) != 1 || !ok) return false;      // (the header's closing bit)
        modes = std::move(out);
        return true;
    }

private:
    explicit OggReader(Source& s) : s_(s) {}

    void header() {
        --headers_;
        if (tracks_[0].codec == "vorbis" && held_.size() < (4u << 20)) {      // (the decoder wants all three)
            more_.push_back(held_);
            if (!held_.empty() && held_[0] == 5) vorbisModes(held_, tracks_[0].channels, modes_);
        }
    }
    // How long the Vorbis packet in held_ is: a quarter of its block and the one before.
    // `first_starts`: with no block before it, it's the stream's first, and time starts so
    // that the second packet begins at nothing.
    int64_t vorbisLength(bool first_starts) {
        // Which mode: the bits after the first (which says "sound", and is 0).
        int bits = 0;
        for (size_t n = modes_.size() - 1; n; n >>= 1) ++bits;
        const unsigned first = held_.empty() ? 1u : held_[0] | (held_.size() > 1 ? held_[1] << 8 : 0);
        const size_t mode = (first >> 1) & ((1u << bits) - 1);
        if ((first & 1) || mode >= modes_.size() || tracks_[0].extra.size() < 30) return 0;      // (not sound: no time passes)
        const uint8_t sizes = tracks_[0].extra[28];
        const int64_t block = int64_t{1} << (modes_[mode] ? sizes >> 4 : sizes & 0x0F);
        const int64_t long_ = ((last_block_ ? last_block_ : block) + block) / 4;
        if (!last_block_ && first_starts && !sought_) time_ = -long_;
        last_block_ = block;
        return long_;
    }
    // The first page of our stream at or after `from` (before `limit`) that ends a packet:
    // where it is, and its count.
    bool pageFrom(uint64_t from, uint64_t limit, uint64_t& off, uint64_t& granule) {
        uint8_t buf[4096 + 27];
        for (uint64_t at = from; at + 27 <= s_.size() && at < limit;) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(sizeof(buf), s_.size() - at));
            if (!s_.read(at, buf, n)) return false;
            for (size_t i = 0; i + 27 <= n; ++i) {
                if (std::memcmp(buf + i, "OggS", 4) != 0 || buf[i + 4] != 0 || le32(buf + i + 14) != serial_) continue;
                const uint64_t g = uint64_t{le32(buf + i + 6)} | uint64_t{le32(buf + i + 10)} << 32;
                if (g == UINT64_MAX) continue;            // (a page in the middle of one long packet)
                if (at + i >= limit) return false;
                off = at + i; granule = g;
                return true;
            }
            if (n < 27) break;
            at += n - 26;
        }
        return false;
    }

    // The next whole packet of our stream, its bytes in held_.
    bool raw(Packet& p) {
        held_.clear();
        bool started = false;
        for (int pages = 0; pages < 70000; ++pages) {
            if (seg_ >= segs_.size()) {                   // the next page
                if (!page()) return false;
                if (continued_ && !started) {             // (the rest of a packet whose start we never had)
                    while (seg_ < segs_.size() && segs_[seg_] == 255) data_ += segs_[seg_++];
                    if (seg_ < segs_.size()) data_ += segs_[seg_++];
                    continued_ = false;
                    if (seg_ >= segs_.size()) continue;
                }
            }
            if (!started) { p = Packet{}; p.at = data_; started = true; }
            while (seg_ < segs_.size()) {
                const uint8_t n = segs_[seg_++];
                if (held_.size() + n > kMostPacket) return false;
                const size_t was = held_.size();
                held_.resize(was + n);
                if (n && !s_.read(data_, held_.data() + was, n)) return false;
                data_ += n;
                if (n < 255) {
                    done_on_ = page_at_;
                    p.size = static_cast<uint32_t>(held_.size());
                    ends_page_ = seg_ >= segs_.size();
                    return true;
                }
            }
        }
        return false;
    }
    // The next page of our stream: its segment sizes, and where its data begins.
    bool page() {
        for (int tries = 0; tries < 100000; ++tries) {
            uint8_t h[27];
            if (!s_.read(next_, h, 27)) return false;
            if (std::memcmp(h, "OggS", 4) != 0 || h[4] != 0) {      // (lost: the next place that says "OggS")
                uint8_t buf[4096];
                bool found = false;
                for (uint64_t at = next_ + 1; at + 27 <= s_.size() && at < next_ + (1u << 20) && !found;) {
                    const size_t n = static_cast<size_t>(std::min<uint64_t>(sizeof(buf), s_.size() - at));
                    if (!s_.read(at, buf, n)) return false;
                    for (size_t i = 0; i + 4 <= n; ++i) if (std::memcmp(buf + i, "OggS", 4) == 0) { next_ = at + i; found = true; break; }
                    if (!found) at += n - 3;
                }
                if (!found) return false;
                continue;
            }
            const uint32_t serial = le32(h + 14);
            const size_t n = h[26];
            uint8_t table[255];
            if (n && !s_.read(next_ + 27, table, n)) return false;
            uint64_t body = 0;
            for (size_t i = 0; i < n; ++i) body += table[i];
            const uint64_t data = next_ + 27 + n, here = next_;
            if (body > s_.size() - data) return false;
            next_ = data + body;
            if (!have_serial_) { serial_ = serial; have_serial_ = true; }
            if (serial != serial_) continue;
            segs_.assign(table, table + n);
            page_at_ = here;
            seg_ = 0;
            data_ = data;
            continued_ = h[5] & 1;
            granule_ = uint64_t{le32(h + 6)} | uint64_t{le32(h + 10)} << 32;
            return true;
        }
        return false;
    }

    static constexpr size_t kMostPacket = 16u << 20;
    Source& s_;
    std::vector<Track> tracks_;
    std::vector<Bytes> more_;
    Bytes held_;
    std::vector<uint8_t> segs_;
    size_t seg_ = 0;
    uint64_t next_ = 0, data_ = 0, granule_ = 0, first_data_ = 0;
    bool quiet_ = false, sought_ = false;
    uint64_t land_ = 0, page_at_ = 0, done_on_ = 0;
    int64_t land_count_ = 0;
    uint32_t serial_ = 0, block_ = 0;
    int64_t time_ = 0, skip_ = 0, last_block_ = 0;
    std::vector<bool> modes_;
    int headers_ = 0;
    bool have_serial_ = false, continued_ = false, ends_page_ = false, opus_ = false;
};

}  // namespace fbx::media
