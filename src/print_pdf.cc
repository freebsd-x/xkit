#include "xkit/print_pdf.h"
#include "xkit/translator.h"
#include "xrender/font_atlas.h"
#include "xrender/font_manager.h"
#include "xrender/text_shaper.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <tuple>
#include <string_view>
#include <zlib.h>
#include FT_OUTLINE_H

namespace fbx::xkit {

using xrender::FontFace;
using xrender::FontManager;
using xrender::GlyphCache;

namespace {

constexpr double kUnits = 64.0 * GlyphCache::kRefSize;   // a glyph's, to the em
constexpr int    kPerFont = 255;                         // glyphs to one PDF font
constexpr size_t kMaxPages = 5000;

std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.3f", v);
    std::string s = b;
    for (char& c : s) if (c == ',') c = '.';       // (some locales')
    s.erase(s.find_last_not_of('0') + 1);
    if (s.ends_with('.')) s.pop_back();
    return s == "-0" ? "0" : s;
}

std::string hex(unsigned v, int digits) {
    char b[16];
    std::snprintf(b, sizeof(b), "%0*X", digits, v);
    return b;
}

std::string deflated(std::string_view in, int level) {
    uLongf n = compressBound(in.size());
    std::string out(n, '\0');
    if (compress2(reinterpret_cast<Bytef*>(out.data()), &n, reinterpret_cast<const Bytef*>(in.data()), in.size(), level) != Z_OK)
        return {};
    out.resize(n);
    return out;
}

// The character at `i`, which moves past it. What isn't UTF-8 is U+FFFD, a byte at a time.
char32_t nextChar(std::string_view s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) return c;
    const int more = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : 0;
    if (more == 0 || c >= 0xF5 || i + static_cast<size_t>(more) > s.size()) return 0xFFFD;
    char32_t v = c & (0x3F >> more);
    for (int k = 0; k < more; ++k) {
        const unsigned char d = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
        if ((d & 0xC0) != 0x80) return 0xFFFD;
        v = v << 6 | (d & 0x3F);
    }
    i += static_cast<size_t>(more);
    return v;
}

std::string utf16Hex(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const char32_t c = nextChar(s, i);
        if (c >= 0x10000) out += hex(0xD800 + ((c - 0x10000) >> 10), 4) + hex(0xDC00 + ((c - 0x10000) & 0x3FF), 4);
        else              out += hex(c, 4);
    }
    return out;
}

// Only what's UTF-8, and no control characters: the shaper, and a PDF's reader, get this.
std::string cleaned(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const size_t at = i;
        const char32_t c = nextChar(s, i);
        if (c == 0xFFFD && i - at == 1) out += "\xEF\xBF\xBD";
        else if (c >= 0x20 && c != 0x7F && !(c >= 0x80 && c < 0xA0)) out += s.substr(at, i - at);
    }
    return out;
}

std::vector<xrender::ShapedGlyph> shape(const std::string& s, FontFace* face, int korean) {
    FontFace* emoji = FontManager::getEmojiFace();
    return xrender::TextShaper::getInstance().shapeText(s, face->hb_font_, face->face_id_, emoji ? emoji->hb_font_ : nullptr,
                                                        emoji ? emoji->face_id_ : 0, korean);
}

struct Path {
    std::string out;
    FT_Vector at{};
    void point(double x, double y) { out += num(x) + " " + num(y) + " "; }
};

// A glyph's outline as PDF drawing; nothing for one that has none (a space, a picture).
std::string outlineOf(FT_GlyphSlot slot, FT_BBox& box) {
    Path p;
    bool open = false;
    struct Ctx { Path* p; bool* open; } ctx{&p, &open};
    FT_Outline_Funcs f{};
    f.move_to = [](const FT_Vector* to, void* u) {
        auto& c = *static_cast<Ctx*>(u);
        if (*c.open) c.p->out += "h ";
        *c.open = true;
        c.p->point(to->x, to->y); c.p->out += "m\n"; c.p->at = *to;
        return 0;
    };
    f.line_to = [](const FT_Vector* to, void* u) {
        auto& p = *static_cast<Ctx*>(u)->p;
        p.point(to->x, to->y); p.out += "l\n"; p.at = *to;
        return 0;
    };
    f.conic_to = [](const FT_Vector* c, const FT_Vector* to, void* u) {   // (PDF has cubic curves only)
        auto& p = *static_cast<Ctx*>(u)->p;
        p.point(p.at.x + 2.0 / 3 * (c->x - p.at.x), p.at.y + 2.0 / 3 * (c->y - p.at.y));
        p.point(to->x + 2.0 / 3 * (c->x - to->x), to->y + 2.0 / 3 * (c->y - to->y));
        p.point(to->x, to->y); p.out += "c\n"; p.at = *to;
        return 0;
    };
    f.cubic_to = [](const FT_Vector* a, const FT_Vector* b, const FT_Vector* to, void* u) {
        auto& p = *static_cast<Ctx*>(u)->p;
        p.point(a->x, a->y); p.point(b->x, b->y); p.point(to->x, to->y); p.out += "c\n"; p.at = *to;
        return 0;
    };
    box = {};
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE || slot->outline.n_points == 0) return {};
    if (FT_Outline_Decompose(&slot->outline, &f, &ctx) != 0 || p.out.empty()) return {};
    FT_Outline_Get_CBox(&slot->outline, &box);
    return p.out + ((slot->outline.flags & FT_OUTLINE_EVEN_ODD_FILL) ? "h f*\n" : "h f\n");
}

}  // namespace

PaperSize paperSize(Paper paper) noexcept {
    switch (paper) {
        case Paper::Letter: return {612, 792};
        case Paper::Legal:  return {612, 1008};
        case Paper::A3:     return {841.89f, 1190.55f};
        case Paper::A4:     break;
    }
    return {595.28f, 841.89f};
}

// Every glyph used is drawn once, in a font of the PDF's own (Type 3: each glyph a small
// drawing), which says too what text it stands for.
struct PdfWriter::Impl {
    struct Glyph { FontFace* face; uint32_t id; double advance; std::string says; };
    struct Page { float w, h; std::string body; };
    struct Image { uint32_t w, h; std::string rgb; };   // rgb: deflated

    std::vector<Page> pages;
    std::vector<Glyph> glyphs;                          // number n is in font n / kPerFont
    // (face, glyph, and for the font's missing glyph, 0, its text) → its number: every
    // character a font has no glyph for is drawn as that one, but each must still say
    // what it stands for, or "메모" without a Korean font comes back as "메메".
    std::map<std::tuple<uint32_t, uint32_t, std::string>, int> known;
    std::vector<Image> images;

    int glyph(FontFace* primary, const xrender::ShapedGlyph& g, const std::string& says) {
        auto [it, added] = known.try_emplace({g.face_id_, g.glyph_index_, g.glyph_index_ == 0 ? says : std::string()},
                                             static_cast<int>(glyphs.size()));
        if (added) {
            FontFace* face = FontManager::faceForId(g.face_id_, primary);
            glyphs.push_back({face, g.glyph_index_, g.x_advance_ * 64.0, says});
        } else if (glyphs[static_cast<size_t>(it->second)].says.empty()) {
            glyphs[static_cast<size_t>(it->second)].says = says;
        }
        return it->second;
    }

    // With PNG's "up" prediction: a photo is much smaller for it.
    int addImage(const uint8_t* rgba, uint32_t w, uint32_t h, size_t stride, bool bgra_premultiplied) {
        std::string raw;
        raw.reserve((size_t{w} * 3 + 1) * h);
        std::vector<uint8_t> before(size_t{w} * 3), row(size_t{w} * 3);
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* p = rgba + y * stride;
            for (uint32_t x = 0; x < w; ++x, p += 4)
                for (int c = 0; c < 3; ++c) {
                    const unsigned v = p[bgra_premultiplied ? 2 - c : c], a = p[3];
                    row[size_t{x} * 3 + static_cast<size_t>(c)] =
                        static_cast<uint8_t>(bgra_premultiplied ? std::min(255u, v + 255 - a) : (v * a + 255 * (255 - a) + 127) / 255);
                }
            raw += '\2';
            for (size_t i = 0; i < row.size(); ++i) raw += static_cast<char>(row[i] - before[i]);
            before = row;
        }
        images.push_back({w, h, deflated(raw, 4)});
        return static_cast<int>(images.size()) - 1;
    }
};

PdfWriter::PdfWriter() : impl_(std::make_unique<Impl>()) {}
PdfWriter::~PdfWriter() = default;
int PdfWriter::pages() const noexcept { return static_cast<int>(impl_->pages.size()); }
void PdfWriter::newPage(float width, float height) { impl_->pages.push_back({width, height, {}}); }

float PdfWriter::text(float x, float y, float size, const std::string& utf8, FontFace* face, float grey) {
    return text(x, y, size, utf8, face, PdfColor{grey, grey, grey});
}

void PdfWriter::rect(float x, float y, float w, float h, PdfColor color) {
    if (impl_->pages.empty() || w <= 0 || h <= 0) return;
    auto& page = impl_->pages.back();
    page.body += num(color.r) + " " + num(color.g) + " " + num(color.b) + " rg " + num(x) + " " + num(page.h - y - h) + " " + num(w) + " " + num(h) + " re f\n";
}

float PdfWriter::text(float x, float y, float size, const std::string& utf8, FontFace* face, PdfColor color) {
    if (impl_->pages.empty() || !face) return 0;
    const std::string s = cleaned(utf8);
    if (s.empty()) return 0;
    const auto shaped = shape(s, face, -1);
    std::vector<uint32_t> starts;
    for (const auto& g : shaped) starts.push_back(g.cluster_);
    std::sort(starts.begin(), starts.end());
    starts.push_back(static_cast<uint32_t>(s.size()));

    auto& page = impl_->pages.back();
    std::string& out = page.body;
    out += "BT " + (color.r == color.g && color.g == color.b ? num(color.r) + " g\n" : num(color.r) + " " + num(color.g) + " " + num(color.b) + " rg\n");
    const double to_pt = size / GlyphCache::kRefSize;
    double pen = x, drawn_to = -1e9;
    int font = -1;
    float last_y = 0;
    bool open = false;
    uint32_t said = UINT32_MAX;
    for (const auto& g : shaped) {
        std::string says;
        if (g.cluster_ != said && g.cluster_ < s.size()) {
            const uint32_t end = *std::upper_bound(starts.begin(), starts.end() - 1, g.cluster_);
            says = s.substr(g.cluster_, std::max(end, g.cluster_ + 1) - g.cluster_);
            said = g.cluster_;
        }
        const int n = impl_->glyph(face, g, says);
        const double at = pen + g.x_offset_ * to_pt;
        if (n / kPerFont != font || std::abs(at - drawn_to) > 0.01 * size || g.y_offset_ != last_y) {
            if (open) out += "> Tj\n";
            if (n / kPerFont != font) out += "/F" + std::to_string(font = n / kPerFont) + " " + num(size) + " Tf\n";
            out += "1 0 0 1 " + num(at) + " " + num(page.h - y + g.y_offset_ * to_pt) + " Tm <";
            open = true;
            last_y = g.y_offset_;
        }
        out += hex(static_cast<unsigned>(n % kPerFont) + 1, 2);
        pen += g.x_advance_ * to_pt;
        drawn_to = at + impl_->glyphs[static_cast<size_t>(n)].advance / kUnits * size;
    }
    if (open) out += "> Tj\n";
    out += "ET\n";
    return static_cast<float>(pen - x);
}

void PdfWriter::picture(float x, float y, float w, float h, const uint8_t* rgba, uint32_t pw, uint32_t ph) {
    if (impl_->pages.empty() || !rgba || pw == 0 || ph == 0) return;
    const int n = impl_->addImage(rgba, pw, ph, size_t{pw} * 4, false);
    auto& page = impl_->pages.back();
    page.body += "q " + num(w) + " 0 0 " + num(h) + " " + num(x) + " " + num(page.h - y - h) + " cm /I" + std::to_string(n) + " Do Q\n";
}

std::string PdfWriter::finish(const std::string& title) {
    std::string out = "%PDF-1.5\n%\xE2\xE3\xCF\xD3\n";
    std::vector<size_t> at;                                  // where object n + 1 starts
    auto reserve = [&] { at.push_back(0); return static_cast<int>(at.size()); };
    auto write = [&](int n, const std::string& body) {
        at[static_cast<size_t>(n) - 1] = out.size();
        out += std::to_string(n) + " 0 obj\n" + body + "\nendobj\n";
    };
    auto ref = [](int n) { return std::to_string(n) + " 0 R"; };
    auto stream = [&](int n, const std::string& dict, const std::string& bytes) {
        write(n, "<<" + dict + "/Filter/FlateDecode/Length " + std::to_string(bytes.size()) + ">>stream\n" + bytes + "\nendstream");
    };

    const int catalog = reserve(), tree = reserve(), info = reserve(), resources = reserve();
    // Fonts first: a colour emoji's glyph is a picture, which joins the images.
    const size_t fonts = (impl_->glyphs.size() + kPerFont - 1) / kPerFont;
    std::vector<int> font_ids;
    for (size_t f = 0; f < fonts; ++f) {
        const size_t first = f * kPerFont, n = std::min<size_t>(kPerFont, impl_->glyphs.size() - first);
        std::string procs, names, widths, cmap;
        FT_BBox all{0, 0, 1, 1};
        std::map<int, int> used;                             // image → object
        for (size_t i = 0; i < n; ++i) {
            auto& g = impl_->glyphs[first + i];
            std::string body;
            FT_BBox box{};
            FT_Face ft = g.face ? g.face->ft_face_ : nullptr;
            if (ft && FT_Load_Glyph(ft, g.id, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) == 0) body = outlineOf(ft->glyph, box);
            if (body.empty() && ft && FT_HAS_COLOR(ft) && FT_Load_Glyph(ft, g.id, FT_LOAD_COLOR) == 0 &&
                FT_Render_Glyph(ft->glyph, FT_RENDER_MODE_NORMAL) == 0 &&
                ft->glyph->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA && ft->glyph->bitmap.width > 0 && ft->glyph->bitmap.pitch > 0) {
                const auto& b = ft->glyph->bitmap;
                const int image = impl_->addImage(b.buffer, b.width, b.rows, static_cast<size_t>(b.pitch), true);
                const double w = g.advance, h = w * b.rows / b.width;
                used[image] = 0;
                body = num(g.advance) + " 0 d0 q " + num(w) + " 0 0 " + num(h) + " 0 " + num(-0.2 * h) + " cm /I" + std::to_string(image) + " Do Q";
                box = {0, static_cast<FT_Pos>(-0.2 * h), static_cast<FT_Pos>(w), static_cast<FT_Pos>(h)};
            } else {
                body = num(g.advance) + " 0 " + std::to_string(box.xMin) + " " + std::to_string(box.yMin) + " " +
                       std::to_string(box.xMax) + " " + std::to_string(box.yMax) + " d1\n" + body;
            }
            all = {std::min(all.xMin, box.xMin), std::min(all.yMin, box.yMin), std::max(all.xMax, box.xMax), std::max(all.yMax, box.yMax)};
            const int proc = reserve();
            stream(proc, "", deflated(body, 6));
            const std::string name = "/g" + std::to_string(i + 1);
            procs += name + " " + ref(proc);
            names += name;
            widths += num(g.advance) + " ";
            if (!g.says.empty()) cmap += "<" + hex(static_cast<unsigned>(i) + 1, 2) + "> <" + utf16Hex(g.says) + ">\n";
        }
        std::string sections;                                // at most 100 to a section
        for (size_t p = 0; p < cmap.size();) {
            size_t q = p;
            int lines = 0;
            while (q < cmap.size() && lines < 100) { q = cmap.find('\n', q) + 1; ++lines; }
            sections += std::to_string(lines) + " beginbfchar\n" + cmap.substr(p, q - p) + "endbfchar\n";
            p = q;
        }
        std::string xobjects;
        for (auto& [image, object] : used) {
            const auto& im = impl_->images[static_cast<size_t>(image)];
            object = reserve();
            stream(object, "/Type/XObject/Subtype/Image/Width " + std::to_string(im.w) + "/Height " + std::to_string(im.h) +
                           "/ColorSpace/DeviceRGB/BitsPerComponent 8/DecodeParms<</Predictor 15/Colors 3/Columns " + std::to_string(im.w) + ">>", im.rgb);
            xobjects += "/I" + std::to_string(image) + " " + ref(object);
        }
        const int tounicode = reserve(), font = reserve();
        stream(tounicode, "", deflated("/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n"
            "/CIDSystemInfo <</Registry (Adobe) /Ordering (UCS) /Supplement 0>> def /CMapName /Adobe-Identity-UCS def /CMapType 2 def\n"
            "1 begincodespacerange\n<00> <FF>\nendcodespacerange\n" + sections +
            "endcmap CMapName currentdict /CMap defineresource pop end end", 6));
        write(font, "<</Type/Font/Subtype/Type3/FontBBox[" + std::to_string(all.xMin) + " " + std::to_string(all.yMin) + " " +
              std::to_string(all.xMax) + " " + std::to_string(all.yMax) + "]/FontMatrix[" + "0.00032552083 0 0 0.00032552083 0 0]" +
              "/CharProcs<<" + procs + ">>/Encoding<</Type/Encoding/Differences[1" + names + "]>>/FirstChar 1/LastChar " +
              std::to_string(n) + "/Widths[" + widths + "]/Resources<</XObject<<" + xobjects + ">>>>/ToUnicode " + ref(tounicode) + ">>");
        font_ids.push_back(font);
    }

    std::string shared_fonts, kids;
    for (size_t f = 0; f < font_ids.size(); ++f) shared_fonts += "/F" + std::to_string(f) + " " + ref(font_ids[f]);
    std::string page_images;
    std::vector<bool> on_page(impl_->images.size());
    for (const auto& p : impl_->pages)
        for (size_t i = p.body.find("/I"); i != std::string::npos; i = p.body.find("/I", i + 2))
            on_page[static_cast<size_t>(std::atoi(p.body.c_str() + i + 2))] = true;
    for (size_t i = 0; i < impl_->images.size(); ++i) {
        if (!on_page[i]) continue;
        const auto& im = impl_->images[i];
        const int object = reserve();
        stream(object, "/Type/XObject/Subtype/Image/Width " + std::to_string(im.w) + "/Height " + std::to_string(im.h) +
                       "/ColorSpace/DeviceRGB/BitsPerComponent 8/DecodeParms<</Predictor 15/Colors 3/Columns " + std::to_string(im.w) + ">>", im.rgb);
        page_images += "/I" + std::to_string(i) + " " + ref(object);
    }
    write(resources, "<</Font<<" + shared_fonts + ">>/XObject<<" + page_images + ">>>>");
    for (const auto& p : impl_->pages) {
        const int page = reserve(), body = reserve();
        write(page, "<</Type/Page/Parent " + ref(tree) + "/MediaBox[0 0 " + num(p.w) + " " + num(p.h) + "]/Resources " + ref(resources) +
                    "/Contents " + ref(body) + ">>");
        stream(body, "", deflated(p.body, 6));
        kids += ref(page) + " ";
    }
    write(tree, "<</Type/Pages/Count " + std::to_string(impl_->pages.size()) + "/Kids[" + kids + "]>>");
    write(info, "<</Title<FEFF" + utf16Hex(cleaned(title)) + ">/Producer(FreeBSD-X)>>");
    write(catalog, "<</Type/Catalog/Pages " + ref(tree) + ">>");

    const size_t xref = out.size();
    out += "xref\n0 " + std::to_string(at.size() + 1) + "\n0000000000 65535 f \n";
    for (size_t o : at) {
        char line[24];
        std::snprintf(line, sizeof(line), "%010zu 00000 n \n", o);
        out += line;
    }
    out += "trailer\n<</Size " + std::to_string(at.size() + 1) + "/Root " + ref(catalog) + "/Info " + ref(info) + ">>\nstartxref\n" +
           std::to_string(xref) + "\n%%EOF\n";
    return out;
}

namespace {

bool isWide(char32_t c) {   // written without spaces: a line can end after any of them
    return (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFF00 && c <= 0xFF60) || (c >= 0x20000 && c <= 0x3FFFF);
}

// Where one paragraph's lines start and end, each at most `width` (of the glyphs' own size).
void wrap(const std::string& s, double width, FontFace* face, std::vector<std::string>& lines) {
    if (s.empty()) { lines.emplace_back(); return; }
    const auto shaped = shape(s, face, -1);
    std::map<uint32_t, double> widths;        // in the text's order, whichever way it's read
    for (const auto& g : shaped) widths[g.cluster_] += g.x_advance_;
    size_t start = 0, can = 0;                // can: the last place to break
    double used = 0, after_can = 0;
    for (auto it = widths.begin(); it != widths.end(); ++it) {
        size_t i = it->first;
        const char32_t c = nextChar(s, i);
        if (isWide(c) && it->first > start) { can = it->first; after_can = 0; }
        if (used + it->second > width && it->first > start && c != ' ') {
            const bool fits = can > start;
            const size_t end = fits ? can : it->first;
            lines.push_back(s.substr(start, end - start));
            start = end;
            used = fits ? after_can : 0;
            can = start;
            after_can = used;
        }
        used += it->second;
        after_can += it->second;
        if (c == ' ') { const auto next = std::next(it); can = next == widths.end() ? s.size() : next->first; after_can = 0; }
    }
    if (start < s.size()) lines.push_back(s.substr(start));
}

std::string tabsOut(std::string_view s) {
    std::string out;
    size_t column = 0;
    for (size_t i = 0; i < s.size();) {
        const size_t at = i;
        const char32_t c = nextChar(s, i);
        if (c == '\t') { do out += ' '; while (++column % 4); }
        else { out += s.substr(at, i - at); column += isWide(c) ? 2 : 1; }
    }
    return out;
}

}  // namespace

std::string textPdf(const std::string& title, const std::string& text, Paper paper, PrintRange range, bool monospace, std::string& error) {
    FontFace* face = FontManager::getFace(monospace ? "monospace" : "");
    FontFace* plain = FontManager::getFace("");
    if (!face || !plain) { error = "there is no font to print with"; return {}; }
    const PaperSize size = paperSize(paper);
    constexpr float kMargin = 54, kHead = 22;
    const float font = monospace ? 9.5f : 11.0f, step = font * 1.4f;
    const float room = size.height - 2 * kMargin - 2 * kHead;
    const size_t per_page = static_cast<size_t>(room / step);
    const double width = (size.width - 2 * kMargin) / font * GlyphCache::kRefSize;

    std::vector<std::string> lines;
    for (size_t i = 0; i <= text.size();) {
        size_t end = text.find_first_of("\n\f", i);
        if (end == std::string::npos) end = text.size();
        std::string_view line(text.data() + i, end - i);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (!(end == text.size() && line.empty() && !lines.empty())) wrap(cleaned(tabsOut(line)), width, face, lines);
        if (lines.size() > kMaxPages * per_page) { error = trf("it has more than {0} pages", {std::to_string(kMaxPages)}); return {}; }
        i = end + 1;
    }
    const size_t total = std::max<size_t>(1, (lines.size() + per_page - 1) / per_page);
    const size_t from = range.from > 0 ? static_cast<size_t>(range.from) : 1;
    const size_t to = range.to > 0 ? std::min(total, static_cast<size_t>(range.to)) : total;
    if (from > to) { error = total == 1 ? tr("it has only one page") : trf("it has only {0} pages", {std::to_string(total)}); return {}; }

    // The title on one line: what doesn't fit is left out.
    std::vector<std::string> head;
    wrap(cleaned(title), (size.width - 2 * kMargin) / 9.0 * GlyphCache::kRefSize, plain, head);

    PdfWriter pdf;
    for (size_t p = from; p <= to; ++p) {
        pdf.newPage(size.width, size.height);
        pdf.text(kMargin, kMargin + 6, 9, head.front(), plain, 0.35f);
        const std::string number = std::to_string(p) + " / " + std::to_string(total);
        pdf.text(size.width / 2 - static_cast<float>(number.size()) * 2.2f, size.height - kMargin, 9, number, plain, 0.35f);
        float y = kMargin + kHead + font;
        for (size_t i = (p - 1) * per_page; i < std::min(lines.size(), p * per_page); ++i, y += step)
            pdf.text(kMargin, y, font, lines[i], face);
    }
    return pdf.finish(title);
}

std::string picturePdf(const std::string& title, const uint8_t* rgba, uint32_t w, uint32_t h, Paper paper, std::string& error) {
    if (!rgba || w == 0 || h == 0) { error = "there is no picture"; return {}; }
    PaperSize size = paperSize(paper);
    if (w > h) std::swap(size.width, size.height);
    constexpr float kMargin = 28;
    // A screen's 96 to the inch, or smaller to fit.
    const float scale = std::min({0.75f, (size.width - 2 * kMargin) / static_cast<float>(w), (size.height - 2 * kMargin) / static_cast<float>(h)});
    const float pw = static_cast<float>(w) * scale, ph = static_cast<float>(h) * scale;
    // More than 300 to the inch no printer shows, and it's slow to send.
    std::vector<uint8_t> smaller;
    const uint32_t by = static_cast<uint32_t>(std::max(1.0f, std::floor(72.0f / scale / 300.0f)));
    if (by > 1) {
        const uint32_t sw = w / by, sh = h / by;
        smaller.resize(size_t{sw} * sh * 4);
        for (uint32_t y = 0; y < sh; ++y)
            for (uint32_t x = 0; x < sw; ++x)
                for (size_t c = 0; c < 4; ++c) {
                    uint32_t sum = 0;
                    for (uint32_t dy = 0; dy < by; ++dy)
                        for (uint32_t dx = 0; dx < by; ++dx) sum += rgba[(size_t{y * by + dy} * w + x * by + dx) * 4 + c];
                    smaller[(size_t{y} * sw + x) * 4 + c] = static_cast<uint8_t>(sum / (by * by));
                }
        rgba = smaller.data(); w = sw; h = sh;
    }
    PdfWriter pdf;
    pdf.newPage(size.width, size.height);
    pdf.picture((size.width - pw) / 2, (size.height - ph) / 2, pw, ph, rgba, w, h);
    return pdf.finish(title);
}

}  // namespace fbx::xkit
