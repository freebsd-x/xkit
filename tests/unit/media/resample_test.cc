// The resampler held against what it should give: a sine in is the same sine out (the
// output is in step with the input, so sample for sample), a tone above half the new rate
// is gone, a steady level stays, the length is right, and a stream pushed in pieces of any
// size comes out bit for bit as when pushed whole.
#include "xkit/media/resample.h"
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <random>
#include <string>
using namespace fbx::media;
static const double kPi = 3.14159265358979323846;

static std::vector<float> run(Resampler& r, const std::vector<float>& in, std::mt19937* pieces, int ch) {
    std::vector<float> out;
    size_t at = 0;
    while (at < in.size()) {
        size_t n = pieces ? ((*pieces)() % 3000) * static_cast<size_t>(ch) : in.size();
        n = std::min(n, in.size() - at);
        r.push(std::span<const float>(in.data() + at, n), out);
        at += n;
    }
    r.finish(out);
    return out;
}
// A sine of `hz` through the resampler: how far (dB) the output is from the same sine at the new rate.
static double tone(int from, int to, double hz, Resampler::Quality q, double* level = nullptr) {
    Resampler r(from, to, 1, q);
    const int n = from / 2;                          // (half a second)
    std::vector<float> in(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) in[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(2 * kPi * hz * i / from));
    const auto out = run(r, in, nullptr, 1);
    const size_t edge = out.size() / 5;              // (the ends lean on silence)
    double err = 0, sig = 0, got = 0;
    for (size_t i = edge; i + edge < out.size(); ++i) {
        const double want = 0.5 * std::sin(2 * kPi * hz * static_cast<double>(i) / to);
        err += (out[i] - want) * (out[i] - want); sig += want * want; got += static_cast<double>(out[i]) * out[i];
    }
    if (level) *level = 10 * std::log10(std::max(got, 1e-30) / (0.125 * static_cast<double>(out.size() - 2 * edge)));
    return 10 * std::log10(std::max(err, 1e-30) / sig);
}

int main(int argc, char** argv) {
    int bad = 0;
    const int pairs[][2] = {{44100, 48000}, {48000, 44100}, {48000, 16000}, {8000, 48000}, {22050, 44100}, {96000, 44100}, {11025, 48000}, {48000, 47999}, {44100, 44056}, {192000, 8000}, {8000, 192000}, {32000, 48000}, {48000, 96000}};
    const struct { Resampler::Quality q; const char* name; double flat; } kinds[] = {{Resampler::Quality::Fast, "fast", 0.55}, {Resampler::Quality::Good, "good", 0.75}, {Resampler::Quality::Best, "best", 0.87}};
    for (const auto& kind : kinds) {
        double worst_pass = -1e9, worst_stop = -1e9;
        for (const auto& p : pairs) {
            const double top = std::min(p[0], p[1]) / 2.0;
            // In the band kept: tones up to `flat` of half the lower rate.
            for (double part : {0.01, 0.1, 0.3, 0.5, kind.flat * 0.8, kind.flat}) worst_pass = std::max(worst_pass, tone(p[0], p[1], top * part, kind.q));
            // Going down: tones between the new half rate and the old one must be gone.
            if (p[1] < p[0]) for (double part : {1.02, 1.1, 1.5, 1.9}) {
                const double hz = top * part;
                if (hz >= p[0] / 2.0) continue;
                double level = 0;
                tone(p[0], p[1], hz, kind.q, &level);
                worst_stop = std::max(worst_stop, level);
            }
        }
        // Where the band kept ends: the highest tone still within 0.1 dB and 3 dB, 44.1 to 48 kHz.
        double flat01 = 0, flat3 = 0;
        for (double hz = 15000; hz < 22050; hz += 150) { double level = 0; tone(44100, 48000, hz, kind.q, &level); if (level > -0.1 && flat01 == hz - 150) flat01 = hz; if (flat01 == 0 && level > -0.1) flat01 = hz; if (level > -3) flat3 = hz; }
        std::printf("%s: tones kept are within %.1f dB of exact (to %.0f%% of half the lower rate); tones that must go are %.1f dB down; 44.1 to 48 kHz: flat to %.0f Hz, 3 dB down at %.0f Hz\n", kind.name, worst_pass, kind.flat * 100, worst_stop, flat01, flat3);
        if (worst_pass > -70 || worst_stop > -80) { ++bad; std::printf("  NOT GOOD ENOUGH\n"); }
    }
    // Pieces of any size, any channels: the same bits as whole; the right length; a steady level stays.
    std::mt19937 rng(5);
    long streams = 0, differ = 0, wrong_length = 0, level_off = 0;
    for (int round = 0; round < 150; ++round) {
        const int rates[] = {8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 47999, 44056, 12345};
        const int from = rates[rng() % 12], to = rates[rng() % 12], ch = 1 + static_cast<int>(rng() % (round % 5 == 0 ? 8 : 2));
        const size_t frames = rng() % 30000;
        std::vector<float> in(frames * static_cast<size_t>(ch));
        const bool steady = round % 3 == 0;
        for (size_t i = 0; i < in.size(); ++i) in[i] = steady ? 0.25f * static_cast<float>(1 + i % static_cast<size_t>(ch)) : static_cast<float>(static_cast<int>(rng() % 2001) - 1000) / 1000.0f;
        const auto q = round % 2 ? Resampler::Quality::Good : Resampler::Quality::Fast;
        Resampler a(from, to, ch, q), b(from, to, ch, q);
        if (!a.ok()) { ++bad; continue; }
        const auto whole = run(a, in, nullptr, ch), pieces = run(b, in, &rng, ch);
        ++streams;
        if (whole != pieces) { ++differ; std::printf("  pieces differ: %d to %d, %d ch, %zu frames\n", from, to, ch, frames); }
        const size_t want = static_cast<size_t>((static_cast<int64_t>(frames) * to + from - 1) / from);
        if (whole.size() != want * static_cast<size_t>(ch)) { ++wrong_length; std::printf("  length: %d to %d, %zu frames in, %zu out, %zu wanted\n", from, to, frames, whole.size() / static_cast<size_t>(ch), want); }
        if (steady && whole.size() > 0) {
            const size_t out_frames = whole.size() / static_cast<size_t>(ch), edge = out_frames / 3;
            if (frames > 3000) for (size_t i = edge; i + edge < out_frames; ++i) for (int c = 0; c < ch; ++c)
                if (std::fabs(whole[i * static_cast<size_t>(ch) + static_cast<size_t>(c)] - 0.25f * static_cast<float>(1 + c)) > 2e-6f) { ++level_off; i = out_frames; break; }
        }
        // And once more after reset(): the same again.
        std::vector<float> again;
        a.push(in, again); a.finish(again);
        if (again != whole) { ++differ; std::printf("  after finish the stream differs\n"); }
    }
    std::printf("%ld streams in pieces: %ld differ from whole, %ld of the wrong length, %ld where a steady level moved\n", streams, differ, wrong_length, level_off);
    bad += differ || wrong_length || level_off;
    // What is refused.
    for (const auto& p : {std::pair{0, 48000}, {48000, 0}, {-1, 5}, {8000, 4000000}, {1, 48000}}) { Resampler r(p.first, p.second, 2); std::vector<float> out; const float in[4] = {1, 1, 1, 1}; r.push(in, out); r.finish(out); if (r.ok() || !out.empty()) { ++bad; std::printf("  %d to %d should be refused\n", p.first, p.second); } }
    { Resampler r(44100, 48000, 9); if (r.ok()) ++bad; Resampler same(48000, 48000, 2); std::vector<float> out; const float in[5] = {1, 2, 3, 4, 5}; same.push(in, out); same.finish(out); if (out.size() != 4 || out[3] != 4) { ++bad; std::printf("  the same rate should pass whole frames as they are\n"); } }
    // (How long it takes is printed only when asked: `<test> speed`.)
    if (argc > 1 && std::string(argv[1]) == "speed") {
    // Speed: a minute of stereo.
    for (const auto& p : {std::pair{44100, 48000}, {48000, 44100}, {48000, 16000}, {48000, 47999}}) {
        std::vector<float> in(static_cast<size_t>(p.first) * 60 * 2), out;
        for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<float>(static_cast<int>(rng() % 2001) - 1000) / 2000.0f;
        Resampler r(p.first, p.second, 2);
        const auto t = std::chrono::steady_clock::now();
        r.push(in, out); r.finish(out);
        std::printf("a minute of stereo, %d to %d: %.0f ms\n", p.first, p.second, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
    }
    }
    std::printf(bad ? "FAILED\n" : "all right\n");
    return bad ? 1 : 0;
}
