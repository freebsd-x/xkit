// The colour conversion against the exact answer, worked in floating point from the
// standards' formulas with the same chroma weights: every layout, depth, matrix and range,
// on noise (the worst case) of odd sizes, and on the extremes. Within one step everywhere.
// With a file name: converts that raw picture and writes BGRA, to compare with ffmpeg's.
#include "xkit/media/colour.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
using namespace fbx::media;
int main(int argc, char** argv) {
    if (argc >= 7) {      // file w h sx sy matrix(601|709) -> BGRA on stdout (8-bit, limited range)
        const int w = std::atoi(argv[2]), h = std::atoi(argv[3]), sx = std::atoi(argv[4]), sy = std::atoi(argv[5]);
        const int cw = (w + sx) >> sx, ch = (h + sy) >> sy;
        std::vector<uint8_t> in(static_cast<size_t>(w * h + 2 * cw * ch)), out(static_cast<size_t>(w * h * 4));
        FILE* f = std::fopen(argv[1], "rb");
        if (!f) return 1;
        while (std::fread(in.data(), 1, in.size(), f) == in.size()) {
            Planes p; p.y = in.data(); p.u = p.y + w * h; p.v = p.u + cw * ch; p.y_stride = w; p.c_stride = cw; p.w = w; p.h = h; p.sx = sx; p.sy = sy;
            p.matrix = std::atoi(argv[6]) == 601 ? Matrix::Bt601 : Matrix::Bt709;
            ToBgra c;
            if (!c.convert(p, out.data(), w * 4)) return 1;
            std::fwrite(out.data(), 1, out.size(), stdout);
        }
        return 0;
    }
    std::mt19937 rng(20261230);
    long cases = 0, pixels = 0, off_by_one = 0;
    int worst = 0;
    for (int bits : {8, 10, 12, 16}) for (int layout = 0; layout < 4; ++layout) for (Matrix m : {Matrix::Bt601, Matrix::Bt709, Matrix::Bt2020}) for (bool full : {false, true}) for (int kind = 0; kind < 3; ++kind) for (bool centred : {false, true}) {
        if (centred && layout > 1) continue;      // (only where there's a colour sample to two columns: as JPEG places them)
        const int w = kind == 0 ? 37 : kind == 1 ? 2 : 67, h = kind == 0 ? 23 : kind == 1 ? 1 : 5;
        const int sx = layout == 0 || layout == 1 ? 1 : 0, sy = layout == 0 ? 1 : 0;
        const bool grey = layout == 3;
        const int cw = (w + sx) >> sx, ch = (h + sy) >> sy, top = (1 << bits) - 1, bytes = bits > 8 ? 2 : 1;
        std::vector<uint16_t> Y(static_cast<size_t>(w * h)), U(static_cast<size_t>(cw * ch)), V(static_cast<size_t>(cw * ch));
        const auto fill = [&](std::vector<uint16_t>& v) { for (auto& s : v) s = static_cast<uint16_t>(kind == 2 ? (rng() % 2 ? top : 0) : rng() % (top + 1)); };
        fill(Y); fill(U); fill(V);
        std::vector<uint8_t> y8, u8, v8;
        const auto pack = [&](const std::vector<uint16_t>& v, std::vector<uint8_t>& o) { o.resize(v.size() * static_cast<size_t>(bytes)); if (bytes == 2) std::memcpy(o.data(), v.data(), o.size()); else for (size_t i = 0; i < v.size(); ++i) o[i] = static_cast<uint8_t>(v[i]); };
        pack(Y, y8); pack(U, u8); pack(V, v8);
        Planes p; p.y = y8.data(); p.u = grey ? nullptr : u8.data(); p.v = grey ? nullptr : v8.data();
        p.y_stride = w * bytes; p.c_stride = cw * bytes; p.w = w; p.h = h; p.sx = sx; p.sy = sy; p.bits = bits; p.matrix = m; p.full_range = full; p.centred = centred;
        std::vector<uint8_t> out(static_cast<size_t>(w * h * 4));
        ToBgra c;
        if (!c.convert(p, out.data(), w * 4)) { std::puts("refused"); return 1; }
        ++cases;
        {   // The fast path and the plain one: the same bytes.
            std::vector<uint8_t> plain(out.size());
            ToBgra one; one.plain_only = true;
            if (!one.convert(p, plain.data(), w * 4) || plain != out) { std::printf("the fast path differs from the plain one (bits %d layout %d)\n", bits, layout); return 1; }
        }
        const double kr = m == Matrix::Bt601 ? 0.299 : m == Matrix::Bt709 ? 0.2126 : 0.2627, kb = m == Matrix::Bt601 ? 0.114 : m == Matrix::Bt709 ? 0.0722 : 0.0593, kg = 1 - kr - kb;
        const double unit = 1 << (bits - 8), ys = full ? top : 219 * unit, cs = full ? top : 224 * unit, yo = full ? 0 : 16 * unit, mid = 1 << (bits - 1);
        const auto chroma = [&](const std::vector<uint16_t>& C, int x, int y) {
            int r0 = y, r1 = y; double w0 = 1, w1 = 0;
            if (sy) { r0 = y / 2; w0 = 0.75; w1 = 0.25; r1 = std::clamp((y & 1) ? r0 + 1 : r0 - 1, 0, ch - 1); }
            const auto across = [&](int r) { if (!sx) return double(C[static_cast<size_t>(r * cw + x)]); if (centred) { const int i = x / 2, j = (x & 1) ? std::min(i + 1, cw - 1) : std::max(i - 1, 0); return 0.75 * C[static_cast<size_t>(r * cw + i)] + 0.25 * C[static_cast<size_t>(r * cw + j)]; } const int i = x / 2, j = (x & 1) ? std::min(i + 1, cw - 1) : i; return (C[static_cast<size_t>(r * cw + i)] + C[static_cast<size_t>(r * cw + j)]) / 2.0; };
            return w0 * across(r0) + w1 * across(r1);
        };
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const double l = (Y[static_cast<size_t>(y * w + x)] - yo) / ys, pb = grey ? 0 : (chroma(U, x, y) - mid) / cs, pr = grey ? 0 : (chroma(V, x, y) - mid) / cs;
            const double want[3] = {l + 2 * (1 - kb) * pb, l - 2 * (1 - kb) * kb / kg * pb - 2 * (1 - kr) * kr / kg * pr, l + 2 * (1 - kr) * pr};
            for (int k = 0; k < 3; ++k) {
                const int exact = static_cast<int>(std::lround(std::clamp(want[k] * 255, 0.0, 255.0)));
                const int d = std::abs(exact - out[static_cast<size_t>((y * w + x) * 4 + k)]);
                worst = std::max(worst, d); off_by_one += d == 1; ++pixels;
            }
            if (out[static_cast<size_t>((y * w + x) * 4 + 3)] != 255) { std::puts("alpha"); return 1; }
        }
    }
    std::printf("%ld cases, %ld values: worst difference from exact %d, %.3f%% one step off\n", cases, pixels, worst, 100.0 * static_cast<double>(off_by_one) / static_cast<double>(pixels));
    return worst > 1;
}
