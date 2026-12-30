// The readers and the sound decoders on the test files (tests/data/media, and the clips
// xkit's other tests use): each file's tracks and packets as ffprobe read them when the
// files were made (files_expected.inc); every FLAC track decoded to the samples whose MD5
// the file itself records; every MP3 to within three steps of 16 bits of ffmpeg's decoding
// (kept as FLAC beside it); seeking landing on packets the file has; and every file
// damaged at random, read and decoded to the end: nothing may crash or read outside it.
#include "xkit/media/flac.h"
#include "xkit/media/flac_decode.h"
#include "xkit/media/mkv.h"
#include "xkit/media/mp3.h"
#include "xkit/media/mp3_decode.h"
#include "xkit/media/mp4.h"
#include "xkit/media/ogg.h"
#include "xkit/media/wav.h"

#include <openssl/evp.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <string>

using namespace fbx::media;

namespace {

struct Expected { const char* file; int track; const char* codec; long packets, bytes, keys; int rate, channels, width; };
const Expected kExpected[] = {
#include "files_expected.inc"
};

int bad = 0;
[[gnu::format(printf, 1, 2)]] void fail(const char* format, ...) {
    ++bad;
    std::va_list args;
    va_start(args, format);
    std::printf("  ");
    std::vprintf(format, args);
    std::printf("\n");
    va_end(args);
}

Bytes slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

std::unique_ptr<Reader> open(Source& s) {
    std::unique_ptr<Reader> r = WavReader::open(s);
    if (!r) r = Mp4Reader::open(s);
    if (!r) r = MkvReader::open(s);
    if (!r) r = FlacReader::open(s);
    if (!r) r = OggReader::open(s);
    if (!r) r = Mp3Reader::open(s);
    return r;
}

// A packet's bytes: those the reader holds (Ogg puts packets together), or the file's.
bool bytesOf(Reader& r, Source& s, const Packet& p, Bytes& raw, std::span<const uint8_t>& data) {
    if (const Bytes* h = r.held()) { data = *h; return true; }
    if (p.size > (64u << 20)) return false;
    raw.resize(p.size);
    if (!s.read(p.at, raw.data(), p.size)) return false;
    data = raw;
    return true;
}

// Every packet of a file read, the FLAC and MP3 ones decoded. For damaged files: what comes of it doesn't matter, only that it ends.
void readAll(const Bytes& file, std::mt19937* seeks) {
    MemorySource s(file);
    auto r = open(s);
    if (!r) return;
    std::map<int, FlacDecoder> flac;
    std::map<int, Mp3Decoder> mp3;
    for (size_t i = 0; i < r->tracks().size(); ++i) {
        const Track& t = r->tracks()[i];
        if (t.codec == "flac") { if (!flac[static_cast<int>(i)].setUp(t.extra)) flac.erase(static_cast<int>(i)); }
        else if (t.codec == "mp3") mp3[static_cast<int>(i)];
    }
    Packet p;
    Bytes raw;
    std::vector<int32_t> whole;
    std::vector<float> samples;
    long packets = 0;
    while (r->next(p) && packets < 200000) {
        ++packets;
        std::span<const uint8_t> data;
        if (!bytesOf(*r, s, p, raw, data)) continue;
        if (auto f = flac.find(p.track); f != flac.end()) (void)f->second.decode(data, whole);
        else if (auto m = mp3.find(p.track); m != mp3.end()) { if (m->second.decode(data, samples)) for (float v : samples) if (!(v == v)) { fail("an MP3 sample that is no number"); break; } }
        if (seeks && (*seeks)() % 40 == 0) { (void)r->seek(static_cast<double>((*seeks)() % 3000) / 1000.0); for (auto& m : mp3) m.second.reset(); }
    }
}

}  // namespace

int main() {
    const std::string data = XKIT_TEST_DATA;
    std::set<std::string> files;
    for (const Expected& e : kExpected) files.insert(e.file);

    // 1. Tracks and packets, as ffprobe read them.
    for (const Expected& e : kExpected) {
        const Bytes file = slurp(data + "/" + e.file);
        if (file.empty()) { fail("%s is missing", e.file); continue; }
        MemorySource s(file);
        auto r = open(s);
        if (!r || static_cast<size_t>(e.track) >= r->tracks().size()) { fail("%s: not read, or no track %d", e.file, e.track); continue; }
        const Track& t = r->tracks()[static_cast<size_t>(e.track)];
        if (t.codec != e.codec) fail("%s track %d: %s, not %s", e.file, e.track, t.codec.c_str(), e.codec);
        if (e.rate && (t.sample_rate != e.rate || t.channels != e.channels)) fail("%s track %d: %d Hz %d channels, not %d and %d", e.file, e.track, t.sample_rate, t.channels, e.rate, e.channels);
        if (e.width && t.width != e.width) fail("%s track %d: %d wide, not %d", e.file, e.track, t.width, e.width);
        long packets = 0, bytes = 0, keys = 0;
        Packet p;
        while (r->next(p)) {
            if (p.track != e.track) continue;
            ++packets; bytes += static_cast<long>(p.size); keys += p.key;
        }
        // (An MP3 file's first frame may hold only a table of contents: ffprobe counts its bytes, we skip it.)
        const bool mp3_file = std::string(e.file).ends_with(".mp3");
        if (e.packets && packets != e.packets) fail("%s track %d: %ld packets, not %ld", e.file, e.track, packets, e.packets);
        if (mp3_file ? bytes > e.bytes || bytes < e.bytes - 1500 : bytes != e.bytes) fail("%s track %d: %ld bytes, not %ld", e.file, e.track, bytes, e.bytes);
        if (e.packets && keys != e.keys) fail("%s track %d: %ld packets that need no other, not %ld", e.file, e.track, keys, e.keys);
    }
    std::printf("%zu tracks of %zu files read as ffprobe read them\n", std::size(kExpected), files.size());

    // 2. FLAC: the samples' MD5 is the one the file records.
    FlacDecoder::Met met;
    int flacs = 0, unrecorded = 0;
    for (const std::string& name : files) {
        const Bytes file = slurp(data + "/" + name);
        MemorySource s(file);
        auto r = open(s);
        if (!r) continue;
        for (size_t i = 0; i < r->tracks().size(); ++i) {
            const Track& t = r->tracks()[i];
            if (t.codec != "flac") continue;
            FlacDecoder d;
            if (!d.setUp(t.extra)) { fail("%s: FLAC not set up", name.c_str()); continue; }
            EVP_MD_CTX* md = EVP_MD_CTX_new();
            EVP_DigestInit_ex(md, EVP_md5(), nullptr);
            Packet p;
            Bytes raw, plain;
            std::vector<int32_t> samples;
            const int width = (d.bits() + 7) / 8;
            while (r->next(p)) {
                if (p.track != static_cast<int>(i)) continue;
                std::span<const uint8_t> bytes;
                if (!bytesOf(*r, s, p, raw, bytes) || !d.decode(bytes, samples)) { fail("%s: a FLAC frame was refused", name.c_str()); break; }
                plain.clear();
                for (const int32_t v : samples) for (int k = 0; k < width; ++k) plain.push_back(static_cast<uint8_t>(static_cast<uint32_t>(v) >> (8 * k)));
                EVP_DigestUpdate(md, plain.data(), plain.size());
            }
            uint8_t sum[16]; unsigned n = 0;
            EVP_DigestFinal_ex(md, sum, &n);
            EVP_MD_CTX_free(md);
            // Where the stream information's MD5 is: after an Ogg, a bare, or a "fLaC"/dfLa head.
            const size_t at = t.extra.size() >= 51 && t.extra[0] == 0x7F ? 17 + 18 : t.extra.size() == 34 ? 18 : 8 + 18;
            bool recorded = false;                  // (a file written as a stream may record none: all zeros)
            for (size_t k = 0; k < 16 && at + k < t.extra.size(); ++k) recorded = recorded || t.extra[at + k];
            if (recorded && (t.extra.size() < at + 16 || std::memcmp(sum, t.extra.data() + at, 16) != 0)) fail("%s: the FLAC samples' MD5 isn't the file's", name.c_str());
            flacs += recorded;
            unrecorded += !recorded;
            met.constant += d.met.constant; met.verbatim += d.met.verbatim; met.fixed += d.met.fixed; met.lpc += d.met.lpc; met.wasted += d.met.wasted; met.escaped += d.met.escaped;
        }
    }
    std::printf("%d FLAC tracks decode to their own MD5, %d more record none (frames met: fixed %ld, lpc %ld, verbatim %ld, escaped %ld)\n", flacs, unrecorded, met.fixed, met.lpc, met.verbatim, met.escaped);
    if (flacs < 7 || !met.fixed || !met.lpc || !met.escaped) fail("too few kinds of FLAC met");

    // 3. MP3: within three steps of ffmpeg's decoding.
    for (const char* name : {"joint44", "stereo22", "mono8"}) {
        const Bytes file = slurp(data + "/media/" + name + ".mp3"), want_file = slurp(data + "/media/" + name + ".expected.flac");
        MemorySource s(file), ws(want_file);
        auto r = Mp3Reader::open(s);
        auto wr = FlacReader::open(ws);
        if (!r || !wr) { fail("%s: not read", name); continue; }
        Mp3Decoder d;
        FlacDecoder wd;
        if (!wd.setUp(wr->tracks()[0].extra)) { fail("%s: its expected samples can't be set up", name); continue; }
        std::vector<float> ours, part;
        std::vector<int32_t> want, piece;
        Packet p;
        Bytes raw;
        while (r->next(p)) { raw.resize(p.size); if (!s.read(p.at, raw.data(), p.size) || !d.decode(raw, part)) { fail("%s: a frame was refused", name); break; } ours.insert(ours.end(), part.begin(), part.end()); }
        while (wr->next(p)) { raw.resize(p.size); if (!ws.read(p.at, raw.data(), p.size) || !wd.decode(raw, piece)) { fail("%s: its expected samples can't be decoded", name); break; } want.insert(want.end(), piece.begin(), piece.end()); }
        const size_t ch = static_cast<size_t>(d.channels());
        if (ch == 0 || want.size() < 1000 * ch || ours.size() < want.size()) { fail("%s: %zu samples of ours, %zu wanted", name, ours.size(), want.size()); continue; }
        // ffmpeg leaves out the encoder's lead-in: find by how much (whole frames of samples in).
        size_t best = 0; double least = 1e30;
        for (size_t shift = 0; shift <= 3000 && (shift * ch + want.size()) <= ours.size(); ++shift) {
            double sum = 0;
            for (size_t i = 0; i < 800 * ch; ++i) sum += std::fabs(ours[shift * ch + i + 400 * ch] * 32768.0 - want[i + 400 * ch]);
            if (sum < least) { least = sum; best = shift; }
        }
        double worst = 0;
        for (size_t i = 0; i < want.size(); ++i) worst = std::max(worst, std::fabs(std::lround(std::clamp(ours[best * ch + i] * 32768.0f, -32768.0f, 32767.0f)) - static_cast<double>(want[i])));
        std::printf("%s.mp3: %zu samples, %d Hz, %d channels; furthest from ffmpeg's %g of 32768 (lead-in %zu)\n", name, want.size() / ch, d.rate(), d.channels(), worst, best);
        if (worst > 3) fail("%s: MP3 samples %g steps from ffmpeg's", name, worst);
    }

    // 4. Seeking: wherever one lands, the packets from there are packets the file has.
    std::mt19937 rng(7);
    long seeks = 0;
    for (const std::string& name : files) {
        const Bytes file = slurp(data + "/" + name);
        MemorySource s(file);
        auto r = open(s);
        if (!r) continue;
        std::set<std::tuple<int, int64_t, uint64_t, uint32_t>> all;
        Packet p;
        while (r->next(p)) all.insert({p.track, p.pts, p.at, p.size});
        // (Plain samples are cut into packets from wherever one lands; Ogg's are put together anew.)
        const bool held = r->held() != nullptr || r->tracks()[0].codec.starts_with("pcm");
        for (int k = 0; k < 20; ++k) {
            if (!r->seek(static_cast<double>(rng() % 1200) / 1000.0)) break;
            ++seeks;
            for (int n = 0; n < 5 && r->next(p); ++n)
                if (!held && !all.count({p.track, p.pts, p.at, p.size})) { fail("%s: after a seek, a packet the file doesn't have (track %d at %llu)", name.c_str(), p.track, static_cast<unsigned long long>(p.at)); k = 20; break; }
        }
    }
    std::printf("%ld seeks land on packets the files have\n", seeks);

    // 5. Damaged files.
    long damaged = 0;
    for (const std::string& name : files) {
        const Bytes file = slurp(data + "/" + name);
        for (int round = 0; round < 60; ++round) {
            Bytes b = file;
            const int how = static_cast<int>(rng() % 4);
            if (how == 0) b.resize(rng() % (b.size() + 1));
            else for (int k = 1 + static_cast<int>(rng() % (how == 1 ? 3 : 40)); k > 0 && !b.empty(); --k) {
                // (mostly in the first part, where the indexes are)
                const size_t at = rng() % (how == 3 ? b.size() : std::min<size_t>(b.size(), 3000));
                b[at] = rng() % 3 ? static_cast<uint8_t>(rng()) : static_cast<uint8_t>(rng() % 2 ? 0xFF : 0);
            }
            readAll(b, round % 2 ? &rng : nullptr);
            ++damaged;
        }
    }
    std::printf("%ld damaged files read and decoded to the end\n", damaged);
    std::printf(bad ? "FAILED\n" : "all right\n");
    return bad ? 1 : 0;
}
