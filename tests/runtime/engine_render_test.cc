// Engine rasterisation runtime test — the "true pixel" end of xkit rendering.
//
// widget_render_test asserts the DRAW COMMANDS a widget emits; this test drives
// those commands through the real VulkanEngine (render pass → solid pipeline →
// render_target_) and reads the resulting PIXELS back to the CPU. That closes the
// last gap in the widget path: command generation *and* GPU rasterisation.
//
// Skips automatically when Vulkan is unavailable (init() returns false), so it is
// safe in headless CI without a GPU. The render target is BGRA8, so a pixel read
// as uint32_t is 0xAARRGGBB on little-endian.

#include "xkit/engine.h"
#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include <gtest/gtest.h>
#include "xrender/display_list.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace fbx::xkit;

namespace {
constexpr uint32_t kW = 64, kH = 64;

// Channel extractors for a BGRA8 pixel packed as 0xAARRGGBB.
uint8_t R(uint32_t p) { return (p >> 16) & 0xFF; }
uint8_t G(uint32_t p) { return (p >> 8)  & 0xFF; }
uint8_t B(uint32_t p) { return  p        & 0xFF; }

// Build a full-viewport ContainerWidget of a colour, paint it through the engine,
// and read the pixels back. Returns empty on Vulkan-unavailable.
std::vector<uint32_t> renderSolid(VulkanEngine& eng, Color c) {
    auto box = std::make_shared<ContainerWidget>();
    box->setFixedSize((float)kW, (float)kH);
    box->setBackgroundColor(c);
    auto el = box->createElement();
    el->mount(nullptr);
    auto node = el->getRenderNode();
    (void)node->layout(Constraints{0, (float)kW, 0, (float)kH});
    eng.paint(node);
    return eng.readbackPixels(kW, kH);
}

uint32_t center(const std::vector<uint32_t>& buf) { return buf[(kH / 2) * kW + (kW / 2)]; }

// A pixel is "white" when all three channels are clearly bright (glyph core over
// the dark clear colour). The clear colour is (13,13,26), so this never matches
// background — only actually-drawn light pixels.
bool isWhite(uint32_t p) { return R(p) > 128 && G(p) > 128 && B(p) > 128; }

// Paint a TextWidget into the target and read the pixels back.
std::vector<uint32_t> renderText(VulkanEngine& eng, const std::string& s, Color c, float size) {
    auto t = std::make_shared<TextWidget>(s, size);
    t->setColor(c);
    auto el = t->createElement();
    el->mount(nullptr);
    auto node = el->getRenderNode();
    (void)node->layout(Constraints{0, (float)kW, 0, (float)kH});
    eng.paint(node);
    return eng.readbackPixels(kW, kH);
}

int countWhite(const std::vector<uint32_t>& buf) {
    int n = 0; for (uint32_t p : buf) if (isWhite(p)) ++n; return n;
}

// Build a WxH texture filled with one BGRA colour (the engine uploads image
// buffers as B8G8R8A8_UNORM, so bytes are B,G,R,A in memory).
std::vector<uint8_t> solidTexture(uint32_t w, uint32_t h,
                                  uint8_t b, uint8_t g, uint8_t r, uint8_t a) {
    std::vector<uint8_t> v(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
        v[i*4+0] = b; v[i*4+1] = g; v[i*4+2] = r; v[i*4+3] = a;
    }
    return v;
}

// Paint an ImageWidget (raw pixel path) stretched across the full target.
std::vector<uint32_t> renderImage(VulkanEngine& eng, std::vector<uint8_t> tex,
                                  uint32_t iw, uint32_t ih) {
    auto img = std::make_shared<ImageWidget>(std::move(tex), iw, ih);
    img->setFixedSize((float)kW, (float)kH);   // stretch the texture over the viewport
    auto el = img->createElement();
    el->mount(nullptr);
    auto node = el->getRenderNode();
    (void)node->layout(Constraints{0, (float)kW, 0, (float)kH});
    eng.paint(node);
    return eng.readbackPixels(kW, kH);
}
}  // namespace

class EngineRenderTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (!eng_.init(kW, kH))
            GTEST_SKIP() << "Hardware skip: Vulkan engine failed to init (no GPU?).";
    }
    VulkanEngine eng_;
};

// A green full-viewport container must rasterise to actual green pixels.
TEST_F(EngineRenderTest, GreenContainerRastersToGreenPixels) {
    auto buf = renderSolid(eng_, Color{0.0f, 1.0f, 0.0f, 1.0f});
    ASSERT_EQ(buf.size(), kW * kH);
    uint32_t c = center(buf);
    EXPECT_GT(G(c), 200) << "green channel should dominate; pixel=" << std::hex << c;
    EXPECT_LT(R(c), 80)  << "red channel should be low; pixel="   << std::hex << c;
    EXPECT_LT(B(c), 80)  << "blue channel should be low; pixel="  << std::hex << c;
}

// The colour actually flows through to pixels: a red frame differs from a green
// frame (rules out a constant clear-colour readback).
TEST_F(EngineRenderTest, DistinctColoursProduceDistinctPixels) {
    auto green = renderSolid(eng_, Color{0.0f, 1.0f, 0.0f, 1.0f});
    auto red   = renderSolid(eng_, Color{1.0f, 0.0f, 0.0f, 1.0f});
    ASSERT_EQ(green.size(), kW * kH);
    ASSERT_EQ(red.size(),   kW * kH);
    uint32_t rc = center(red);
    EXPECT_GT(R(rc), 200) << "red frame centre should be red; pixel=" << std::hex << rc;
    EXPECT_LT(G(rc), 80);
    EXPECT_NE(center(green), center(red))
        << "distinct widget colours must yield distinct pixels";
}

// A 32×32 container at the top-left leaves the rest of the viewport on the dark
// clear colour — proving position/extent are honoured, not a full-screen fill.
TEST_F(EngineRenderTest, PartialContainerLeavesClearBackground) {
    auto box = std::make_shared<ContainerWidget>();
    box->setFixedSize(32.0f, 32.0f);
    box->setBackgroundColor(Color{0.0f, 1.0f, 0.0f, 1.0f});   // green
    auto el = box->createElement();
    el->mount(nullptr);
    auto node = el->getRenderNode();
    (void)node->layout(Constraints{0, (float)kW, 0, (float)kH});
    eng_.paint(node);
    auto buf = eng_.readbackPixels(kW, kH);
    ASSERT_EQ(buf.size(), kW * kH);

    uint32_t inside  = buf[8 * kW + 8];    // (8,8) — inside the 32×32 box
    uint32_t outside = buf[56 * kW + 56];  // (56,56) — far corner, background
    EXPECT_GT(G(inside), 200) << "inside box should be green";
    EXPECT_LT(G(outside), 120) << "outside box should be the dark clear colour, not green";
    EXPECT_NE(inside, outside) << "box interior must differ from background";
}

// ── Text pipeline ──────────────────────────────────────────────────────────────
// These drive the glyph path (text_pipeline_ sampling the font atlas) rather than
// the solid pipeline. They rely on a system font being present; if the atlas
// failed to build the engine falls back to solid colour blocks, in which case the
// white/colour assertions still hold but the "has gaps" test below would flag it.

// White text lights up white pixels; empty text draws nothing over the clear bg.
TEST_F(EngineRenderTest, WhiteTextProducesWhitePixels) {
    auto text  = renderText(eng_, "Hi", Color{1.0f, 1.0f, 1.0f, 1.0f}, 32.0f);
    auto empty = renderText(eng_, "",   Color{1.0f, 1.0f, 1.0f, 1.0f}, 32.0f);
    ASSERT_EQ(text.size(),  kW * kH);
    ASSERT_EQ(empty.size(), kW * kH);
    EXPECT_GT(countWhite(text), 20) << "white text should light up many pixels";
    EXPECT_EQ(countWhite(empty), 0) << "empty string must not draw over the clear bg";
    EXPECT_GT(countWhite(text), countWhite(empty))
        << "the lit pixels must come from the text, not the background";
}

// The text colour flows through the glyph pipeline's push constant: red text
// produces red pixels and never white ones.
TEST_F(EngineRenderTest, TextColourIsHonoured) {
    auto buf = renderText(eng_, "Hi", Color{1.0f, 0.0f, 0.0f, 1.0f}, 32.0f);
    ASSERT_EQ(buf.size(), kW * kH);
    int red = 0, white = 0;
    for (uint32_t p : buf) {
        if (R(p) > 128 && G(p) < 100 && B(p) < 100) ++red;
        if (isWhite(p)) ++white;
    }
    EXPECT_GT(red, 20)   << "red text should light up red pixels";
    EXPECT_EQ(white, 0)  << "red text must not produce white pixels";
}

// Shaped glyphs have interior gaps — proving this is the glyph pipeline and not a
// solid fill. "H H" forces a wide space; on the row with the most text pixels
// there must be dark background between the first and last lit column.
TEST_F(EngineRenderTest, ShapedGlyphsHaveInternalGaps) {
    auto buf = renderText(eng_, "H H", Color{1.0f, 1.0f, 1.0f, 1.0f}, 28.0f);
    ASSERT_EQ(buf.size(), kW * kH);

    // Row with the most white pixels — the text's main horizontal band.
    uint32_t best_row = 0; int best_count = 0;
    for (uint32_t y = 0; y < kH; ++y) {
        int c = 0;
        for (uint32_t x = 0; x < kW; ++x) if (isWhite(buf[y * kW + x])) ++c;
        if (c > best_count) { best_count = c; best_row = y; }
    }
    ASSERT_GE(best_count, 2) << "expected a row with several text pixels";

    int first = -1, last = -1;
    for (uint32_t x = 0; x < kW; ++x)
        if (isWhite(buf[best_row * kW + x])) { if (first < 0) first = (int)x; last = (int)x; }
    ASSERT_GE(last - first, 2) << "text should span several columns";

    int dark_between = 0;
    for (int x = first + 1; x < last; ++x)
        if (!isWhite(buf[best_row * kW + x])) ++dark_between;
    EXPECT_GT(dark_between, 0)
        << "shaped glyphs must leave gaps between marks (not a solid block)";
}

// Glyphs from the last-resort fallback face (← → ↻ aren't in the UI font)
// render, and adding them to the atlas doesn't damage glyphs already there or
// added after: a "+" keeps both strokes (it once lost its vertical one).
TEST_F(EngineRenderTest, FallbackGlyphsRenderAndKeepOthersIntact) {
    auto arrows = renderText(eng_, "\u2190\u2192\u21BB", Color{1.0f, 1.0f, 1.0f, 1.0f}, 32.0f);
    ASSERT_EQ(arrows.size(), kW * kH);
    EXPECT_GT(countWhite(arrows), 20) << "fallback glyphs (arrows) should draw";

    auto plus = renderText(eng_, "+", Color{1.0f, 1.0f, 1.0f, 1.0f}, 48.0f);
    int min_x = kW, max_x = -1, min_y = kH, max_y = -1;
    for (uint32_t y = 0; y < kH; ++y)
        for (uint32_t x = 0; x < kW; ++x)
            if (isWhite(plus[y * kW + x])) {
                min_x = std::min<int>(min_x, x); max_x = std::max<int>(max_x, x);
                min_y = std::min<int>(min_y, y); max_y = std::max<int>(max_y, y);
            }
    ASSERT_GE(max_x, 0) << "the plus sign should draw";
    const int w = max_x - min_x + 1, h = max_y - min_y + 1;
    EXPECT_GT(h, w / 2) << "a '+' is about as tall as it is wide (got " << w << "x" << h << ")";
}

// ── Image / texture pipeline ─────────────────────────────────────────────────────
// Drives image_pipeline_ (a sampled texture uploaded via getOrCreateImageDescriptor).
// Uses green/black texels, which are unaffected by any R/B channel swap, so the
// assertions hold regardless of the exact upload byte order.

// A solid-green texture stretched over the viewport rasterises to green pixels.
TEST_F(EngineRenderTest, SolidImageRastersToItsColour) {
    auto buf = renderImage(eng_, solidTexture(8, 8, 0, 255, 0, 255), 8, 8); // green
    ASSERT_EQ(buf.size(), kW * kH);
    uint32_t c = center(buf);
    // Green (G>200) over the dark clear colour (G~13) already proves the texture
    // reached the framebuffer; the image fills the whole viewport so there is no
    // background pixel left to compare against.
    EXPECT_GT(G(c), 200) << "image centre should be green; pixel=" << std::hex << c;
    EXPECT_LT(R(c), 80)  << "red channel should be low; pixel="   << std::hex << c;
    EXPECT_LT(B(c), 80)  << "blue channel should be low; pixel="  << std::hex << c;
}

// A two-region texture (top green, bottom black) proves UV sampling maps texels
// to screen positions — a solid fill would make top and bottom identical.
TEST_F(EngineRenderTest, ImageSamplesSpatially) {
    constexpr uint32_t iw = 8, ih = 8;
    auto tex = solidTexture(iw, ih, 0, 0, 0, 255);   // start all black
    for (uint32_t y = 0; y < ih / 2; ++y)            // top half → green
        for (uint32_t x = 0; x < iw; ++x) {
            size_t i = (static_cast<size_t>(y) * iw + x) * 4;
            tex[i+1] = 255;                            // G
        }
    auto buf = renderImage(eng_, std::move(tex), iw, ih);
    ASSERT_EQ(buf.size(), kW * kH);

    uint32_t top    = buf[8  * kW + kW / 2];   // (32, 8)  — green region
    uint32_t bottom = buf[56 * kW + kW / 2];   // (32, 56) — black region
    EXPECT_GT(G(top), 200)   << "top of image should sample the green texels";
    EXPECT_LT(G(bottom), 80) << "bottom of image should sample the black texels";
    EXPECT_NE(top, bottom)   << "distinct texture regions must map to distinct pixels";
}

// Drawing only what changed: the same pixels as drawing it all, whatever changes, and
// nothing outside what paint() said had changed. (On a GPU both engines draw it all.)
namespace {
struct Doodle {
    fbx::shared::CommandType type{};
    fbx::shared::RectData rect{};
    fbx::shared::ImageData image{};
    fbx::shared::ScissorData clip{};
    bool clipped{false};
    std::string text;
    float size{16};
};

class DoodleNode : public RenderNode {
public:
    std::vector<Doodle> doodles;
    Size performLayout(const Constraints& c) noexcept override { return {c.max_width_, c.max_height_}; }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset) noexcept override {
        const auto put = [&](fbx::shared::CommandType t, const void* p, size_t n) {
            (void)dl.addCommand(t, {static_cast<const uint8_t*>(p), n});
        };
        for (const Doodle& d : doodles) {
            if (d.clipped) put(fbx::shared::CommandType::SetScissor, &d.clip, sizeof d.clip);
            if (d.type == fbx::shared::CommandType::DrawRect) put(d.type, &d.rect, sizeof d.rect);
            if (d.type == fbx::shared::CommandType::DrawImage) put(d.type, &d.image, sizeof d.image);
            if (d.type == fbx::shared::CommandType::DrawText) {
                fbx::shared::TextData td{};
                td.x_ = d.rect.x_; td.y_ = d.rect.y_; td.font_size_ = d.size;
                td.r_ = d.rect.r_; td.g_ = d.rect.g_; td.b_ = d.rect.b_; td.a_ = 1.0f;
                td.string_length_ = static_cast<uint32_t>(d.text.size());
                td.font_weight_ = d.size > 20 ? 700 : 400;
                std::vector<uint8_t> bytes(sizeof td + d.text.size());
                std::memcpy(bytes.data(), &td, sizeof td);
                std::memcpy(bytes.data() + sizeof td, d.text.data(), d.text.size());
                put(d.type, bytes.data(), bytes.size());
            }
            if (d.clipped) put(fbx::shared::CommandType::ResetScissor, nullptr, 0);
        }
    }
};
}  // namespace

TEST(EnginePartialRedraw, SamePixelsAsDrawingItAll) {
    constexpr int W = 480, H = 360;
    VulkanEngine part, all;
    part.window_w_ = all.window_w_ = W;
    part.window_h_ = all.window_h_ = H;
    if (!part.init(W, H) || !all.init(W, H)) GTEST_SKIP() << "no Vulkan";
    all.setWholeFrames(true);
    all.setPlainPictures(false);   // (and mixed in or not, a picture is the same)
    std::mt19937 rng(7);
    const auto num = [&](int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng); };
    std::vector<std::vector<uint8_t>> pictures;
    for (int i = 0; i < 3; ++i) pictures.push_back(solidTexture(16, 16, uint8_t(80 * i), 200, uint8_t(255 - 80 * i), i ? 255 : 120));
    // A big picture whose pixels change, each time under a new id, the last one's retired
    // (a canvas); opaque or not.
    std::vector<uint8_t> canvas;
    uint32_t canvas_id = 0;
    const auto drawCanvas = [&] {
        if (canvas_id) retireImageId(canvas_id);
        canvas_id = nextImageId() + 5000;   // (not the pictures')
        canvas = solidTexture(32, 32, uint8_t(num(0, 255)), uint8_t(num(0, 255)), uint8_t(num(0, 255)), 255);
        if (num(0, 2) == 0) canvas[num(0, 32 * 32 - 1) * 4 + 3] = 100;
    };
    drawCanvas();
    const auto make = [&] {
        Doodle d;
        const int kind = num(0, 4);
        d.rect.x_ = num(-30, W) + num(0, 3) * 0.25f; d.rect.y_ = num(-30, H) + num(0, 3) * 0.25f;
        d.rect.width_ = num(1, 90); d.rect.height_ = num(1, 60);
        d.rect.r_ = num(0, 10) / 10.0f; d.rect.g_ = num(0, 10) / 10.0f; d.rect.b_ = num(0, 10) / 10.0f; d.rect.a_ = num(3, 10) / 10.0f;
        d.clipped = num(0, 3) == 0;
        d.clip = {num(0, W) * 1.0f, num(0, H) * 1.0f, num(10, 120) + 0.5f, num(10, 90) + 0.4f};
        if (kind <= 1) {
            d.type = fbx::shared::CommandType::DrawRect;
            if (num(0, 1)) { d.rect.border_radius_ = num(0, 12); d.rect.shadow_blur_ = num(0, 10); d.rect.shadow_alpha_ = 0.5f; }
        } else if (kind == 2) {
            d.type = fbx::shared::CommandType::DrawImage;
            const int p = num(0, 2);
            d.image.x_ = d.rect.x_; d.image.y_ = d.rect.y_; d.image.width_ = d.rect.width_; d.image.height_ = d.rect.height_;
            d.image.texture_id_ = 900 + p; d.image.pixel_ptr_ = pictures[p].data(); d.image.pixel_width_ = d.image.pixel_height_ = 16;
        } else if (kind == 4) {   // something that hides what's under it
            const float part = num(0, 1) * 0.5f, x = num(-5, 60) + part, y = num(-5, 40) + part;
            const float w = num(300, W), h = num(230, H);
            if (num(0, 1)) {
                d.type = fbx::shared::CommandType::DrawRect;
                d.rect.x_ = x; d.rect.y_ = y; d.rect.width_ = w; d.rect.height_ = h; d.rect.a_ = num(0, 3) ? 1.0f : 0.6f;
                if (num(0, 3) == 0) d.rect.border_radius_ = 20;
            } else {
                d.type = fbx::shared::CommandType::DrawImage;
                d.image.x_ = x; d.image.y_ = y; d.image.width_ = w; d.image.height_ = h;
                d.image.texture_id_ = 1; d.image.pixel_width_ = d.image.pixel_height_ = 32;
                d.image.opacity_ = num(0, 3) ? 1.0f : 0.5f;
            }
            if (num(0, 2)) d.clipped = false;
        } else {
            d.type = fbx::shared::CommandType::DrawText;
            const char* words[] = {"Hello", "gjpqy", "clock 12:34", "\xED\x95\x9C\xEA\xB8\x80", "A", "wide text here"};
            d.text = words[num(0, 5)];
            d.size = num(9, 34);
        }
        return d;
    };
    auto node = std::make_shared<DoodleNode>();
    (void)node->layout(Constraints{0, W, 0, H});
    for (int i = 0; i < 25; ++i) node->doodles.push_back(make());
    std::vector<uint32_t> before;
    int partial = 0;
    for (int step = 0; step < 400; ++step) {
        auto& ds = node->doodles;
        for (int n = num(1, 2); n > 0; --n) switch (num(0, 5)) {
            case 0: ds.insert(ds.begin() + num(0, (int)ds.size()), make()); break;
            case 1: if (ds.size() > 5) ds.erase(ds.begin() + num(0, (int)ds.size() - 1)); break;
            case 2: ds[num(0, (int)ds.size() - 1)].rect.x_ += 3; break;
            case 3: ds[num(0, (int)ds.size() - 1)].clipped ^= true; break;
            default: ds[num(0, (int)ds.size() - 1)] = make(); break;
        }
        if (step % 100 == 99) { std::shuffle(ds.begin(), ds.end(), rng); }
        if (num(0, 2) == 0) drawCanvas();
        for (Doodle& d : ds)
            if (d.type == fbx::shared::CommandType::DrawImage && d.image.pixel_width_ == 32) { d.image.texture_id_ = canvas_id; d.image.pixel_ptr_ = canvas.data(); }
        auto r = part.paint(node);
        (void)all.paint(node);
        const auto got = part.readbackPixels(W, H), want = all.readbackPixels(W, H);
        ASSERT_EQ(got.size(), size_t(W * H));
        for (int i = 0; i < W * H; ++i)
            ASSERT_EQ(got[i], want[i]) << "step " << step << " at " << i % W << "," << i / W;
        const bool told = r.exportDmabuf().isValid();
        partial += told && r.damage_width_ * r.damage_height_ < W * H;
        if (!before.empty())
            for (int i = 0; i < W * H; ++i) {
                const float x = i % W, y = i / W;
                const bool in = told && x >= r.damage_x_ && y >= r.damage_y_ && x < r.damage_x_ + r.damage_width_ && y < r.damage_y_ + r.damage_height_;
                if (!in) ASSERT_EQ(got[i], before[i]) << "step " << step << ": changed and not said, at " << x << "," << y;
            }
        before = got;
    }
    std::cout << partial << " of 400 frames were partial\n";
}

// A list scrolled: what the frame before drew is moved, and the rest drawn; the pixels are
// those of drawing it all.
TEST(EnginePartialRedraw, ScrolledSamePixelsAsDrawingItAll) {
    constexpr int W = 480, H = 360, kLines = 60, kPitch = 18;
    VulkanEngine part, all;
    part.window_w_ = all.window_w_ = W;
    part.window_h_ = all.window_h_ = H;
    if (!part.init(W, H) || !all.init(W, H)) GTEST_SKIP() << "no Vulkan";
    all.setWholeFrames(true);
    all.setPlainPictures(false);   // (and mixed in or not, a picture is the same)
    std::mt19937 rng(11);
    const auto num = [&](int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng); };
    const fbx::shared::ScissorData view{40, 50, 380, 250};
    std::vector<std::string> lines;
    for (int i = 0; i < kLines; ++i) lines.push_back("line " + std::to_string(i) + (i % 3 ? " gjpqy \xED\x95\x9C\xEA\xB8\x80" : " Hello, wide text here"));
    float scroll = 0;
    int chosen = 4, header = 0;
    bool only_shown = true, page_behind = true, picture_behind = false;
    const std::vector<uint8_t> picture = solidTexture(16, 16, 40, 90, 200, 255);
    auto node = std::make_shared<DoodleNode>();
    (void)node->layout(Constraints{0, W, 0, H});
    const auto build = [&] {
        auto& ds = node->doodles;
        ds.clear();
        const auto rect = [&](float x, float y, float w, float h, float r, float g, float b, float a, bool clipped, float radius = 0) {
            Doodle d;
            d.type = fbx::shared::CommandType::DrawRect;
            d.rect = {x, y, w, h, r, g, b, a, radius, 0, 0};
            d.clipped = clipped; d.clip = view;
            ds.push_back(d);
        };
        const auto text = [&](float x, float y, const std::string& t, float size, bool clipped) {
            Doodle d;
            d.type = fbx::shared::CommandType::DrawText;
            d.rect.x_ = x; d.rect.y_ = y; d.rect.r_ = 0.9f; d.rect.g_ = 0.9f; d.rect.b_ = 0.8f;
            d.text = t; d.size = size; d.clipped = clipped; d.clip = view;
            ds.push_back(d);
        };
        rect(0, 0, W, H, 0.1f, 0.1f, 0.15f, 1, false);                                     // the window's
        text(44.5f, 12.25f, "Header " + std::to_string(header), 22, false);
        if (picture_behind) {   // (not one colour: nothing over it can be moved)
            Doodle d;
            d.type = fbx::shared::CommandType::DrawImage;
            d.image.x_ = 30; d.image.y_ = 40; d.image.width_ = 400; d.image.height_ = 270;
            d.image.texture_id_ = 950; d.image.pixel_ptr_ = picture.data(); d.image.pixel_width_ = d.image.pixel_height_ = 16; d.image.opacity_ = 0.5f;
            ds.push_back(d);
        }
        if (page_behind) rect(40, 50 - scroll, 380, kLines * kPitch, 0.15f, 0.16f, 0.22f, 0.9f, true);   // the page's, moving
        for (int i = 0; i < kLines; ++i) {
            const float y = 50 + i * kPitch - scroll + 0.3f;
            if (only_shown && (y + kPitch < 50 || y > 300)) continue;
            if (i == chosen) rect(40, y, 380, kPitch, 0.2f, 0.4f, 0.8f, 0.6f, true, 4);
            if (i % 7 == 0) rect(300, y + 3, 60, 10, 0.8f, 0.3f, 0.2f, 0.7f, true, 5);
            text(48.25f, y, lines[i], i % 5 == 0 ? 15 : 12, true);
        }
        rect(410, 54 + scroll * 0.2f, 6, 40, 0.5f, 0.5f, 0.5f, 0.45f, false, 3);          // the bar: over it, and it stays
        text(60, 320, "Status " + std::to_string(static_cast<int>(scroll)), 12, false);
    };
    const float most = kLines * kPitch - 250;
    for (int step = 0; step < 300; ++step) {
        switch (num(0, 11)) {
            case 0: break;                                                  // (nothing moves)
            case 1: scroll += 0.5f; break;                                  // (half a pixel isn't a move)
            case 2: lines[num(0, kLines - 1)] += "!"; scroll += num(-10, 10) * 2; break;
            case 3: chosen = num(0, kLines - 1); scroll += num(-9, 9); break;   // (an odd number of rows isn't moved)
            case 4: ++header; scroll += num(1, 15) * 2; break;
            case 5: only_shown ^= true; scroll += num(-12, 12); break;
            case 6: page_behind ^= true; scroll += num(-12, 12); break;
            case 7: scroll += num(-300, 300); break;                        // (further than it's high)
            case 8: if (num(0, 3) == 0) picture_behind ^= true; scroll += num(-12, 12); break;
            default: scroll += num(-20, 20) * 2; break;
        }
        scroll = std::clamp(scroll, 0.0f, most);
        build();
        (void)part.paint(node);
        (void)all.paint(node);
        const auto got = part.readbackPixels(W, H), want = all.readbackPixels(W, H);
        ASSERT_EQ(got.size(), size_t(W * H));
        // To the last bit or two: what's moved was drawn some rows from here.
        for (int i = 0; i < W * H; ++i) {
            if (got[i] == want[i]) continue;
            for (int c = 0; c < 32; c += 8)
                ASSERT_LE(std::abs(static_cast<int>((got[i] >> c) & 255) - static_cast<int>((want[i] >> c) & 255)), 3)
                    << "step " << step << " at " << i % W << "," << i / W << " scroll " << scroll;
        }
    }
    std::cout << part.movedFrames() << " of 300 frames were moved\n";
    // (A graphics card draws every frame whole: nothing is moved there.)
    if (part.drawnByCpu()) EXPECT_GT(part.movedFrames(), 100u);
    else EXPECT_EQ(part.movedFrames(), 0u);
    EXPECT_EQ(all.movedFrames(), 0u);
}
