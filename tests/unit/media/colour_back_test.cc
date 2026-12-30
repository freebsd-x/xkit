// BGRA to planes held against: the standards' sums in doubles (within a step); white, black
// and greys coming out exact; the quick path giving the plain path's bytes; there and back
// again through ToBgra; odd sizes, padded rows and refusals under the address checker.
// `colour_back_test dump <dir>` writes a picture and its planes for comparing with ffmpeg.
#include "xkit/media/colour.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
using namespace fbx::media;
static std::mt19937 rng(9);
struct Out { std::vector<uint8_t> y, u, v; int cw, ch; };
static Out back(const std::vector<uint8_t>& px, int w, int h, Matrix m, bool full, bool plain = false) {
    Out o; o.cw = (w + 1) / 2; o.ch = (h + 1) / 2;
    o.y.assign(static_cast<size_t>(w) * h, 0); o.u.assign(static_cast<size_t>(o.cw) * o.ch, 0); o.v = o.u;
    PlanesOut p; p.y = o.y.data(); p.u = o.u.data(); p.v = o.v.data(); p.y_stride = w; p.c_stride = o.cw; p.matrix = m; p.full_range = full;
    FromBgra f; f.plain_only = plain;
    if (!f.convert(px.data(), static_cast<ptrdiff_t>(w) * 4, w, h, p)) o.y.clear();
    return o;
}
static std::vector<uint8_t> picture(int w, int h, int kind) {
    std::vector<uint8_t> p(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) for (int c = 0; c < 4; ++c) {
        int v;
        if (kind % 3 == 0) v = static_cast<int>(rng() & 255);
        else if (kind % 3 == 1) v = static_cast<int>(127.5 + 127.5 * std::sin(x * 0.07 * (c + 1) + y * 0.05 + c));
        else v = ((x / 16 + y / 16 + c) % 3) * 127;
        p[(static_cast<size_t>(y) * w + x) * 4 + c] = static_cast<uint8_t>(v);
    }
    return p;
}
int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[1]) == "dump") {
        const int w = 640, h = 360;
        const auto p = picture(w, h, 1);
        const Out o = back(p, w, h, Matrix::Bt709, false);
        const auto put = [&](const char* name, const std::vector<uint8_t>& a, const std::vector<uint8_t>* b = nullptr, const std::vector<uint8_t>* c = nullptr) { FILE* f = std::fopen((std::string(argv[2]) + "/" + name).c_str(), "wb"); if (!f) return; std::fwrite(a.data(), 1, a.size(), f); if (b) std::fwrite(b->data(), 1, b->size(), f); if (c) std::fwrite(c->data(), 1, c->size(), f); std::fclose(f); };
        put("in.bgra", p); put("ours.yuv", o.y, &o.u, &o.v);
        return 0;
    }
    int bad = 0;
    long values = 0, one_off = 0, further = 0, quick_differs = 0;
    double worst = 0;
    for (int round = 0; round < 300; ++round) {
        const int w = round % 7 == 0 ? 1 + static_cast<int>(rng() % 3) : 1 + static_cast<int>(rng() % 150), h = round % 11 == 0 ? 1 : 1 + static_cast<int>(rng() % 80);
        const Matrix m = round % 3 == 0 ? Matrix::Bt601 : round % 3 == 1 ? Matrix::Bt709 : Matrix::Bt2020;
        const bool full = round % 2;
        const auto px = picture(w, h, round);
        const Out o = back(px, w, h, m, full), plain = back(px, w, h, m, full, true);
        if (o.y != plain.y || o.u != plain.u || o.v != plain.v) { ++quick_differs; std::printf("  the quick path differs at %dx%d\n", w, h); }
        const double kr = m == Matrix::Bt601 ? 0.299 : m == Matrix::Bt709 ? 0.2126 : 0.2627, kb = m == Matrix::Bt601 ? 0.114 : m == Matrix::Bt709 ? 0.0722 : 0.0593, kg = 1 - kr - kb;
        const double ys = full ? 255 : 219, cs = full ? 255 : 224, y0 = full ? 0 : 16;
        const auto at = [&](int x, int y, int c) { return static_cast<double>(px[(static_cast<size_t>(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)) * 4 + c]); };
        const auto check = [&](int got, double want) { ++values; const double d = std::fabs(got - std::clamp(want, 0.0, 255.0)); worst = std::max(worst, d); const int steps = std::abs(got - static_cast<int>(std::lround(std::clamp(want, 0.0, 255.0)))); one_off += steps == 1; if (steps > 1 && further++ < 5) std::printf("  %dx%d: %d against %.3f\n", w, h, got, want); };
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) check(o.y[static_cast<size_t>(y) * w + x], y0 + (kb * at(x, y, 0) + kg * at(x, y, 1) + kr * at(x, y, 2)) * ys / 255);
        for (int cy = 0; cy < o.ch; ++cy) for (int cx = 0; cx < o.cw; ++cx) {
            double c[3];
            for (int k = 0; k < 3; ++k) { c[k] = 0; for (int j = 0; j < 2; ++j) c[k] += (at(2 * cx - 1, 2 * cy + j, k) + 2 * at(2 * cx, 2 * cy + j, k) + at(2 * cx + 1, 2 * cy + j, k)) / 8; }
            const double luma = kb * c[0] + kg * c[1] + kr * c[2];
            check(o.u[static_cast<size_t>(cy) * o.cw + cx], 128 + (c[0] - luma) / (2 * (1 - kb)) * cs / 255);
            check(o.v[static_cast<size_t>(cy) * o.cw + cx], 128 + (c[2] - luma) / (2 * (1 - kr)) * cs / 255);
        }
    }
    std::printf("%ld values: %ld one step from the doubles' rounding (%.2f%%), %ld further; furthest from exact %.3f of a step; quick path differs %ld\n", values, one_off, 100.0 * one_off / values, further, worst, quick_differs);
    bad += further || quick_differs || worst > 0.6;
    // Greys: luma exact at the ends, chroma 128 for every one, every matrix.
    for (const Matrix m : {Matrix::Bt601, Matrix::Bt709, Matrix::Bt2020}) for (const bool full : {false, true}) for (int g = 0; g < 256; ++g) {
        std::vector<uint8_t> px(5 * 3 * 4, static_cast<uint8_t>(g));
        const Out o = back(px, 5, 3, m, full);
        const int want = full ? g : static_cast<int>(std::lround(16 + g * 219.0 / 255));
        for (uint8_t v : o.y) if (v != want) { ++bad; std::printf("  grey %d: luma %d, not %d\n", g, v, want); break; }
        for (uint8_t v : o.u) if (v != 128) { ++bad; std::printf("  grey %d: chroma %d\n", g, v); break; }
        for (uint8_t v : o.v) if (v != 128) { ++bad; std::printf("  grey %d: chroma %d\n", g, v); break; }
    }
    // There and back: flat colours come back within two steps; a smooth picture closely.
    {
        int far = 0;
        for (int k = 0; k < 500; ++k) {
            const uint8_t b = static_cast<uint8_t>(rng()), g = static_cast<uint8_t>(rng()), r = static_cast<uint8_t>(rng());
            std::vector<uint8_t> px(8 * 6 * 4);
            for (size_t i = 0; i < px.size(); i += 4) { px[i] = b; px[i + 1] = g; px[i + 2] = r; px[i + 3] = 255; }
            const Out o = back(px, 8, 6, Matrix::Bt709, k % 2);
            Planes p; p.y = o.y.data(); p.u = o.u.data(); p.v = o.v.data(); p.y_stride = 8; p.c_stride = 4; p.w = 8; p.h = 6; p.matrix = Matrix::Bt709; p.full_range = k % 2;
            std::vector<uint8_t> again(px.size());
            ToBgra t; t.convert(p, again.data(), 32);
            for (size_t i = 0; i < px.size(); ++i) if (i % 4 != 3 && std::abs(again[i] - px[i]) > (k % 2 ? 2 : 3)) { ++far; break; }
        }
        if (far) { ++bad; std::printf("  %d flat colours came back more than a few steps off\n", far); }
        const int w = 320, h = 200;
        const auto px = picture(w, h, 1);
        const Out o = back(px, w, h, Matrix::Bt709, false);
        Planes p; p.y = o.y.data(); p.u = o.u.data(); p.v = o.v.data(); p.y_stride = w; p.c_stride = o.cw; p.w = w; p.h = h;
        std::vector<uint8_t> again(px.size());
        ToBgra t; t.convert(p, again.data(), w * 4);
        double mse = 0; long n = 0;
        for (size_t i = 0; i < px.size(); ++i) if (i % 4 != 3) { mse += (again[i] - px[i]) * (again[i] - px[i]); ++n; }
        const double psnr = 10 * std::log10(255.0 * 255.0 / (mse / n));
        std::printf("a smooth picture there and back: %.1f dB\n", psnr);
        if (psnr < 40) ++bad;
    }
    // Padded rows left alone; refusals.
    {
        const int w = 21, h = 9, cw = 11, ch = 5, s = w * 4 + 5, ys = w + 3, cs = cw + 6;
        const auto tight = picture(w, h, 0);
        std::vector<uint8_t> in(static_cast<size_t>(s) * h, 0xEE), y(static_cast<size_t>(ys) * h, 0x5A), u(static_cast<size_t>(cs) * ch, 0x5A), v = u;
        for (int r = 0; r < h; ++r) std::memcpy(in.data() + static_cast<size_t>(r) * s, tight.data() + static_cast<size_t>(r) * w * 4, static_cast<size_t>(w) * 4);
        PlanesOut p; p.y = y.data(); p.u = u.data(); p.v = v.data(); p.y_stride = ys; p.c_stride = cs;
        FromBgra f;
        f.convert(in.data(), s, w, h, p);
        const Out want = back(tight, w, h, Matrix::Bt709, false);
        for (int r = 0; r < h; ++r) { if (std::memcmp(y.data() + static_cast<size_t>(r) * ys, want.y.data() + static_cast<size_t>(r) * w, static_cast<size_t>(w))) { ++bad; std::printf("  padded rows: luma differs\n"); break; } for (int i = w; i < ys; ++i) if (y[static_cast<size_t>(r) * ys + i] != 0x5A) { ++bad; std::printf("  bytes between rows written\n"); r = h; break; } }
        for (int r = 0; r < ch; ++r) { if (std::memcmp(u.data() + static_cast<size_t>(r) * cs, want.u.data() + static_cast<size_t>(r) * cw, static_cast<size_t>(cw)) || std::memcmp(v.data() + static_cast<size_t>(r) * cs, want.v.data() + static_cast<size_t>(r) * cw, static_cast<size_t>(cw))) { ++bad; std::printf("  padded rows: chroma differs\n"); break; } for (int i = cw; i < cs; ++i) if (u[static_cast<size_t>(r) * cs + i] != 0x5A || v[static_cast<size_t>(r) * cs + i] != 0x5A) { ++bad; std::printf("  bytes between chroma rows written\n"); r = ch; break; } }
        PlanesOut none;
        if (f.convert(in.data(), s, w, h, none) || f.convert(nullptr, s, w, h, p) || f.convert(in.data(), s, 0, h, p) || f.convert(in.data(), s, w, -1, p) || f.convert(in.data(), s, 20000, h, p)) { ++bad; std::printf("  should be refused\n"); }
    }
    // (How long it takes is printed only when asked: `<test> speed`.)
    if (argc > 1 && std::string(argv[1]) == "speed") {
    // Speed.
    for (const auto& size : {std::pair{1920, 1080}, {1280, 720}, {3840, 2160}}) {
        const auto px = picture(size.first, size.second, 1);
        Out o; o.cw = (size.first + 1) / 2; o.ch = (size.second + 1) / 2;
        o.y.resize(static_cast<size_t>(size.first) * size.second); o.u.resize(static_cast<size_t>(o.cw) * o.ch); o.v = o.u;
        PlanesOut p; p.y = o.y.data(); p.u = o.u.data(); p.v = o.v.data(); p.y_stride = size.first; p.c_stride = o.cw;
        FromBgra f;
        double best = 1e9;
        for (int run = 0; run < 5; ++run) { const auto t = std::chrono::steady_clock::now(); f.convert(px.data(), size.first * 4, size.first, size.second, p); best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count()); }
        std::printf("%dx%d: %.1f ms\n", size.first, size.second, best);
    }
    }
    std::printf(bad ? "FAILED\n" : "all right\n");
    return bad ? 1 : 0;
}
