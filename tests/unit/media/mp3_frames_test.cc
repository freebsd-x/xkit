// MP3 frames made here, by the standard's own tables, of kinds no encoder at hand makes:
// sound shared between the ears by intensity, mixed blocks, every way of packing MPEG-2's
// scale factors, every code table, the second granule borrowing factors from the first.
// Whole, each must decode (none refused, every sample a number, none absurdly loud);
// then damaged at random, nothing may crash and every sample must still be a number.
// (That whole ones decode to the right sound was checked against two other decoders when
// the decoder was written; the test files' own check is in files_test.cc.)
#include "xkit/media/mp3_decode.h"
#include <cstdio>
#include <cstdlib>
#include <random>
using namespace fbx::media;

struct Out {
    std::vector<uint8_t> b;
    size_t bits = 0;
    void put(uint32_t v, int n) {
        for (int i = n - 1; i >= 0; --i, ++bits) {
            if (bits / 8 >= b.size()) b.push_back(0);
            if ((v >> i) & 1) b[bits / 8] |= static_cast<uint8_t>(0x80 >> (bits % 8));
        }
    }
};
static std::mt19937 rng;
static int pick(int n) { return static_cast<int>(rng() % static_cast<uint32_t>(n)); }

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    int failed = 0;
    for (const bool damage : {false, true}) {
    const int rounds = damage ? 1500 : 400;
    long frames = 0, apart = 0, with_intensity = 0, with_mixed = 0, with_short = 0, lsf = 0, not_number = 0, refused = 0;
    static const uint8_t kRuns[3][28] = {
        {6, 5, 5, 5, 6, 5, 5, 5, 6, 5, 7, 3, 11, 10, 0, 0, 7, 7, 7, 0, 6, 6, 6, 3, 8, 8, 5, 0},
        {8, 9, 6, 12, 6, 9, 9, 9, 6, 9, 12, 6, 15, 18, 0, 0, 6, 15, 12, 0, 6, 12, 9, 6, 6, 18, 9, 0},
        {9, 9, 6, 12, 9, 9, 9, 9, 9, 9, 12, 6, 18, 18, 0, 0, 12, 12, 12, 0, 12, 9, 9, 6, 15, 12, 9, 0}};
    for (int round = 0; round < rounds; ++round) {
        rng.seed(static_cast<uint32_t>(round) * 2654435761u + 17);
        const int version = pick(3) == 0 ? 3 : pick(2) ? 2 : 0, rate_i = pick(3), mode = pick(5) == 0 ? 3 : pick(4) == 0 ? pick(3) : 1, ext = mode == 1 ? pick(4) : 0;   // (the extension means something in joint stereo only)
        const bool mpeg1 = version == 3;
        const int nch = mode == 3 ? 1 : 2, granules = mpeg1 ? 2 : 1;
        static const int kRates[3] = {44100, 48000, 32000};
        const int rate = kRates[rate_i] >> (mpeg1 ? 0 : version == 2 ? 1 : 2);
        const int kbps = mpeg1 ? 320 : 160, bytes = (mpeg1 ? 144 : 72) * kbps * 1000 / rate;
        const int side = mpeg1 ? (nch == 1 ? 17 : 32) : (nch == 1 ? 9 : 17);
        const int my_rate = rate_i + (((version >> 0) & 1) + ((version >> 1) & 1)) * 3, row = my_rate - (my_rate != 0);
        const bool intensity = mode == 1 && (ext & 1);
        lsf += !mpeg1;
        std::vector<uint8_t> stream;
        int before[2] = {0, 0};                  // each channel's last block type
        const int count = 6;
        for (int n = 0; n < count; ++n) {
            Out head, body;
            head.put(0x7FF, 11); head.put(static_cast<uint32_t>(version), 2); head.put(1, 2); head.put(1, 1);
            head.put(14, 4); head.put(static_cast<uint32_t>(rate_i), 2); head.put(0, 1); head.put(0, 1);
            head.put(static_cast<uint32_t>(mode), 2); head.put(static_cast<uint32_t>(ext), 2); head.put(0, 4);
            head.put(0, mpeg1 ? 9 : 8);
            head.put(0, mpeg1 ? (nch == 1 ? 5 : 3) : (nch == 1 ? 1 : 2));
            // Each granule's shape first (the borrowing of factors depends on both).
            struct G { int block, mixed, table[3], region0, region1, compress, gain, big, scale, quad_b, preflag, sub[3]; } g[2][2];
            for (int gr = 0; gr < granules; ++gr) for (int c = 0; c < nch; ++c) {
                G& x = g[gr][c];
                // The order the standard allows: long, start, short…, stop, long.
                x.block = before[c] == 0 || before[c] == 3 ? (pick(3) ? 0 : 1) : (pick(2) ? 2 : 3);
                if (intensity && c == 1) { x.block = g[gr][0].block; }
                x.mixed = x.block == 2 && pick(2);
                if (intensity && c == 1) x.mixed = g[gr][0].mixed;
                for (int& t : x.table) do t = pick(32); while (t == 4 || t == 14);
                x.region0 = pick(16); x.region1 = pick(8);
                x.compress = mpeg1 ? pick(16) : pick(512);
                x.gain = 90 + pick(50); x.big = pick(5) == 0 ? pick(289) : pick(120);
                x.scale = pick(2); x.quad_b = pick(2); x.preflag = pick(2);
                for (int& s : x.sub) s = pick(8);
                with_mixed += x.mixed; with_short += x.block == 2;
                before[c] = x.block;
            }
            int share[2] = {0, 0};
            if (mpeg1) for (int c = 0; c < nch; ++c) { share[c] = g[0][c].block != 2 && g[1][c].block != 2 ? pick(16) : 0; head.put(static_cast<uint32_t>(share[c]), 4); }
            with_intensity += intensity;
            const int room = (bytes - 4 - side) * 8 / (granules * nch);
            for (int gr = 0; gr < granules; ++gr) for (int c = 0; c < nch; ++c) {
                G& x = g[gr][c];
                const size_t start = body.bits;
                const int n_long = x.block != 2 ? 22 : x.mixed ? (mpeg1 ? 8 : 6) : 0, n_short = x.block != 2 ? 0 : x.mixed ? 30 : 39;
                const uint8_t* bands = x.block != 2 ? mp3::kLong[row] : x.mixed ? mp3::kMixed[row] : mp3::kShort[row];
                // The scale factors: any bits will do, but as many as the standard says.
                const uint8_t* runs = kRuns[!n_short ? 0 : n_long ? 1 : 2];
                int size[4] = {0, 0, 0, 0};
                if (mpeg1) {
                    static const uint8_t kFirst[16] = {0, 0, 0, 0, 3, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4}, kSecond[16] = {0, 1, 2, 3, 0, 1, 2, 3, 1, 2, 3, 1, 2, 3, 2, 3};
                    size[0] = size[1] = kFirst[x.compress]; size[2] = size[3] = kSecond[x.compress];
                } else {
                    int v = x.compress, way;
                    if (!(intensity && c == 1)) {
                        if (v < 400) { size[0] = (v >> 4) / 5; size[1] = (v >> 4) % 5; size[2] = (v % 16) >> 2; size[3] = v % 4; way = 0; }
                        else if (v < 500) { v -= 400; size[0] = (v >> 2) / 5; size[1] = (v >> 2) % 5; size[2] = v % 4; way = 1; }
                        else { v -= 500; size[0] = v / 3; size[1] = v % 3; way = 2; }
                    } else {
                        v >>= 1;
                        if (v < 180) { size[0] = v / 36; size[1] = (v % 36) / 6; size[2] = v % 6; way = 3; }
                        else if (v < 244) { v -= 180; size[0] = (v % 64) >> 4; size[1] = (v % 16) >> 2; size[2] = v % 4; way = 4; }
                        else { v -= 244; size[0] = v / 3; size[1] = v % 3; way = 5; }
                    }
                    runs += 4 + 4 * way;
                }
                for (int run = 0; run < 4 && runs[run]; ++run) {
                    if (mpeg1 && gr == 1 && (share[c] & (8 >> run))) continue;
                    for (int k = 0; k < runs[run]; ++k) if (size[run]) body.put(static_cast<uint32_t>(pick(1 << size[run])), size[run]);
                }
                // The big values, band by band with the table of the band's region.
                const int region0 = x.block ? (x.block == 2 && !x.mixed ? 8 : 7) : x.region0, region1 = x.block ? 255 : x.region1;
                int line = 0, pairs = 0, band = 0, left = bands[0];
                while (pairs < x.big && line < 576 && left && static_cast<int>(body.bits - start) < room - 200) {
                    const int table = x.table[band <= region0 ? 0 : band <= region0 + region1 + 1 ? 1 : 2];
                    const mp3::Book& book = mp3::kBooks[table];
                    for (; left > 0 && pairs < x.big && line < 576 && static_cast<int>(body.bits - start) < room - 200; left -= 2, ++pairs, line += 2) {
                        if (!book.count) continue;
                        const mp3::Code& code = book.codes[pick(pick(3) ? std::min(book.count, 9) : book.count)];
                        body.put(code.code, code.length);
                        for (int v : {code.x, code.y}) {
                            if (v == 15 && book.linbits) body.put(static_cast<uint32_t>(pick(4) ? pick(std::min(1 << book.linbits, 40)) : pick(1 << book.linbits)), book.linbits);
                            if (v) body.put(static_cast<uint32_t>(pick(2)), 1);
                        }
                    }
                    if (left <= 0) { ++band; left = band < 40 ? bands[band] : 0; }
                }
                x.big = pairs;
                for (int quads = pick(60); quads > 0 && line + 4 <= 576 && static_cast<int>(body.bits - start) < room - 20; --quads, line += 4) {
                    const int q = pick(16);
                    if (x.quad_b) body.put(static_cast<uint32_t>(q ^ 15), 4);
                    else for (const mp3::Code& code : mp3::kQuadA) if (code.x == q) body.put(code.code, code.length);
                    for (int k = 0; k < 4; ++k) if (q & (8 >> k)) body.put(static_cast<uint32_t>(pick(2)), 1);
                }
                head.put(static_cast<uint32_t>(body.bits - start), 12); head.put(static_cast<uint32_t>(x.big), 9); head.put(static_cast<uint32_t>(x.gain), 8);
                head.put(static_cast<uint32_t>(x.compress), mpeg1 ? 4 : 9);
                head.put(x.block != 0, 1);
                if (x.block) {
                    head.put(static_cast<uint32_t>(x.block), 2); head.put(static_cast<uint32_t>(x.mixed), 1);
                    head.put(static_cast<uint32_t>(x.table[0]), 5); head.put(static_cast<uint32_t>(x.table[1]), 5);
                    for (int s : x.sub) head.put(static_cast<uint32_t>(s), 3);
                } else {
                    for (int t : x.table) head.put(static_cast<uint32_t>(t), 5);
                    head.put(static_cast<uint32_t>(x.region0), 4); head.put(static_cast<uint32_t>(x.region1), 3);
                }
                if (mpeg1) head.put(static_cast<uint32_t>(x.preflag), 1);
                head.put(static_cast<uint32_t>(x.scale), 1); head.put(static_cast<uint32_t>(x.quad_b), 1);
            }
            head.b.resize(static_cast<size_t>(4 + side), 0);
            body.b.resize(static_cast<size_t>(bytes - 4 - side), 0);
            stream.insert(stream.end(), head.b.begin(), head.b.end());
            stream.insert(stream.end(), body.b.begin(), body.b.end());
        }
        if (damage) for (int k = 1 + pick(30); k > 0; --k) {
            const size_t at = static_cast<size_t>(pick(static_cast<int>(stream.size())));
            if (at % static_cast<size_t>(bytes) < 3 && pick(4)) continue;       // (mostly past the header, or little gets in)
            stream[at] = pick(3) ? static_cast<uint8_t>(pick(256)) : static_cast<uint8_t>(stream[at] ^ (1 << pick(8)));
        }
        Mp3Decoder ours;
        std::vector<float> a;
        for (int n = 0; n < count; ++n) {
            const std::span<const uint8_t> frame(stream.data() + static_cast<size_t>(n * bytes), static_cast<size_t>(damage && pick(8) == 0 ? pick(bytes) : bytes));
            ++frames;
            if (!ours.decode(frame, a)) { ++refused; if (!damage) { std::printf("round %d frame %d: refused\n", round, n); ++apart; } continue; }
            for (float v : a) if (!std::isfinite(v) || (!damage && std::fabs(v) > 1000)) { ++not_number; break; }
            if (!damage && a.size() != static_cast<size_t>(granules * 576 * nch)) ++apart;
            if (damage && pick(10) == 0) ours.reset();
        }
    }
    std::printf("%s frames: %ld, refused %ld, wrong %ld, with a sample that is no number %ld (MPEG-2/2.5 rounds %ld, short granules %ld, mixed %ld, with intensity %ld)\n",
                damage ? "damaged" : "whole", frames, refused, apart, not_number, lsf, with_short, with_mixed, with_intensity);
    failed += apart || not_number;
    }
    std::printf(failed ? "FAILED\n" : "all right\n");
    return failed ? 1 : 0;
}
