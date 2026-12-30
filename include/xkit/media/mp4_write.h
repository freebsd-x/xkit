// Our own MP4 writer, for recordings: packets in (video and sound, already encoded), an
// MP4 file out. MIT.
//
// A recording must survive being cut short (a crash, the power going), so the file is
// written in pieces that each stand alone (a "fragmented" MP4: every second or so a small
// index and the packets it tells of). finish() then makes it an ordinary MP4, which more
// programs can play and seek in quickly: the whole index is added at the end, and sixteen
// bytes near the start are overwritten so that all the pieces become plain payload. A file
// that never saw finish() still plays up to its last whole piece.
//
// What goes in a track: H.264 ("h264"), AV1 ("av1"), VP9 ("vp9"); AAC ("aac"), Opus
// ("opus"), FLAC ("flac"), MP3 ("mp3"), plain 16-bit samples ("pcm_s16le"). A Track's
// `extra` is what our MP4 reader gives for the same kind (the body of avcC, av1C, vpcC,
// dOps, dfLa; AAC's configuration); the helpers below make these from what encoders give.
#pragma once

#include "media.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <span>
#include <string>
#include <vector>

namespace fbx::media {

// Where the file goes.
class Sink {
public:
    virtual ~Sink() = default;
    virtual bool append(std::span<const uint8_t> bytes) = 0;
    virtual bool overwrite(uint64_t at, std::span<const uint8_t> bytes) = 0;
    virtual bool sync() { return true; }          // (what's written is safe on the disk)
};

class FileSink : public Sink {
public:
    explicit FileSink(const char* path) : fd_(::open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644)) {}
    ~FileSink() override { if (fd_ >= 0) ::close(fd_); }
    bool ok() const { return fd_ >= 0; }
    bool append(std::span<const uint8_t> b) override { if (!put(at_, b)) return false; at_ += b.size(); return true; }
    bool overwrite(uint64_t at, std::span<const uint8_t> b) override { return at <= at_ && b.size() <= at_ - at && put(at, b); }
    bool sync() override { return fd_ >= 0 && ::fsync(fd_) == 0; }
private:
    bool put(uint64_t at, std::span<const uint8_t> b) {
        if (fd_ < 0) return false;
        for (size_t done = 0; done < b.size();) {
            const ssize_t n = ::pwrite(fd_, b.data() + done, b.size() - done, static_cast<off_t>(at + done));
            if (n <= 0) return false;
            done += static_cast<size_t>(n);
        }
        return true;
    }
    int fd_;
    uint64_t at_ = 0;
};

class MemorySink : public Sink {
public:
    Bytes bytes;
    bool append(std::span<const uint8_t> b) override { bytes.insert(bytes.end(), b.begin(), b.end()); return true; }
    bool overwrite(uint64_t at, std::span<const uint8_t> b) override {
        if (at > bytes.size() || b.size() > bytes.size() - at) return false;
        std::copy(b.begin(), b.end(), bytes.begin() + static_cast<ptrdiff_t>(at));
        return true;
    }
};

namespace mp4w {

// Bytes being put together, the high byte of a number first; boxes within boxes.
struct Out {
    Bytes b;
    void u8(uint32_t v) { b.push_back(static_cast<uint8_t>(v)); }
    void u16(uint32_t v) { u8(v >> 8); u8(v); }
    void u24(uint32_t v) { u8(v >> 16); u16(v); }
    void u32(uint32_t v) { u16(v >> 16); u16(v); }
    void u64(uint64_t v) { u32(static_cast<uint32_t>(v >> 32)); u32(static_cast<uint32_t>(v)); }
    void zeros(size_t n) { b.insert(b.end(), n, 0); }
    void bytes(std::span<const uint8_t> s) { b.insert(b.end(), s.begin(), s.end()); }
    void name(const char* four) { b.insert(b.end(), four, four + 4); }
    size_t open(const char* four) { const size_t at = b.size(); u32(0); name(four); return at; }
    size_t open(const char* four, uint32_t version, uint32_t flags) { const size_t at = open(four); u8(version); u24(flags); return at; }
    void close(size_t at) { const uint32_t n = static_cast<uint32_t>(b.size() - at); b[at] = static_cast<uint8_t>(n >> 24); b[at + 1] = static_cast<uint8_t>(n >> 16); b[at + 2] = static_cast<uint8_t>(n >> 8); b[at + 3] = static_cast<uint8_t>(n); }
    void set32(size_t at, uint32_t v) { b[at] = static_cast<uint8_t>(v >> 24); b[at + 1] = static_cast<uint8_t>(v >> 16); b[at + 2] = static_cast<uint8_t>(v >> 8); b[at + 3] = static_cast<uint8_t>(v); }
};

// The pieces (NAL units) of H.264 as encoders give it: each after 00 00 01.
inline std::vector<std::span<const uint8_t>> units(std::span<const uint8_t> in) {
    std::vector<std::span<const uint8_t>> out;
    size_t i = 0, start = SIZE_MAX;
    const auto end_of = [&](size_t at) { if (start != SIZE_MAX) { size_t e = at; while (e > start && in[e - 1] == 0) --e; if (e > start) out.push_back(in.subspan(start, e - start)); } };
    while (i + 3 <= in.size()) {
        if (in[i] == 0 && in[i + 1] == 0 && in[i + 2] == 1) { end_of(i); start = i + 3; i += 3; }
        else ++i;
    }
    end_of(in.size());
    return out;
}

}  // namespace mp4w

// H.264 as an encoder gives it (pieces after 00 00 01) to how MP4 holds it (each piece after
// its length in four bytes). `key` is set when a whole picture that needs no other is among them.
inline void h264ToLengths(std::span<const uint8_t> in, Bytes& out, bool* key = nullptr) {
    out.clear();
    if (key) *key = false;
    for (const auto u : mp4w::units(in)) {
        const uint32_t n = static_cast<uint32_t>(u.size());
        out.insert(out.end(), {static_cast<uint8_t>(n >> 24), static_cast<uint8_t>(n >> 16), static_cast<uint8_t>(n >> 8), static_cast<uint8_t>(n)});
        out.insert(out.end(), u.begin(), u.end());
        if (key && (u[0] & 31) == 5) *key = true;
    }
}

// The avcC a track of H.264 needs, from the encoder's parameter sets (pieces after 00 00 01,
// as OpenH264's EncodeParameterSets gives them, or the first packet). Empty if there are none.
inline Bytes h264Setup(std::span<const uint8_t> in) {
    std::vector<std::span<const uint8_t>> sps, pps;
    for (const auto u : mp4w::units(in)) {
        if ((u[0] & 31) == 7 && u.size() >= 4 && u.size() <= 65535 && sps.size() < 31) sps.push_back(u);
        else if ((u[0] & 31) == 8 && u.size() <= 65535 && pps.size() < 255) pps.push_back(u);
    }
    if (sps.empty() || pps.empty()) return {};
    mp4w::Out o;
    o.u8(1); o.u8(sps[0][1]); o.u8(sps[0][2]); o.u8(sps[0][3]); o.u8(0xFF);
    o.u8(0xE0 | static_cast<uint32_t>(sps.size()));
    for (const auto s : sps) { o.u16(static_cast<uint32_t>(s.size())); o.bytes(s); }
    o.u8(static_cast<uint32_t>(pps.size()));
    for (const auto p : pps) { o.u16(static_cast<uint32_t>(p.size())); o.bytes(p); }
    const int profile = sps[0][1];
    if (profile == 100 || profile == 110 || profile == 122 || profile == 144) {
        // The high profiles say three more things, which are in the parameter set itself:
        // read past its number to them (bytes 00 00 03 hide a 00 00: the 03 isn't data).
        Bytes raw;
        for (size_t i = 4; i < sps[0].size() && raw.size() < 64; ++i) { if (i >= 6 && sps[0][i] == 3 && sps[0][i - 1] == 0 && sps[0][i - 2] == 0) continue; raw.push_back(sps[0][i]); }
        size_t bit = 0;
        const auto one = [&]() -> uint32_t { const uint32_t v = bit / 8 < raw.size() ? (raw[bit / 8] >> (7 - bit % 8)) & 1u : 0u; ++bit; return v; };
        const auto number = [&]() -> uint32_t { int zeros = 0; while (zeros < 31 && bit / 8 < raw.size() && !one()) ++zeros; uint32_t v = 1; for (int i = 0; i < zeros; ++i) v = v << 1 | one(); return v - 1; };
        (void)number();
        const uint32_t chroma = number();
        if (chroma == 3) (void)one();
        const uint32_t luma = number(), colour = number();
        o.u8(0xFC | (chroma & 3)); o.u8(0xF8 | (luma & 7)); o.u8(0xF8 | (colour & 7)); o.u8(0);
    }
    return o.b;
}

// Opus's setup for MP4 (dOps) from the head an encoder or a WebM/Ogg file gives ("OpusHead…").
inline Bytes opusSetup(std::span<const uint8_t> head) {
    if (head.size() < 19 || std::memcmp(head.data(), "OpusHead", 8) != 0) return {};
    mp4w::Out o;
    o.u8(0); o.u8(head[9]);
    o.u16(static_cast<uint32_t>(head[10] | head[11] << 8));
    o.u32(static_cast<uint32_t>(head[12]) | static_cast<uint32_t>(head[13]) << 8 | static_cast<uint32_t>(head[14]) << 16 | static_cast<uint32_t>(head[15]) << 24);
    o.u16(static_cast<uint32_t>(head[16] | head[17] << 8));
    o.u8(head[18]);
    if (head[18] != 0) o.bytes(head.subspan(19));          // (the channel map, as it is)
    return o.b;
}

// FLAC's setup for MP4 (dfLa) from its 34 bytes of stream information.
inline Bytes flacSetup(std::span<const uint8_t> info) {
    if (info.size() != 34) return {};
    mp4w::Out o;
    o.u32(0); o.u8(0x80); o.u24(34); o.bytes(info);
    return o.b;
}

class Mp4Writer {
public:
    explicit Mp4Writer(Sink& sink) : sink_(sink) {}

    // A piece is closed when it is this long (seconds), by the video's clock if there is
    // video: what a crash can lose is this much and no more.
    double piece_seconds = 1.0;
    // For tests: 64-bit places in the last index though the file is small.
    bool wide_places = false;

    // Before the first packet. The track's number for add(), or -1 if it can't be held.
    int addTrack(const Track& t) {
        if (started_ || failed_ || tracks_.size() >= 16 || t.timescale < 1 || t.is_protected) return -1;
        T x;
        x.t = t;
        const std::string& c = t.codec;
        if (t.kind == Track::Video) {
            if (t.width < 1 || t.height < 1 || t.width > 65535 || t.height > 65535 || t.extra.empty()) return -1;
            if (c == "h264") { x.entry = "avc1"; x.setup = "avcC"; }
            else if (c == "av1") { x.entry = "av01"; x.setup = "av1C"; }
            else if (c == "vp9") { x.entry = "vp09"; x.setup = "vpcC"; }
            else return -1;
        } else if (t.kind == Track::Audio) {
            if (t.channels < 1 || t.channels > 255 || t.sample_rate < 1) return -1;
            if (c == "aac") { if (t.extra.empty() || t.extra.size() > 4096) return -1; x.entry = "mp4a"; }
            else if (c == "mp3") x.entry = "mp4a";
            else if (c == "opus") {
                if (t.extra.size() < 11) return -1;
                x.entry = "Opus"; x.setup = "dOps";
                // (its setup says how many of 48000 a second; in the track's own clock here)
                x.priming = static_cast<int64_t>(t.extra[2] << 8 | t.extra[3]) * t.timescale / 48000;
            }
            else if (c == "flac") { if (t.extra.size() < 42) return -1; x.entry = "fLaC"; x.setup = "dfLa"; }
            else if (c == "pcm_s16le") x.entry = "ipcm";
            else return -1;
        } else return -1;
        if (t.extra.size() > (1u << 20)) return -1;
        tracks_.push_back(std::move(x));
        return static_cast<int>(tracks_.size()) - 1;
    }

    // One packet. Times are in the track's timescale; within a track `dts` never goes back.
    // `duration` is how long the packet lasts, if known (else it lasts until the next).
    bool add(int track, int64_t pts, int64_t dts, bool key, std::span<const uint8_t> data, int64_t duration = 0) {
        if (failed_ || finished_ || track < 0 || static_cast<size_t>(track) >= tracks_.size()) return false;
        T& x = tracks_[static_cast<size_t>(track)];
        const int64_t far = INT64_C(1) << 31;
        // Video that shows pictures out of the order it decodes them in begins decoding
        // before time nothing. A file's times can't: the track is moved later by as much,
        // and the last index says to begin playing that far in. (A file cut short lacks
        // that index, and plays such a track that much late.)
        if (!x.begun) { x.begun = true; x.shift = dts < 0 ? -dts : 0; }
        dts += x.shift; pts += x.shift;
        if (dts < 0 || data.size() > (1u << 30) || pts - dts >= far || pts - dts < -far || duration < 0 || duration >= far) return false;
        if (!x.waiting.empty() && (dts < x.waiting.back().dts || dts - x.waiting.back().dts >= far)) return false;
        if (x.waiting.empty() && x.any && dts < x.next_dts) return false;
        if (!started_ && !start()) return fail();
        if (x.t.kind == Track::Audio) key = true;
        // Is it time to close a piece?
        const bool has_video = std::any_of(tracks_.begin(), tracks_.end(), [](const T& y) { return y.t.kind == Track::Video; });
        const double held = x.waiting.empty() ? 0 : static_cast<double>(dts - x.waiting.front().dts) / x.t.timescale;
        size_t bytes = 0;
        for (const T& y : tracks_) bytes += y.data.size();
        const bool video = x.t.kind == Track::Video;
        if (!x.waiting.empty() && (has_video ? video : true) && held >= piece_seconds) { if (!piece(track, dts, false)) return fail(); }
        else if (bytes + data.size() > (8u << 20)) { if (!piece(track, dts, false)) return fail(); }
        if (!x.waiting.empty()) x.waiting.back().duration = static_cast<uint32_t>(dts - x.waiting.back().dts);
        x.waiting.push_back({dts, static_cast<int32_t>(pts - dts), static_cast<uint32_t>(data.size()), static_cast<uint32_t>(duration), key});
        x.data.insert(x.data.end(), data.begin(), data.end());
        return true;
    }

    // The end: the last piece, then the whole index, and the file becomes an ordinary MP4.
    bool finish() {
        if (failed_ || finished_) return false;
        if (!started_ && !start()) return fail();
        if (!piece(-1, 0, true)) return fail();
        mp4w::Out o;
        movie(o, true);
        const uint64_t index_at = at_;
        if (!put(o.b) || !sink_.sync()) return fail();
        // Only now, with the index safe: the sixteen spare bytes become the head of one box
        // of payload reaching to the index.
        mp4w::Out head;
        head.u32(1); head.name("mdat"); head.u64(index_at - spare_at_);
        if (!sink_.overwrite(spare_at_, head.b) || !sink_.sync()) return fail();
        finished_ = true;
        return true;
    }

    uint64_t written() const { return at_; }

private:
    struct Sample { int64_t dts; int32_t later; uint32_t size, duration; bool key; };     // (later: pts - dts)
    struct Run { uint32_t count, value; };
    struct T {
        Track t;
        const char* entry = "";
        const char* setup = nullptr;
        std::vector<Sample> waiting;             // not yet in the file
        Bytes data;                              // their bytes, one after another
        // Of what's in the file, for the last index:
        bool any = false;
        int64_t first_dts = 0, next_dts = 0;     // where the track begins; where its next packet may
        int32_t least_later = 0;
        int64_t shift = 0;                       // added to every time: a track may begin before nothing (see add())
        bool begun = false;
        int64_t priming = 0;                     // what the decoder gives first and no one should hear (Opus's pre-skip)
        bool some_later = false, some_not_key = false;
        uint64_t count = 0;
        std::vector<Run> durations, laters, chunks;      // runs of the same; chunks: packets in each piece
        std::vector<uint32_t> sizes, keys;               // keys: the packets (from 1) that need no other
        std::vector<uint64_t> places;                    // where each piece's bytes of this track begin
        uint32_t last_duration = 0;
    };

    bool fail() { failed_ = true; return false; }
    bool put(std::span<const uint8_t> b) { if (!sink_.append(b)) return false; at_ += b.size(); return true; }
    static void run(std::vector<Run>& runs, uint32_t value) { if (!runs.empty() && runs.back().value == value) ++runs.back().count; else runs.push_back({1, value}); }

    bool start() {
        if (tracks_.empty()) return false;
        started_ = true;
        mp4w::Out o;
        const size_t ftyp = o.open("ftyp");
        o.name("isom"); o.u32(0x200); o.name("isom"); o.name("iso6"); o.name("mp41");
        o.close(ftyp);
        spare_at_ = o.b.size();
        const size_t spare = o.open("free");
        o.zeros(8);
        o.close(spare);
        movie(o, false);
        return put(o.b);
    }

    // The packets waiting, as one piece. `by` is the track whose new packet (at `next_dts`)
    // closes it: all of its waiting packets go, their lengths being known; of the others,
    // all but the last. At the end everything goes.
    bool piece(int by, int64_t next_dts, bool all) {
        std::vector<size_t> take(tracks_.size(), 0);
        bool some = false;
        for (size_t i = 0; i < tracks_.size(); ++i) {
            T& x = tracks_[i];
            if (x.waiting.empty()) continue;
            Sample& last = x.waiting.back();
            if (static_cast<int>(i) == by) { last.duration = static_cast<uint32_t>(next_dts - last.dts); take[i] = x.waiting.size(); }
            else if (all) {
                // The last packet of all lasts as long as said, or as the one before it.
                if (last.duration == 0) last.duration = x.waiting.size() > 1 ? x.waiting[x.waiting.size() - 2].duration : x.last_duration ? x.last_duration : 1;
                take[i] = x.waiting.size();
            } else take[i] = x.waiting.size() - 1;
            some = some || take[i] > 0;
        }
        if (!some) return true;
        mp4w::Out o;
        const size_t moof = o.open("moof");
        const size_t mfhd = o.open("mfhd", 0, 0);
        o.u32(++pieces_);
        o.close(mfhd);
        std::vector<size_t> offset_at(tracks_.size(), 0);
        for (size_t i = 0; i < tracks_.size(); ++i) {
            if (!take[i]) continue;
            const T& x = tracks_[i];
            const size_t traf = o.open("traf");
            const size_t tfhd = o.open("tfhd", 0, 0x020000);          // (places count from this piece's start)
            o.u32(static_cast<uint32_t>(i + 1));
            o.close(tfhd);
            const size_t tfdt = o.open("tfdt", 1, 0);
            o.u64(static_cast<uint64_t>(x.waiting[0].dts));
            o.close(tfdt);
            const size_t trun = o.open("trun", 1, 0x000001 | 0x000100 | 0x000200 | 0x000400 | 0x000800);
            o.u32(static_cast<uint32_t>(take[i]));
            offset_at[i] = o.b.size();
            o.u32(0);
            for (size_t k = 0; k < take[i]; ++k) {
                const Sample& s = x.waiting[k];
                o.u32(s.duration); o.u32(s.size);
                o.u32(s.key ? 0x02000000 : 0x01010000);               // (needs no other / needs others and isn't a place to start)
                o.u32(static_cast<uint32_t>(s.later));
            }
            o.close(trun);
            if (take[i]) roll(o, x, static_cast<uint32_t>(take[i]), x.waiting[0].duration, 0x10001);      // (the description is this piece's own)
            o.close(traf);
        }
        o.close(moof);
        uint64_t payload = 0;
        std::vector<size_t> bytes(tracks_.size(), 0);
        for (size_t i = 0; i < tracks_.size(); ++i) {
            for (size_t k = 0; k < take[i]; ++k) bytes[i] += tracks_[i].waiting[k].size;
            if (take[i]) o.set32(offset_at[i], static_cast<uint32_t>(o.b.size() + 8 + payload));
            payload += bytes[i];
        }
        if (payload + 8 > 0xFFFFFFFFu) return false;
        const uint64_t piece_at = at_;
        const size_t head = o.b.size();
        o.u32(static_cast<uint32_t>(payload + 8)); o.name("mdat");
        if (!put(o.b)) return false;
        uint64_t place = piece_at + head + 8;
        for (size_t i = 0; i < tracks_.size(); ++i) {
            if (!take[i]) continue;
            T& x = tracks_[i];
            if (!put(std::span<const uint8_t>(x.data.data(), bytes[i]))) return false;
            // And into what the last index will say.
            if (!x.any) { x.any = true; x.first_dts = x.waiting[0].dts; x.least_later = x.waiting[0].later; }
            for (size_t k = 0; k < take[i]; ++k) {
                const Sample& s = x.waiting[k];
                run(x.durations, s.duration); run(x.laters, static_cast<uint32_t>(s.later));
                x.sizes.push_back(s.size);
                ++x.count;
                if (s.key) x.keys.push_back(static_cast<uint32_t>(x.count)); else x.some_not_key = true;
                if (s.later != 0) x.some_later = true;
                x.least_later = std::min(x.least_later, s.later);
                x.next_dts = s.dts + s.duration;
                x.last_duration = s.duration;
            }
            run(x.chunks, static_cast<uint32_t>(take[i]));
            x.places.push_back(place);
            place += bytes[i];
            x.waiting.erase(x.waiting.begin(), x.waiting.begin() + static_cast<ptrdiff_t>(take[i]));
            x.data.erase(x.data.begin(), x.data.begin() + static_cast<ptrdiff_t>(bytes[i]));
        }
        return true;
    }

    // moov: at the start, saying only what the tracks are (the pieces say the rest); at the
    // end (`whole`), with every packet's place, size and time.
    // Opus needs 80 ms of sound decoded before what it gives is right: so a player that
    // jumps into the middle starts that many packets earlier and plays from where it meant to.
    // Said as a "roll" group that every packet is in (the description, then who's in it).
    static void roll(mp4w::Out& o, const T& x, uint32_t packets, uint32_t packet_lasts, uint32_t description) {
        if (x.t.codec != "opus" || !packets || !packet_lasts) return;
        const uint64_t needed = (3840ull * static_cast<uint64_t>(x.t.timescale) + 47999) / 48000;
        const int16_t distance = static_cast<int16_t>(-static_cast<int64_t>(std::min<uint64_t>((needed + packet_lasts - 1) / packet_lasts, 32767)));
        const size_t sgpd = o.open("sgpd", 1, 0);
        o.name("roll"); o.u32(2); o.u32(1);                // (each description is two bytes long; there's one)
        o.u8(static_cast<uint8_t>(static_cast<uint16_t>(distance) >> 8)); o.u8(static_cast<uint8_t>(distance));
        o.close(sgpd);
        const size_t sbgp = o.open("sbgp", 0, 0);
        o.name("roll"); o.u32(1); o.u32(packets); o.u32(description);
        o.close(sbgp);
    }

    void movie(mp4w::Out& o, bool whole) const {
        // The film's own clock: one every track's clock divides, so that where a track begins
        // is said exactly (a thousandth of a second if that would be an absurd number).
        uint64_t common = 1;
        for (const T& x : tracks_) { common = std::lcm(common, static_cast<uint64_t>(x.t.timescale)); if (common > 100'000'000) break; }
        const uint32_t movie_scale = common > 100'000'000 ? 1000 : static_cast<uint32_t>(std::max<uint64_t>(common, 1000));
        const auto in_movie = [&](const T& x, int64_t v) { return static_cast<uint64_t>((static_cast<__int128>(v) * movie_scale + x.t.timescale / 2) / x.t.timescale); };
        uint64_t longest = 0;
        if (whole) for (const T& x : tracks_) if (x.any) longest = std::max(longest, in_movie(x, x.next_dts));
        const auto matrix = [&] { for (uint32_t v : {0x00010000u, 0u, 0u, 0u, 0x00010000u, 0u, 0u, 0u, 0x40000000u}) o.u32(v); };
        const auto times = [&](uint32_t scale, uint64_t duration, bool with_scale, uint32_t id) {      // (after the box's version byte, which says how wide)
            const bool wide = duration > 0xFFFFFFFFu;
            o.b[o.b.size() - 4] = wide ? 1 : 0;
            if (wide) { o.u64(0); o.u64(0); } else { o.u32(0); o.u32(0); }
            if (with_scale) o.u32(scale); else { o.u32(id); o.u32(0); }
            if (wide) o.u64(duration); else o.u32(static_cast<uint32_t>(duration));
        };
        const size_t moov = o.open("moov");
        const size_t mvhd = o.open("mvhd", 0, 0);
        times(movie_scale, longest, true, 0);
        o.u32(0x00010000); o.u16(0x0100); o.zeros(10);
        matrix();
        o.zeros(24);
        o.u32(static_cast<uint32_t>(tracks_.size() + 1));
        o.close(mvhd);
        for (size_t i = 0; i < tracks_.size(); ++i) {
            const T& x = tracks_[i];
            const bool video = x.t.kind == Track::Video;
            const uint64_t media = whole && x.any ? static_cast<uint64_t>(x.next_dts - x.first_dts) : 0;
            const size_t trak = o.open("trak");
            const size_t tkhd = o.open("tkhd", 0, 3);
            times(0, whole && x.any ? in_movie(x, x.next_dts) : 0, false, static_cast<uint32_t>(i + 1));
            o.zeros(8); o.u16(0); o.u16(0); o.u16(video ? 0 : 0x0100); o.u16(0);
            matrix();
            o.u32(video ? static_cast<uint32_t>(x.t.width) << 16 : 0); o.u32(video ? static_cast<uint32_t>(x.t.height) << 16 : 0);
            o.close(tkhd);
            if (whole && x.any && (x.first_dts > 0 || x.shift > 0 || x.priming > 0)) {
                // The track begins later than the film, or its first packets are decoded before
                // the film begins: said by a list of what to play when.
                // Playing begins `from` into the track: past what was moved (see add()), and past
                // an Opus decoder's first samples, which aren't sound. The film's time for the
                // track's first packet stays what it was given as.
                const int64_t from = std::max(x.shift, x.priming);
                const uint64_t gap = in_movie(x, x.first_dts - x.shift + from), length = in_movie(x, x.next_dts - x.first_dts - from > 0 ? x.next_dts - x.first_dts - from : 0);
                const bool wide = gap > 0x7FFFFFFFu || length > 0x7FFFFFFFu;
                const size_t edts = o.open("edts");
                const size_t elst = o.open("elst", wide ? 1 : 0, 0);
                o.u32(gap > 0 ? 2 : 1);
                if (gap > 0) { if (wide) { o.u64(gap); o.u64(~UINT64_C(0)); } else { o.u32(static_cast<uint32_t>(gap)); o.u32(0xFFFFFFFFu); } o.u32(0x00010000); }
                if (wide) { o.u64(length); o.u64(static_cast<uint64_t>(from)); } else { o.u32(static_cast<uint32_t>(length)); o.u32(static_cast<uint32_t>(from)); }
                o.u32(0x00010000);
                o.close(elst);
                o.close(edts);
            }
            const size_t mdia = o.open("mdia");
            const size_t mdhd = o.open("mdhd", 0, 0);
            times(x.t.timescale, media, true, 0);
            o.u16(0x55C4); o.u16(0);                                  // (the language: not said)
            o.close(mdhd);
            const size_t hdlr = o.open("hdlr", 0, 0);
            o.u32(0); o.name(video ? "vide" : "soun"); o.zeros(12); o.u8(0);
            o.close(hdlr);
            const size_t minf = o.open("minf");
            if (video) { const size_t b = o.open("vmhd", 0, 1); o.zeros(8); o.close(b); }
            else { const size_t b = o.open("smhd", 0, 0); o.zeros(4); o.close(b); }
            const size_t dinf = o.open("dinf");
            const size_t dref = o.open("dref", 0, 0);
            o.u32(1);
            const size_t url = o.open("url ", 0, 1);
            o.close(url); o.close(dref); o.close(dinf);
            const size_t stbl = o.open("stbl");
            const size_t stsd = o.open("stsd", 0, 0);
            o.u32(1);
            entry(o, x);
            o.close(stsd);
            const bool full = whole && x.any;
            size_t b = o.open("stts", 0, 0);
            o.u32(full ? static_cast<uint32_t>(x.durations.size()) : 0);
            if (full) for (const Run& r : x.durations) { o.u32(r.count); o.u32(r.value); }
            o.close(b);
            if (full && x.some_later) {
                b = o.open("ctts", x.least_later < 0 ? 1 : 0, 0);
                o.u32(static_cast<uint32_t>(x.laters.size()));
                for (const Run& r : x.laters) { o.u32(r.count); o.u32(r.value); }
                o.close(b);
            }
            if (full && x.some_not_key) {
                b = o.open("stss", 0, 0);
                o.u32(static_cast<uint32_t>(x.keys.size()));
                for (uint32_t k : x.keys) o.u32(k);
                o.close(b);
            }
            b = o.open("stsc", 0, 0);
            if (full) {
                // (runs of pieces holding the same number of packets)
                const size_t count_at = o.b.size();
                o.u32(0);
                uint32_t chunk = 1, entries = 0;
                for (const Run& r : x.chunks) { o.u32(chunk); o.u32(r.value); o.u32(1); chunk += r.count; ++entries; }
                o.set32(count_at, entries);
            } else o.u32(0);
            o.close(b);
            b = o.open("stsz", 0, 0);
            o.u32(0); o.u32(full ? static_cast<uint32_t>(x.sizes.size()) : 0);
            if (full) for (uint32_t s : x.sizes) o.u32(s);
            o.close(b);
            const bool wide = full && (wide_places || (!x.places.empty() && x.places.back() > 0xFFFFFFFFu));
            b = o.open(wide ? "co64" : "stco", 0, 0);
            o.u32(full ? static_cast<uint32_t>(x.places.size()) : 0);
            if (full) for (uint64_t p : x.places) { if (wide) o.u64(p); else o.u32(static_cast<uint32_t>(p)); }
            o.close(b);
            if (full && !x.durations.empty()) roll(o, x, static_cast<uint32_t>(x.sizes.size()), x.durations[0].value, 1);
            o.close(stbl); o.close(minf); o.close(mdia); o.close(trak);
        }
        if (!whole) {
            const size_t mvex = o.open("mvex");
            for (size_t i = 0; i < tracks_.size(); ++i) { const size_t trex = o.open("trex", 0, 0); o.u32(static_cast<uint32_t>(i + 1)); o.u32(1); o.u32(0); o.u32(0); o.u32(0); o.close(trex); }
            o.close(mvex);
        }
        o.close(moov);
    }

    // What a track's packets are, for the decoder.
    static void entry(mp4w::Out& o, const T& x) {
        const Track& t = x.t;
        const size_t e = o.open(x.entry);
        o.zeros(6); o.u16(1);
        if (t.kind == Track::Video) {
            o.zeros(16);
            o.u16(static_cast<uint32_t>(t.width)); o.u16(static_cast<uint32_t>(t.height));
            o.u32(0x00480000); o.u32(0x00480000); o.u32(0); o.u16(1);
            o.zeros(32);
            o.u16(0x0018); o.u16(0xFFFF);
            const size_t s = o.open(x.setup);
            o.bytes(t.extra);
            o.close(s);
        } else {
            const bool pcm = t.codec == "pcm_s16le";
            o.zeros(8);
            o.u16(static_cast<uint32_t>(t.channels)); o.u16(16); o.u32(0);
            o.u32(t.sample_rate <= 65535 ? static_cast<uint32_t>(t.sample_rate) << 16 : 0);
            if (x.setup) { const size_t s = o.open(x.setup); o.bytes(t.extra); o.close(s); }
            else if (pcm) { const size_t s = o.open("pcmC", 0, 0); o.u8(1); o.u8(16); o.close(s); }      // (low byte first, 16 bits)
            else {
                // AAC and MP3: a description within descriptions, each with its length.
                const bool aac = t.codec == "aac";
                const auto length = [&](size_t n) { o.u8(0x80 | ((n >> 21) & 0x7F)); o.u8(0x80 | ((n >> 14) & 0x7F)); o.u8(0x80 | ((n >> 7) & 0x7F)); o.u8(n & 0x7F); };
                const size_t setup = aac ? 5 + t.extra.size() : 0;
                const size_t s = o.open("esds", 0, 0);
                o.u8(3); length(3 + 5 + 13 + setup + 5 + 1);
                o.u16(0); o.u8(0);
                o.u8(4); length(13 + setup);
                o.u8(aac ? 0x40 : 0x6B); o.u8(0x15); o.u24(0); o.u32(0); o.u32(0);
                if (aac) { o.u8(5); length(t.extra.size()); o.bytes(t.extra); }
                o.u8(6); length(1); o.u8(2);
                o.close(s);
            }
        }
        o.close(e);
    }

    Sink& sink_;
    std::vector<T> tracks_;
    bool started_ = false, finished_ = false, failed_ = false;
    uint64_t at_ = 0, spare_at_ = 0;
    uint32_t pieces_ = 0;
};

}  // namespace fbx::media
