// Text on a canvas: the desktop's fonts drawn by FreeType into a coverage picture, which
// the painter then puts down like any other picture, in the text's colour.
#include "xkit/painter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SIZES_H

#include "xrender/font_manager.h"

namespace fbx::xkit {

namespace {

using fbx::xrender::FontFace;
using fbx::xrender::FontManager;
using fbx::xrender::FontWeight;

// A face at a size of its own for a while: whoever else uses the face keeps theirs.
struct Sized {
    FT_Face face = nullptr;
    FT_Size mine = nullptr, theirs = nullptr;
    Sized() = default;
    Sized(const Sized&) = delete;
    Sized& operator=(const Sized&) = delete;
    ~Sized() {
        if (mine) {
            FT_Activate_Size(theirs);
            FT_Done_Size(mine);
        }
    }
    bool use(FT_Face f, uint32_t pixels) {
        face = f;
        theirs = f->size;
        if (FT_New_Size(f, &mine) != 0) {
            mine = nullptr;
            return false;
        }
        FT_Activate_Size(mine);
        return FT_Set_Pixel_Sizes(f, 0, pixels) == 0;
    }
};

}  // namespace

std::optional<TextMask> textMask(std::string_view text, float size, uint16_t weight, float scale, bool render) {
    if (!(size > 0) || !(scale > 0)) return std::nullopt;
    const FontWeight w = weight >= 600 ? FontWeight::Bold : FontWeight::Regular;
    FontFace* primary = FontManager::getFace("", w);
    if (!primary || !primary->valid()) return std::nullopt;
    // What the desktop's font lacks: Korean and other CJK, our own icons, then signs.
    FontFace* others[3] = {nullptr, nullptr, nullptr};
    const std::string owned(text);
    if (FontManager::hasHangul(owned)) others[0] = FontManager::getHangulFace(w == FontWeight::Bold, false);
    if (!others[0]) others[0] = FontManager::getCjkFace(w == FontWeight::Bold, false);
    if (FontManager::hasIcons(text)) others[1] = FontManager::getIconFace(w);
    others[2] = FontManager::getLastResortFace();

    const uint32_t px = static_cast<uint32_t>(std::clamp(std::lround(size * scale), 1L, 1024L));
    Sized first, more[3];
    if (!first.use(primary->ft_face_, px)) return std::nullopt;
    bool have[3] = {false, false, false};
    for (int i = 0; i < 3; ++i) {
        if (!others[i] || !others[i]->valid() || others[i]->ft_face_ == primary->ft_face_) continue;
        bool again = false;
        for (int j = 0; j < i; ++j) again = again || (have[j] && more[j].face == others[i]->ft_face_);
        have[i] = !again && more[i].use(others[i]->ft_face_, px);
    }
    const float ascent = static_cast<float>(primary->ft_face_->size->metrics.ascender) / 64.0f;
    const float descent = static_cast<float>(-primary->ft_face_->size->metrics.descender) / 64.0f;

    struct Glyph {
        std::vector<uint8_t> coverage;
        int w = 0, h = 0, left = 0, top = 0;
        float pen = 0;
    };
    std::vector<Glyph> glyphs;
    float pen = 0;
    FT_UInt previous = 0;
    FT_Face previous_face = nullptr;
    for (size_t i = 0; i < text.size() && glyphs.size() < 4096;) {   // UTF-8 to code points
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        uint32_t cp = n == 1 ? c : c & (0x7F >> n);
        for (int k = 1; k < n && i + static_cast<size_t>(k) < text.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(text[i + static_cast<size_t>(k)]) & 0x3F);
        i += static_cast<size_t>(n);
        FT_Face face = first.face;
        FT_UInt index = FT_Get_Char_Index(face, cp);
        for (int j = 0; !index && j < 3; ++j) {
            if (!have[j]) continue;
            if (const FT_UInt other = FT_Get_Char_Index(more[j].face, cp)) face = more[j].face, index = other;
        }
        if (previous && face == previous_face && FT_HAS_KERNING(face)) {
            FT_Vector k;
            if (FT_Get_Kerning(face, previous, index, FT_KERNING_DEFAULT, &k) == 0) pen += static_cast<float>(k.x) / 64.0f;
        }
        if (FT_Load_Glyph(face, index, render ? FT_LOAD_RENDER : FT_LOAD_DEFAULT) != 0) continue;
        const FT_GlyphSlot slot = face->glyph;
        if (render && slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && slot->bitmap.width > 0) {
            Glyph g;
            g.w = static_cast<int>(slot->bitmap.width);
            g.h = static_cast<int>(slot->bitmap.rows);
            g.left = slot->bitmap_left;
            g.top = slot->bitmap_top;
            g.pen = pen;
            g.coverage.resize(static_cast<size_t>(g.w) * static_cast<size_t>(g.h));
            for (int row = 0; row < g.h; ++row)
                std::memcpy(&g.coverage[static_cast<size_t>(row) * static_cast<size_t>(g.w)],
                            slot->bitmap.buffer + static_cast<ptrdiff_t>(row) * slot->bitmap.pitch, static_cast<size_t>(g.w));
            glyphs.push_back(std::move(g));
        }
        pen += static_cast<float>(slot->advance.x) / 64.0f;
        previous = index;
        previous_face = face;
    }

    TextMask out;
    out.advance = pen / scale;
    out.ascent = ascent / scale;
    out.descent = descent / scale;
    if (!render) return out;
    raster::Raster& m = out.mask;
    m.width = static_cast<uint32_t>(std::clamp(std::ceil(pen) + 2, 1.0f, 8192.0f));
    m.height = static_cast<uint32_t>(std::clamp(std::ceil(ascent + descent) + 1, 1.0f, 2048.0f));
    m.rgba.assign(static_cast<size_t>(m.width) * m.height * 4, 0);
    for (size_t p = 0; p < m.rgba.size(); p += 4) m.rgba[p] = m.rgba[p + 1] = m.rgba[p + 2] = 255;
    for (const Glyph& g : glyphs) {
        const int ox = static_cast<int>(std::lround(g.pen)) + g.left, oy = static_cast<int>(std::lround(ascent)) - g.top;
        for (int row = 0; row < g.h; ++row) {
            const int y = oy + row;
            if (y < 0 || y >= static_cast<int>(m.height)) continue;
            for (int col = 0; col < g.w; ++col) {
                const int x = ox + col;
                if (x < 0 || x >= static_cast<int>(m.width)) continue;
                uint8_t& alpha = m.rgba[(static_cast<size_t>(y) * m.width + static_cast<size_t>(x)) * 4 + 3];
                alpha = std::max(alpha, g.coverage[static_cast<size_t>(row) * static_cast<size_t>(g.w) + static_cast<size_t>(col)]);
            }
        }
    }
    return out;
}

Painter::TextSize Painter::measureText(std::string_view text, float size, uint16_t weight) {
    const auto m = textMask(text, size, weight, 1.0f, false);
    return m ? TextSize{m->advance, m->ascent, m->descent} : TextSize{};
}

void Painter::drawText(std::string_view text, float x, float y, float size, Color color, uint16_t weight) {
    const State& st = states_.back();
    // Drawn at the pixels it will have, so it's as sharp as the widgets' text beside it.
    const float scale = std::clamp(st.ctm.scale(), 0.05f, 16.0f);
    const auto m = textMask(text, size, weight, scale, true);
    if (!m || m->mask.empty()) return;
    const raster::Color tint = toRaster({color.r, color.g, color.b, 1.0f});
    const raster::Matrix to = st.ctm.after(raster::Matrix::translate(x, y - m->ascent).after(raster::Matrix::scaling(1 / scale, 1 / scale)));
    if (!st.mask) {
        target().drawRaster(m->mask, to, color.a, &tint);
        return;
    }
    raster::Canvas drawn(canvas_.width(), canvas_.height());
    drawn.drawRaster(m->mask, to, color.a, &tint);
    target().composite(drawn, 1.0f, st.mask.get());
}

}  // namespace fbx::xkit
