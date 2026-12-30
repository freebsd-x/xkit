// The sound mixer and the sample conversions: the numbers they must give, worked out here.
#include "xkit/media/mix.h"
#include <cstdio>
#include <random>
using namespace fbx::media;
static int bad = 0;
static void check(bool ok, const char* what) { if (!ok) { ++bad; std::printf("  wrong: %s\n", what); } }
static bool near(double a, double b, double by = 1e-6) { return std::fabs(a - b) <= by; }
int main() {
    using S = Speaker;
    const double h = 0.70710678118654752;
    // Stereo stays as it is, to the bit.
    { Mixer m(usualSpeakers(2), 2); std::vector<float> in = {0.25f, -0.5f, 1.0f, -1.0f}, out; m.mix(in, out); check(m.ok() && out == in, "stereo to stereo is unchanged"); }
    // One channel to both sides, as loud as it was; two to one, half of each.
    { Mixer m(usualSpeakers(1), 2); std::vector<float> out; m.mix(std::vector<float>{0.5f, -1.0f}, out); check(out == std::vector<float>({0.5f, 0.5f, -1.0f, -1.0f}), "mono to stereo"); }
    { Mixer m(usualSpeakers(2), 1); std::vector<float> out; m.mix(std::vector<float>{0.5f, 0.25f, 1.0f, 1.0f}, out); check(out.size() == 2 && near(out[0], 0.375) && near(out[1], 1.0), "stereo to mono"); }
    { Mixer m(usualSpeakers(1), 1); std::vector<float> out; m.mix(std::vector<float>{0.5f}, out); check(out.size() == 1 && near(out[0], 0.5), "mono to mono"); }
    // 5.1: each speaker alone, at full strength, by BS.775 scaled by 1 / (1 + 0.7071 + 0.7071).
    {
        Mixer m(usualSpeakers(6), 2);
        const double s = 1 / (1 + 2 * h), want[6][2] = {{s, 0}, {0, s}, {h * s, h * s}, {0, 0}, {h * s, 0}, {0, h * s}};
        for (int c = 0; c < 6; ++c) { std::vector<float> in(6, 0.0f), out; in[static_cast<size_t>(c)] = 1; m.mix(in, out); check(near(out[0], want[c][0]) && near(out[1], want[c][1]), "5.1 to stereo, a speaker alone"); }
        std::vector<float> all(6, 1.0f), out; m.mix(all, out); check(near(out[0], 1.0) && near(out[1], 1.0), "5.1 at full strength is full strength");
        Mixer one(usualSpeakers(6), 1); out.clear(); one.mix(all, out); check(out.size() == 1 && near(out[0], 1.0), "5.1 to mono at full strength");
    }
    // Every usual arrangement: nothing louder than full strength, left and right alike, the low channel left out.
    for (int n = 1; n <= 8; ++n) for (int to = 1; to <= 2; ++to) {
        const auto sp = usualSpeakers(n);
        Mixer m(sp, to);
        check(m.ok(), "a usual arrangement is taken");
        std::vector<float> all(static_cast<size_t>(n), 1.0f), out; m.mix(all, out);
        check(out.size() == static_cast<size_t>(to) && out[0] <= 1.000001f && out[0] > 0.3f && (to == 1 || near(out[0], out[1])), "full strength in, no more than full strength out, both sides alike");
        for (int c = 0; c < n; ++c) if (sp[static_cast<size_t>(c)] == S::Low) { std::vector<float> in(static_cast<size_t>(n), 0.0f), o; in[static_cast<size_t>(c)] = 1; m.mix(in, o); check(o[0] == 0, "the low channel isn't mixed in"); }
    }
    // Speakers nobody can place: not silence. Refusals.
    { std::vector<Speaker> odd(3, S::Other); Mixer m(odd, 2); std::vector<float> out; m.mix(std::vector<float>{0.3f, 0.3f, 0.3f}, out); check(m.ok() && near(out[0], 0.3) && near(out[1], 0.3), "unplaced speakers still sound"); }
    { Mixer a(usualSpeakers(2), 3), b(std::vector<Speaker>{}, 2), c(std::vector<Speaker>(65, S::FrontLeft), 2); std::vector<float> out; a.mix(std::vector<float>{1, 1}, out); check(!a.ok() && !b.ok() && !c.ok() && out.empty(), "what can't be mixed is refused"); }
    // Many frames: the same as one at a time.
    { std::mt19937 r(3); Mixer m(usualSpeakers(8), 2); std::vector<float> in(8 * 1000), whole, parts; for (float& v : in) v = static_cast<float>(r() % 2001) / 1000.0f - 1; m.mix(in, whole); for (size_t i = 0; i < 1000; ++i) m.mix(std::span<const float>(in.data() + i * 8, 8), parts); check(whole == parts && whole.size() == 2000, "in pieces as whole"); }

    // Samples: each kind's ends and middle; channels apart come out side by side.
    {
        std::vector<float> out;
        const uint8_t u8[3] = {0, 128, 255}; const uint8_t* p = u8; toFloat(&p, false, Samples::U8, 1, 3, out);
        check(near(out[0], -1) && near(out[1], 0) && near(out[2], 127.0 / 128), "8 bits");
        out.clear(); const int16_t s16[3] = {-32768, 0, 32767}; p = reinterpret_cast<const uint8_t*>(s16); toFloat(&p, false, Samples::S16, 1, 3, out);
        check(near(out[0], -1) && near(out[1], 0) && near(out[2], 32767.0 / 32768), "16 bits");
        out.clear(); const int32_t s32[3] = {INT32_MIN, 0, 1 << 30}; p = reinterpret_cast<const uint8_t*>(s32); toFloat(&p, false, Samples::S32, 1, 3, out);
        check(near(out[0], -1) && near(out[1], 0) && near(out[2], 0.5), "32 bits");
        out.clear(); const double f64[2] = {0.125, -0.75}; p = reinterpret_cast<const uint8_t*>(f64); toFloat(&p, false, Samples::F64, 2, 1, out);
        check(out == std::vector<float>({0.125f, -0.75f}), "64-bit fractions");
        out.assign(1, 9.0f); const float l[3] = {0.1f, 0.2f, 0.3f}, r[3] = {-0.1f, -0.2f, -0.3f}; const uint8_t* two[2] = {reinterpret_cast<const uint8_t*>(l), reinterpret_cast<const uint8_t*>(r)};
        toFloat(two, true, Samples::F32, 2, 3, out);
        check(out == std::vector<float>({9.0f, 0.1f, -0.1f, 0.2f, -0.2f, 0.3f, -0.3f}), "channels apart come out side by side, after what was there");
        out.clear(); const float side[4] = {0.5f, -0.5f, 0.25f, 1.0f}; p = reinterpret_cast<const uint8_t*>(side); toFloat(&p, false, Samples::F32, 2, 2, out);
        check(out == std::vector<float>({0.5f, -0.5f, 0.25f, 1.0f}), "fractions side by side are copied");
    }
    // To 16 bits: nearest, held within range, what isn't a number is silence; 16 bits through fractions and back are the same.
    {
        const float in[7] = {0.0f, 1.0f, -1.0f, 2.0f, -2.0f, std::nanf(""), 0.5f}; int16_t out[7]; toS16(in, out);
        check(out[0] == 0 && out[1] == 32767 && out[2] == -32768 && out[3] == 32767 && out[4] == -32768 && out[5] == 0 && out[6] == 16384, "to 16 bits");
        std::vector<int16_t> all(65536), back(65536); for (int i = 0; i < 65536; ++i) all[static_cast<size_t>(i)] = static_cast<int16_t>(i - 32768);
        std::vector<float> f; const uint8_t* p = reinterpret_cast<const uint8_t*>(all.data()); toFloat(&p, false, Samples::S16, 1, 65536, f); toS16(f, back.data());
        check(all == back, "every 16-bit number comes back as it was");
    }
    std::printf(bad ? "FAILED\n" : "all right\n");
    return bad ? 1 : 0;
}
