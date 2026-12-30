// The scaler held against: the same sums done in doubles (within one step); a flat picture
// staying flat; the same size giving the same bytes; a whole-number shrink by Box being the
// plain average; a mirrored picture giving the mirrored result; the quick path giving the
// plain path's bytes; and odd sizes, strides and refusals under the address checker.
// `scale_test dump <dir>` also writes pictures for comparing with ffmpeg (see scale_compare.py).
#include "xkit/media/scale.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
using namespace fbx::media;
using F = Scaler::Filter;
static const double kPi = 3.14159265358979323846;
static double shape(F f, double x) {
    x = std::fabs(x);
    if (f == F::Box) return x <= 0.5 ? 1 : 0;
    if (f == F::Linear) return x < 1 ? 1 - x : 0;
    if (f == F::Cubic) return x < 1 ? ((1.5 * x - 2.5) * x) * x + 1 : x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0;
    return x == 0 ? 1 : x < 3 ? std::sin(kPi * x) / (kPi * x) * std::sin(kPi * x / 3) / (kPi * x / 3) : 0;
}
// One direction in doubles: out[i] = the weighted mean of in around i's place.
static std::vector<double> line(const std::vector<double>& in, int to, F f) {
    const int from = static_cast<int>(in.size());
    const double step = static_cast<double>(from) / to, wide = std::max(step, 1.0), reach = f == F::Box ? step / 2 + 0.5 : (f == F::Linear ? 1 : f == F::Cubic ? 2 : 3) * wide;
    std::vector<double> out(static_cast<size_t>(to));
    for (int i = 0; i < to; ++i) {
        const double middle = (i + 0.5) * step - 0.5;
        double sum = 0, total = 0;
        for (int j = static_cast<int>(std::floor(middle - reach)) - 1; j <= static_cast<int>(std::ceil(middle + reach)) + 1; ++j) {
            const double w = f == F::Box ? std::max(0.0, std::min(j + 0.5, middle + step / 2) - std::max(j - 0.5, middle - step / 2)) : shape(f, (j - middle) / wide);
            sum += w * in[static_cast<size_t>(std::clamp(j, 0, from - 1))]; total += w;
        }
        out[static_cast<size_t>(i)] = sum / total;
    }
    return out;
}
static std::vector<uint8_t> exact(const std::vector<uint8_t>& in, int sw, int sh, int dw, int dh, int ch, F f, std::vector<double>* raw = nullptr) {
    std::vector<double> mid(static_cast<size_t>(sh) * dw * ch);
    for (int y = 0; y < sh; ++y) for (int c = 0; c < ch; ++c) {
        std::vector<double> row(static_cast<size_t>(sw));
        for (int x = 0; x < sw; ++x) row[static_cast<size_t>(x)] = in[(static_cast<size_t>(y) * sw + x) * ch + c];
        const auto o = line(row, dw, f);
        for (int x = 0; x < dw; ++x) mid[(static_cast<size_t>(y) * dw + x) * ch + c] = o[static_cast<size_t>(x)];
    }
    std::vector<uint8_t> out(static_cast<size_t>(dh) * dw * ch);
    if (raw) raw->resize(out.size());
    for (int x = 0; x < dw; ++x) for (int c = 0; c < ch; ++c) {
        std::vector<double> col(static_cast<size_t>(sh));
        for (int y = 0; y < sh; ++y) col[static_cast<size_t>(y)] = mid[(static_cast<size_t>(y) * dw + x) * ch + c];
        const auto o = line(col, dh, f);
        for (int y = 0; y < dh; ++y) { out[(static_cast<size_t>(y) * dw + x) * ch + c] = static_cast<uint8_t>(std::clamp(std::lround(o[static_cast<size_t>(y)]), 0L, 255L)); if (raw) (*raw)[(static_cast<size_t>(y) * dw + x) * ch + c] = o[static_cast<size_t>(y)]; }
    }
    return out;
}
static std::mt19937 rng(3);
// A picture with something of everything: slopes, fine stripes, edges, noise.
static std::vector<uint8_t> picture(int w, int h, int ch, int kind) {
    std::vector<uint8_t> p(static_cast<size_t>(w) * h * ch);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) for (int c = 0; c < ch; ++c) {
        int v;
        switch (kind % 5) {
            case 0: v = static_cast<int>(rng() & 255); break;
            case 1: v = (x * 255 / std::max(w - 1, 1) + y * 3 + c * 40) & 255; break;
            case 2: v = ((x / 3 + y / 5 + c) & 1) ? 255 : 0; break;
            case 3: v = static_cast<int>(127.5 + 127.5 * std::sin(x * x * 0.002 + y * 0.05 + c)); break;
            default: v = ((x - w / 2) * (x - w / 2) + (y - h / 2) * (y - h / 2) < (w * h) / 16) ? 230 - 20 * c : 20 + 10 * c; break;
        }
        p[(static_cast<size_t>(y) * w + x) * ch + c] = static_cast<uint8_t>(v);
    }
    return p;
}
static std::vector<uint8_t> scaled(const std::vector<uint8_t>& in, int sw, int sh, int dw, int dh, int ch, F f, bool plain = false) {
    Scaler s(sw, sh, dw, dh, ch, f);
    s.plain_only = plain;
    std::vector<uint8_t> out(static_cast<size_t>(dw) * dh * ch);
    s.scale(in.data(), static_cast<ptrdiff_t>(sw) * ch, out.data(), static_cast<ptrdiff_t>(dw) * ch);
    return out;
}

int main(int argc, char** argv) {
    const F filters[] = {F::Box, F::Linear, F::Cubic, F::Lanczos};
    const char* names[] = {"box", "linear", "cubic", "lanczos"};
    if (argc > 2 && std::string(argv[1]) == "dump") {
        // 640x360 BGRA and its scalings, as raw files.
        const int w = 640, h = 360;
        auto p = picture(w, h, 4, 3);
        const auto disc = picture(w, h, 4, 4);
        for (size_t i = 0; i < p.size(); ++i) p[i] = static_cast<uint8_t>((p[i] + disc[i]) / 2);
        const auto put = [&](const std::string& name, const std::vector<uint8_t>& d) { FILE* f = std::fopen((std::string(argv[2]) + "/" + name).c_str(), "wb"); if (f) { std::fwrite(d.data(), 1, d.size(), f); std::fclose(f); } };
        put("in_640x360.bgra", p);
        for (int k = 0; k < 4; ++k) for (const auto& to : {std::pair{1280, 720}, {320, 180}, {427, 240}, {900, 500}})
            put(std::string(names[k]) + "_" + std::to_string(to.first) + "x" + std::to_string(to.second) + ".bgra", scaled(p, w, h, to.first, to.second, 4, filters[k]));
        return 0;
    }
    int bad = 0;
    long cases = 0, off_by_one = 0, values = 0, further = 0, quick_differs = 0, flat_moved = 0, mirror_far = 0;
    double worst = 0;
    for (int round = 0; round < 400; ++round) {
        const int ch = 1 + static_cast<int>(rng() % 4), k = static_cast<int>(rng() % 4);
        const auto size = [&] { const int kind = static_cast<int>(rng() % 10); return kind == 0 ? 1 : kind == 1 ? 2 + static_cast<int>(rng() % 3) : 1 + static_cast<int>(rng() % 90); };
        const int sw = size(), sh = size(), dw = size(), dh = size();
        const auto in = picture(sw, sh, ch, round);
        std::vector<double> raw;
        const auto want = exact(in, sw, sh, dw, dh, ch, filters[k], &raw), got = scaled(in, sw, sh, dw, dh, ch, filters[k]), plain = scaled(in, sw, sh, dw, dh, ch, filters[k], true);
        ++cases;
        if (got != plain) { ++quick_differs; std::printf("  the quick path differs: %s %dx%d to %dx%d, %d ch\n", names[k], sw, sh, dw, dh, ch); }
        for (size_t i = 0; i < got.size(); ++i) {
            ++values;
            const double d = std::fabs(got[i] - std::clamp(raw[i], 0.0, 255.0));
            worst = std::max(worst, d);
            const int steps = std::abs(got[i] - want[i]);
            off_by_one += steps == 1;
            if (steps > 1) { if (further++ < 5) std::printf("  %s %dx%d to %dx%d, %d ch: %d against %d (exactly %.3f)\n", names[k], sw, sh, dw, dh, ch, got[i], want[i], raw[i]); }
        }
        // A flat picture stays flat.
        const uint8_t level = static_cast<uint8_t>(rng() & 255);
        for (uint8_t v : scaled(std::vector<uint8_t>(static_cast<size_t>(sw) * sh * ch, level), sw, sh, dw, dh, ch, filters[k])) if (v != level) { ++flat_moved; break; }
        // Mirrored in, mirrored out (the weights fall the same from both ends, but for rounding).
        std::vector<uint8_t> turned(in.size());
        for (int y = 0; y < sh; ++y) for (int x = 0; x < sw; ++x) for (int c = 0; c < ch; ++c) turned[(static_cast<size_t>(y) * sw + x) * ch + c] = in[(static_cast<size_t>(sh - 1 - y) * sw + (sw - 1 - x)) * ch + c];
        const auto t = scaled(turned, sw, sh, dw, dh, ch, filters[k]);
        for (int y = 0; y < dh; ++y) for (int x = 0; x < dw; ++x) for (int c = 0; c < ch; ++c)
            if (std::abs(t[(static_cast<size_t>(y) * dw + x) * ch + c] - got[(static_cast<size_t>(dh - 1 - y) * dw + (dw - 1 - x)) * ch + c]) > 1) { ++mirror_far; std::printf("  mirror: %s %dx%d to %dx%d, %d ch, kind %d\n", names[k], sw, sh, dw, dh, ch, round % 5); y = dh; x = dw; break; }
    }
    std::printf("%ld cases, %ld values: %ld one step from the doubles' rounding (%.2f%%), %ld further; furthest from exact %.3f of a step\n", cases, values, off_by_one, 100.0 * off_by_one / values, further, worst);
    std::printf("quick path differs %ld, flat pictures moved %ld, mirrored pictures apart %ld\n", quick_differs, flat_moved, mirror_far);
    bad += further || quick_differs || flat_moved || mirror_far || worst > 0.75;
    // The same size: the same bytes. A whole-number shrink by Box: the average.
    {
        const auto in = picture(97, 53, 4, 0);
        if (scaled(in, 97, 53, 97, 53, 4, F::Cubic) != in) { ++bad; std::printf("  the same size changed the picture\n"); }
        const auto p = picture(120, 90, 3, 0), q = scaled(p, 120, 90, 40, 30, 3, F::Box);
        int far = 0;
        for (int y = 0; y < 30; ++y) for (int x = 0; x < 40; ++x) for (int c = 0; c < 3; ++c) {
            int sum = 0;
            for (int j = 0; j < 3; ++j) for (int i = 0; i < 3; ++i) sum += p[(static_cast<size_t>(3 * y + j) * 120 + 3 * x + i) * 3 + c];
            if (std::fabs(q[(static_cast<size_t>(y) * 40 + x) * 3 + c] - sum / 9.0) > 0.75) ++far;
        }
        if (far) { ++bad; std::printf("  Box by three: %d values not the average\n", far); }
        // Linear going up keeps a slope a slope: never out of order.
        std::vector<uint8_t> ramp(64);
        for (int i = 0; i < 64; ++i) ramp[static_cast<size_t>(i)] = static_cast<uint8_t>(i * 4);
        const auto up = scaled(ramp, 64, 1, 500, 1, 1, F::Linear);
        for (size_t i = 1; i < up.size(); ++i) if (up[i] < up[i - 1]) { ++bad; std::printf("  a slope went out of order\n"); break; }
    }
    // Rows with bytes between them (strides), which must be left alone; and what is refused.
    {
        const int sw = 33, sh = 17, dw = 50, dh = 9, ch = 4, ss = sw * ch + 13, ds = dw * ch + 7;
        std::vector<uint8_t> in(static_cast<size_t>(ss) * sh, 0xEE), out(static_cast<size_t>(ds) * dh, 0x5A);
        const auto tight = picture(sw, sh, ch, 3);
        for (int y = 0; y < sh; ++y) std::memcpy(in.data() + static_cast<size_t>(y) * ss, tight.data() + static_cast<size_t>(y) * sw * ch, static_cast<size_t>(sw) * ch);
        Scaler s(sw, sh, dw, dh, ch);
        s.scale(in.data(), ss, out.data(), ds);
        const auto want = scaled(tight, sw, sh, dw, dh, ch, F::Cubic);
        for (int y = 0; y < dh; ++y) {
            if (std::memcmp(out.data() + static_cast<size_t>(y) * ds, want.data() + static_cast<size_t>(y) * dw * ch, static_cast<size_t>(dw) * ch)) { ++bad; std::printf("  with strides the picture differs\n"); break; }
            for (int i = dw * ch; i < ds; ++i) if (out[static_cast<size_t>(y) * ds + i] != 0x5A) { ++bad; std::printf("  bytes between rows were written\n"); y = dh; break; }
        }
        for (const auto& a : {std::array{0, 5, 5, 5, 4}, {5, 5, 0, 5, 4}, {5, 5, 5, -1, 4}, {5, 5, 5, 5, 0}, {5, 5, 5, 5, 5}, {20000, 5, 5, 5, 4}, {5, 5, 5, 20000, 1}}) { Scaler r(a[0], a[1], a[2], a[3], a[4]); uint8_t px[4] = {1, 2, 3, 4}; r.scale(px, 4, px, 4); if (r.ok()) { ++bad; std::printf("  should be refused\n"); } }
        Scaler big(1, 1, 16384, 2, 1), small(16384, 3, 1, 1, 1);
        if (!big.ok() || !small.ok()) { ++bad; std::printf("  the largest sizes should work\n"); }
    }
    // (How long it takes is printed only when asked: `<test> speed`.)
    if (argc > 1 && std::string(argv[1]) == "speed") {
    // Speed: BGRA frames.
    for (const auto& j : {std::array{1920, 1080, 1280, 720}, {1280, 720, 1920, 1080}, {1920, 1080, 1600, 900}, {3840, 2160, 1920, 1080}, {640, 360, 1920, 1080}}) {
        const auto in = picture(j[0], j[1], 4, 3);
        std::vector<uint8_t> out(static_cast<size_t>(j[2]) * j[3] * 4);
        std::printf("%dx%d to %dx%d BGRA:", j[0], j[1], j[2], j[3]);
        for (int k = 0; k < 4; ++k) {
            Scaler s(j[0], j[1], j[2], j[3], 4, filters[k]);
            double best = 1e9;
            for (int run = 0; run < 3; ++run) { const auto t = std::chrono::steady_clock::now(); s.scale(in.data(), j[0] * 4, out.data(), j[2] * 4); best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count()); }
            std::printf(" %s %.1f ms", names[k], best);
        }
        std::printf("\n");
    }
    }
    std::printf(bad ? "FAILED\n" : "all right\n");
    return bad ? 1 : 0;
}
