// Recovers the standard's synthesis window D[512] (ISO/IEC 11172-3, table 3-B.3): the
// reference (minimp3, CC0) holds it folded for its own arithmetic. Our filterbank, written
// as the standard's flow chart has it, is run beside the reference's on random input; the
// window is then the one unknown, and comes out by least squares, sixteen numbers for each
// of the 32 output phases. That every number lands on a whole 1/65536 (as the table's
// are), and the fit leaves nothing over, shows both the window and our matrixing right.
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#define MINIMP3_FLOAT_OUTPUT
#include "minimp3.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
int main() {
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> rnd(-1, 1);
    const int granules = 40;
    static float qmf[15 * 64 * 2], lins[(18 + 15) * 64 * 2];
    std::vector<double> V(1024, 0.0);
    // Normal equations for each phase j: A[j] (16x16), b[j] (16).
    static double A[32][16][16], B[32][16];
    double cosv[64][32];
    for (int i = 0; i < 64; ++i) for (int k = 0; k < 32; ++k) cosv[i][k] = std::cos((16 + i) * (2 * k + 1) * M_PI / 64);
    for (int g = 0; g < granules; ++g) {
        float gr[576 * 2], in[576];
        for (float& x : in) x = rnd(rng);
        std::memcpy(gr, in, sizeof(in));
        float pcm[1152];
        mp3d_synth_granule(qmf, gr, 18, 1, pcm, lins);
        for (int t = 0; t < 18; ++t) {
            for (int i = 1023; i >= 64; --i) V[i] = V[i - 64];
            for (int i = 0; i < 64; ++i) { double s = 0; for (int k = 0; k < 32; ++k) s += cosv[i][k] * in[18 * k + t]; V[i] = s; }
            if (g < 2) continue;                          // (until the history is full)
            for (int j = 0; j < 32; ++j) {
                double u[16];
                for (int i = 0; i < 8; ++i) { u[2 * i] = V[128 * i + j]; u[2 * i + 1] = V[128 * i + 96 + j]; }
                const double y = pcm[32 * t + j];
                for (int a = 0; a < 16; ++a) { B[j][a] += u[a] * y; for (int c = 0; c < 16; ++c) A[j][a][c] += u[a] * u[c]; }
            }
        }
    }
    double D[512], worst_off = 0;
    for (int j = 0; j < 32; ++j) {
        double M[16][17];
        for (int a = 0; a < 16; ++a) { for (int c = 0; c < 16; ++c) M[a][c] = A[j][a][c]; M[a][16] = B[j][a]; }
        for (int a = 0; a < 16; ++a) if (A[j][a][a] < 1e-9) { for (int c = 0; c < 16; ++c) M[a][c] = M[c][a] = 0; M[a][a] = 1; M[a][16] = 0; }
        for (int c = 0; c < 16; ++c) {
            int p = c;
            for (int r = c + 1; r < 16; ++r) if (std::fabs(M[r][c]) > std::fabs(M[p][c])) p = r;
            for (int k = 0; k < 17; ++k) std::swap(M[c][k], M[p][k]);
            // (Phase 16's every other tap meets a sum that is always nothing, cos of an odd quarter turn:
            // the standard's numbers there can't be told from here, and never matter. Left at 0.)
            if (std::fabs(M[c][c]) < 1e-9) { for (int r = 0; r < 16; ++r) M[r][c] = 0; M[c][c] = 1; M[c][16] = 0; continue; }
            for (int r = 0; r < 16; ++r) if (r != c) { const double f = M[r][c] / M[c][c]; for (int k = c; k < 17; ++k) M[r][k] -= f * M[c][k]; }
        }
        for (int a = 0; a < 16; ++a) D[32 * a + j] = M[a][16] / M[a][a];
    }
    const double scale = (75038.0 / 65536.0) / D[256];
    std::fprintf(stderr, "the reference's output is ours times %.6f\n", 1 / scale);
    std::printf("// The synthesis window D[512] of ISO/IEC 11172-3 (table 3-B.3), times 65536 (whole numbers there).\n// Made by mp3gen/fit_window.cc; see there.\ninline constexpr int32_t kWindow[512] = {");
    for (int i = 0; i < 512; ++i) {
        const double v = D[i] * scale * 65536, r = std::round(v);
        worst_off = std::max(worst_off, std::fabs(v - r));
        std::printf("%s%d,", i % 16 ? "" : "\n    ", static_cast<int>(r));
    }
    std::printf("\n};\n");
    std::fprintf(stderr, "furthest from a whole number: %.4f; D[0] %.1f D[1] %.2f D[32] %.1f D[64] %.1f D[255] %.1f D[256] %.1f D[257] %.1f D[511] %.2f\n", worst_off,
                 D[0] * scale * 65536, D[1] * scale * 65536, D[32] * scale * 65536, D[64] * scale * 65536, D[255] * scale * 65536, D[256] * scale * 65536, D[257] * scale * 65536, D[511] * scale * 65536);
}
