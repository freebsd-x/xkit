// The MP4 writer against our own MP4 reader, on recordings made up at random: every packet
// must come back with its bytes, times and key mark, from the finished file and (up to the
// last whole piece) from one cut off at any byte, as a crash would leave it. And what the
// writer must refuse.
#include "xkit/media/mp4.h"
#include "xkit/media/mp4_write.h"
#include <cstdio>
#include <map>
#include <random>
using namespace fbx::media;
static std::mt19937 rng(11);
static int pick(int n) { return static_cast<int>(rng() % static_cast<uint32_t>(n)); }
struct Given { int track; int64_t pts, dts; bool key; Bytes data; };

// What the reader finds in `file`: for each track, its packets in order.
static bool read(const Bytes& file, std::vector<std::vector<Given>>& out, std::vector<Track>* tracks = nullptr) {
    MemorySource src(file);
    auto r = Mp4Reader::open(src);
    if (!r) return false;
    out.assign(r->tracks().size(), {});
    if (tracks) *tracks = r->tracks();
    Packet p;
    while (r->next(p)) {
        if (p.track < 0 || static_cast<size_t>(p.track) >= out.size()) return false;
        Given g{p.track, p.pts, p.dts, p.key, Bytes(p.size)};
        if (!src.read(p.at, g.data.data(), p.size)) return false;
        out[static_cast<size_t>(p.track)].push_back(std::move(g));
    }
    return true;
}

int main() {
    int bad = 0;
    long rounds = 0, packets = 0, cuts = 0, cut_packets = 0, cut_unreadable = 0;
    for (int round = 0; round < 300; ++round) {
        MemorySink sink;
        Mp4Writer w(sink);
        w.piece_seconds = 0.05 + pick(100) / 100.0;
        w.wide_places = pick(4) == 0;
        const int n_tracks = 1 + pick(3);
        std::vector<Track> tracks;
        std::vector<int64_t> at, step;
        std::vector<int> reorder;
        const bool with_video = pick(4) != 0;
        for (int i = 0; i < n_tracks; ++i) {
            Track t;
            if (i == 0 && with_video) {
                t.kind = Track::Video; t.codec = pick(2) ? "h264" : "av1"; t.timescale = pick(2) ? 90000 : 30000; t.width = 2 + pick(4000); t.height = 2 + pick(2000);
                t.extra.assign(static_cast<size_t>(7 + pick(40)), static_cast<uint8_t>(pick(256)));
                step.push_back(t.timescale / (10 + pick(50))); reorder.push_back(pick(3) == 0 ? 1 + pick(3) : 0);
                at.push_back(reorder.back() ? -reorder.back() * step.back() : pick(3) == 0 ? pick(50000) : 0);       // (out-of-order video begins before nothing)
            } else {
                t.kind = Track::Audio; t.sample_rate = pick(2) ? 48000 : 44100; t.timescale = static_cast<uint32_t>(t.sample_rate); t.channels = 1 + pick(2); t.bits = 16;
                switch (pick(5)) {
                    case 0: t.codec = "aac"; t.extra = {0x11, 0x90}; break;
                    case 1: t.codec = "opus"; t.extra.assign(11, 0); t.extra[1] = static_cast<uint8_t>(t.channels); break;
                    case 2: t.codec = "flac"; t.extra.assign(42, 3); t.extra[0] = t.extra[1] = t.extra[2] = t.extra[3] = 0; break;
                    case 3: t.codec = "mp3"; break;
                    default: t.codec = "pcm_s16le"; break;
                }
                step.push_back(t.codec == "pcm_s16le" ? 1 : 960 + pick(200)); reorder.push_back(0);
                at.push_back(pick(3) == 0 ? pick(40000) : 0);
            }
            tracks.push_back(t);
            if (w.addTrack(t) != i) { ++bad; std::printf("round %d: track %d (%s) refused\n", round, i, t.codec.c_str()); }
        }
        std::vector<std::vector<Given>> given(static_cast<size_t>(n_tracks));
        const int total = 20 + pick(400);
        for (int k = 0; k < total; ++k) {
            // The track that is furthest behind goes next (as a recorder would give them), now and then another.
            int i = 0;
            for (int j = 1; j < n_tracks; ++j) if (static_cast<double>(at[static_cast<size_t>(j)]) / tracks[static_cast<size_t>(j)].timescale < static_cast<double>(at[static_cast<size_t>(i)]) / tracks[static_cast<size_t>(i)].timescale) i = j;
            if (pick(8) == 0) i = pick(n_tracks);
            const size_t ti = static_cast<size_t>(i);
            const bool video = tracks[ti].kind == Track::Video, pcm = tracks[ti].codec == "pcm_s16le";
            const int frames = pcm ? 1 + pick(2000) : 1;
            Given g;
            g.track = i; g.dts = at[ti];
            const size_t count = given[ti].size();
            // (Out of order: every third picture is shown `reorder` steps later than its turn, the others one earlier.)
            g.pts = g.dts + (reorder[ti] ? (count % 3 == 0 ? reorder[ti] + 2 : reorder[ti] - 1) * step[ti] : 0);
            g.key = !video || count % static_cast<size_t>(7 + round % 30) == 0;
            g.data.resize(pcm ? static_cast<size_t>(frames * tracks[ti].channels * 2) : static_cast<size_t>(1 + pick(pick(10) ? 300 : 20000)));
            for (auto& b : g.data) b = static_cast<uint8_t>(rng());
            const int64_t length = pcm ? frames : step[ti] + (video && pick(6) == 0 ? pick(static_cast<int>(step[ti])) : 0);
            if (!w.add(i, g.pts, g.dts, g.key, g.data, pick(2) ? length : 0)) { ++bad; std::printf("round %d: packet refused\n", round); break; }
            at[ti] += length;
            given[ti].push_back(std::move(g));
            ++packets;
        }
        // As a crash leaves it: the bytes so far, cut anywhere.
        const Bytes so_far = sink.bytes;
        for (int c = 0; c < 3; ++c) {
            Bytes part(so_far.begin(), so_far.begin() + pick(static_cast<int>(so_far.size()) + 1));
            if (c == 0) part = so_far;
            std::vector<std::vector<Given>> got;
            ++cuts;
            if (!read(part, got)) { ++cut_unreadable; if (part.size() > 3000) { ++bad; std::printf("round %d: a file cut at %zu of %zu bytes can't be read\n", round, part.size(), so_far.size()); } continue; }
            for (size_t i = 0; i < got.size() && i < given.size(); ++i) {
                if (got[i].size() > given[i].size()) { ++bad; std::printf("round %d: more packets than given\n", round); break; }
                // (plain samples come back joined: by the bytes)
                if (tracks[i].codec == "pcm_s16le") continue;
                for (size_t k = 0; k < got[i].size(); ++k) {
                    ++cut_packets;
                    const Given& a = given[i][k]; const Given& b = got[i][k];
                    const int64_t shift = given[i][0].dts < 0 ? -given[i][0].dts : 0;        // (a track that began before nothing plays that much late in a cut file)
                    if (a.data != b.data || a.key != b.key || a.dts + shift != b.dts || a.pts + shift != b.pts) { ++bad; std::printf("round %d cut: track %zu packet %zu differs (dts %lld against %lld)\n", round, i, k, static_cast<long long>(a.dts), static_cast<long long>(b.dts)); break; }
                }
            }
        }
        if (!w.finish()) { ++bad; std::printf("round %d: finish failed\n", round); continue; }
        if (w.finish() || w.add(0, 1 << 30, 1 << 30, true, so_far)) { ++bad; std::printf("round %d: more was taken after the end\n", round); }
        std::vector<std::vector<Given>> got;
        std::vector<Track> back;
        if (!read(sink.bytes, got, &back) || got.size() != given.size()) { ++bad; std::printf("round %d: the finished file can't be read (%zu tracks)\n", round, got.size()); continue; }
        ++rounds;
        for (size_t i = 0; i < given.size(); ++i) {
            if (back[i].codec != tracks[i].codec || back[i].timescale != tracks[i].timescale || back[i].extra != tracks[i].extra || back[i].width != tracks[i].width || back[i].height != tracks[i].height || back[i].channels != tracks[i].channels) { ++bad; std::printf("round %d: track %zu came back otherwise (%s, %zu bytes of setup against %zu)\n", round, i, back[i].codec.c_str(), back[i].extra.size(), tracks[i].extra.size()); }
            if (tracks[i].codec == "pcm_s16le") {
                Bytes a, b;
                for (const Given& g : given[i]) a.insert(a.end(), g.data.begin(), g.data.end());
                for (const Given& g : got[i]) b.insert(b.end(), g.data.begin(), g.data.end());
                if (a != b || (!got[i].empty() && got[i][0].dts != given[i][0].dts)) { ++bad; std::printf("round %d: plain samples differ\n", round); }
                continue;
            }
            if (got[i].size() != given[i].size()) { ++bad; std::printf("round %d: track %zu: %zu packets of %zu\n", round, i, got[i].size(), given[i].size()); continue; }
            for (size_t k = 0; k < got[i].size(); ++k) {
                const Given& a = given[i][k]; const Given& b = got[i][k];
                if (a.data != b.data || a.key != b.key || a.dts != b.dts || a.pts != b.pts) { ++bad; std::printf("round %d: track %zu (%s) packet %zu: dts %lld pts %lld key %d came back %lld %lld %d\n", round, i, tracks[i].codec.c_str(), k, static_cast<long long>(a.dts), static_cast<long long>(a.pts), a.key, static_cast<long long>(b.dts), static_cast<long long>(b.pts), b.key); break; }
            }
        }
    }
    std::printf("%ld recordings, %ld packets: finished files read back whole; %ld cut files (%ld too short to read), %ld packets read back from them\n", rounds, packets, cuts, cut_unreadable, cut_packets);
    // What must be refused.
    {
        MemorySink sink;
        Mp4Writer w(sink);
        Track v; v.kind = Track::Video; v.codec = "h264"; v.timescale = 90000; v.width = 64; v.height = 64; v.extra = {1, 2, 3};
        Track t = v;
        int refused = 0;
        t.codec = "hevc"; refused += w.addTrack(t) < 0;
        t = v; t.width = 0; refused += w.addTrack(t) < 0;
        t = v; t.extra.clear(); refused += w.addTrack(t) < 0;
        t = v; t.timescale = 0; refused += w.addTrack(t) < 0;
        t = v; t.is_protected = true; refused += w.addTrack(t) < 0;
        t = v; t.kind = Track::Subtitle; refused += w.addTrack(t) < 0;
        Track a; a.kind = Track::Audio; a.codec = "aac"; a.timescale = 48000; a.sample_rate = 48000; a.channels = 2;
        refused += w.addTrack(a) < 0;                         // (AAC without its configuration)
        a.codec = "vorbis"; refused += w.addTrack(a) < 0;
        if (refused != 8) { ++bad; std::printf("%d of 8 bad tracks refused\n", refused); }
        const int id = w.addTrack(v);
        const uint8_t d[4] = {1, 2, 3, 4};
        int no = 0;
        no += !w.add(5, 0, 0, true, d); no += !w.add(-1, 0, 0, true, d);
        if (!w.add(id, 3000, 3000, true, d) || !w.add(id, 6000, 6000, false, d)) { ++bad; std::printf("good packets refused\n"); }
        no += !w.add(id, 3000, 3000, false, d);               // (back in time)
        no += !w.add(id, INT64_C(1) << 40, 9000, false, d);   // (shown absurdly later than decoded)
        no += w.addTrack(v) < 0;                              // (a track after the first packet)
        if (no != 5) { ++bad; std::printf("%d of 5 bad calls refused\n", no); }
        if (!w.finish()) { ++bad; std::printf("finish failed after refusals\n"); }
        Mp4Writer none(sink);
        if (none.finish()) { ++bad; std::printf("a file with no track was finished\n"); }
    }
    // The helpers.
    {
        const uint8_t stream[] = {0, 0, 0, 1, 0x67, 100, 0, 30, 0xAC, 0xD9, 0x40, 0, 0, 1, 0x68, 0xEB, 0xE3, 0, 0, 0, 1, 0x65, 0x88, 0x84, 0, 0, 0, 0, 1, 0x41, 0x9A};
        const Bytes setup = h264Setup(stream);
        Bytes out; bool key = false;
        h264ToLengths(stream, out, &key);
        // SPS of 7 bytes (with the high profile's four more at the end), PPS of 3; four pieces by their lengths.
        const Bytes want_out = {0, 0, 0, 7, 0x67, 100, 0, 30, 0xAC, 0xD9, 0x40, 0, 0, 0, 3, 0x68, 0xEB, 0xE3, 0, 0, 0, 3, 0x65, 0x88, 0x84, 0, 0, 0, 2, 0x41, 0x9A};
        if (out != want_out || !key) { ++bad; std::printf("h264ToLengths is wrong (%zu bytes)\n", out.size()); }
        if (setup.size() != 6 + 2 + 7 + 1 + 2 + 3 + 4 || setup[0] != 1 || setup[1] != 100 || setup[3] != 30 || setup[5] != 0xE1 || setup[setup.size() - 4] != 0xFD) { ++bad; std::printf("h264Setup is wrong (%zu bytes)\n", setup.size()); }
        if (!h264Setup(std::span<const uint8_t>(stream + 17, 14)).empty()) { ++bad; std::printf("h264Setup made something of nothing\n"); }
        const uint8_t head[19] = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 2, 0x38, 0x01, 0x80, 0xBB, 0, 0, 0, 0, 0};
        if (opusSetup(head) != Bytes{0, 2, 0x01, 0x38, 0, 0, 0xBB, 0x80, 0, 0, 0}) { ++bad; std::printf("opusSetup is wrong\n"); }
        if (!opusSetup(std::span<const uint8_t>(head, 10)).empty() || !flacSetup(std::span<const uint8_t>(head, 19)).empty()) { ++bad; std::printf("a setup was made of too little\n"); }
    }
    // Opus says how far before a place a player must start decoding to be right there (80 ms:
    // four packets of 20 ms, eight of 10): in every piece and in the last index. Others don't.
    {
        const auto count = [](const Bytes& b, const Bytes& what) { size_t n = 0; for (auto at = b.begin(); (at = std::search(at, b.end(), what.begin(), what.end())) != b.end(); ++at) ++n; return n; };
        const auto written = [](const char* codec, uint32_t lasts, int packets) {
            MemorySink sink;
            Mp4Writer w(sink);
            w.piece_seconds = 0.5;
            Track t; t.kind = Track::Audio; t.codec = codec; t.timescale = 48000; t.sample_rate = 48000; t.channels = 2; t.bits = 16;
            if (t.codec == "opus") { t.extra.assign(11, 0); t.extra[1] = 2; }
            const int n = w.addTrack(t);
            const Bytes packet(40, 0x5A);
            bool ok = n >= 0;
            for (int i = 0; ok && i < packets; ++i) ok = w.add(n, int64_t{i} * lasts, int64_t{i} * lasts, true, packet, lasts);
            return ok && w.finish() ? sink.bytes : Bytes{};
        };
        const Bytes head = {'s', 'g', 'p', 'd', 1, 0, 0, 0, 'r', 'o', 'l', 'l', 0, 0, 0, 2, 0, 0, 0, 1};
        const auto with = [&](int16_t distance) { Bytes b = head; b.push_back(static_cast<uint8_t>(static_cast<uint16_t>(distance) >> 8)); b.push_back(static_cast<uint8_t>(distance)); return b; };
        const Bytes twenty = written("opus", 960, 100), ten = written("opus", 480, 100), plain = written("pcm_s16le", 960, 100);
        // (Two seconds in pieces of half a second: four pieces, and the index.)
        if (twenty.empty() || count(twenty, with(-4)) != 5 || count(twenty, head) != 5) { ++bad; std::printf("Opus of 20 ms packets: %zu roll descriptions of -4 (of %zu), not 5\n", count(twenty, with(-4)), count(twenty, head)); }
        if (ten.empty() || count(ten, with(-8)) != count(ten, head) || count(ten, head) < 2) { ++bad; std::printf("Opus of 10 ms packets: %zu roll descriptions of -8 (of %zu)\n", count(ten, with(-8)), count(ten, head)); }
        // The whole file's: every one of its hundred packets, by the index's first description.
        const Bytes all = {'s', 'b', 'g', 'p', 0, 0, 0, 0, 'r', 'o', 'l', 'l', 0, 0, 0, 1, 0, 0, 0, 100, 0, 0, 0, 1};
        if (count(twenty, all) != 1) { ++bad; std::printf("the index doesn't put all 100 Opus packets in the roll group\n"); }
        if (plain.empty() || count(plain, {'s', 'g', 'p', 'd'}) || count(plain, {'s', 'b', 'g', 'p'})) { ++bad; std::printf("plain samples were given a roll group\n"); }
        // And our own reader still reads it as it was written.
        std::vector<std::vector<Given>> got;
        if (!read(twenty, got) || got.size() != 1 || got[0].size() != 100) { ++bad; std::printf("our reader read %zu of the 100 Opus packets\n", got.empty() ? size_t{0} : got[0].size()); }
    }
    std::printf(bad ? "FAILED\n" : "all right\n");
    return bad ? 1 : 0;
}
