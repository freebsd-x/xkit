// The PDFs that are printed, read back with pdfium.
#include "xkit/print_pdf.h"
#include "xrender/font_manager.h"

#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <memory>
#include <fpdf_doc.h>
#include <fpdf_text.h>
#include <fpdfview.h>
#include <tuple>
#include <vector>

using namespace fbx::xkit;

namespace {

struct Image {
    int w = 0, h = 0;
    std::vector<unsigned char> bgrx;
    [[nodiscard]] int width() const { return w; }
    [[nodiscard]] int height() const { return h; }
    [[nodiscard]] const unsigned char* at(int x, int y) const { return &bgrx[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4]; }
};

std::string utf8(const std::u16string& s) {
    std::string out;
    for (const char16_t c : s) {
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) { out += static_cast<char>(0xC0 | c >> 6); out += static_cast<char>(0x80 | (c & 63)); }
        else { out += static_cast<char>(0xE0 | c >> 12); out += static_cast<char>(0x80 | (c >> 6 & 63)); out += static_cast<char>(0x80 | (c & 63)); }
    }
    return out;
}

class Pdf {
public:
    explicit Pdf(std::string bytes) : bytes_(std::move(bytes)), doc_(FPDF_LoadMemDocument64(bytes_.data(), bytes_.size(), nullptr)) {}
    ~Pdf() { if (doc_) FPDF_CloseDocument(doc_); }
    Pdf(const Pdf&) = delete;
    Pdf& operator=(const Pdf&) = delete;
    [[nodiscard]] bool good() const { return doc_ != nullptr; }
    [[nodiscard]] int pages() const { return FPDF_GetPageCount(doc_); }
    [[nodiscard]] FS_SIZEF size(int page) const { FS_SIZEF s{}; FPDF_GetPageSizeByIndexF(doc_, page, &s); return s; }
    [[nodiscard]] std::string title() const {
        std::u16string t(FPDF_GetMetaText(doc_, "Title", nullptr, 0) / 2, u'\0');
        if (!t.empty()) FPDF_GetMetaText(doc_, "Title", t.data(), t.size() * 2);
        while (!t.empty() && !t.back()) t.pop_back();
        return utf8(t);
    }
    [[nodiscard]] std::string text(int page) const {
        const FPDF_PAGE p = FPDF_LoadPage(doc_, page);
        const FPDF_TEXTPAGE t = FPDFText_LoadPage(p);
        std::u16string s;
        for (int i = 0, n = FPDFText_CountChars(t); i < n; ++i)
            if (const unsigned c = FPDFText_GetUnicode(t, i); c && c != '\r') s += static_cast<char16_t>(c);
        FPDFText_ClosePage(t);
        FPDF_ClosePage(p);
        return utf8(s);
    }
    // At 72 dpi.
    [[nodiscard]] Image draw(int page) const {
        const FS_SIZEF s = size(page);
        Image img{static_cast<int>(s.width + 0.5f), static_cast<int>(s.height + 0.5f), {}};
        img.bgrx.assign(static_cast<size_t>(img.w) * static_cast<size_t>(img.h) * 4, 255);
        const FPDF_PAGE p = FPDF_LoadPage(doc_, page);
        const FPDF_BITMAP to = FPDFBitmap_CreateEx(img.w, img.h, FPDFBitmap_BGRx, img.bgrx.data(), img.w * 4);
        FPDF_RenderPageBitmap(to, p, 0, 0, img.w, img.h, 0, 0);
        FPDFBitmap_Destroy(to);
        FPDF_ClosePage(p);
        return img;
    }

private:
    std::string bytes_;   // (read as it's needed)
    FPDF_DOCUMENT doc_;
};

std::unique_ptr<Pdf> read(const std::string& pdf, const char* keep = nullptr) {
    if (const char* dir = std::getenv("PRINT_PDF_KEEP"); dir && keep)
        if (FILE* f = std::fopen((std::string(dir) + "/" + keep).c_str(), "wb")) { std::fwrite(pdf.data(), 1, pdf.size(), f); std::fclose(f); }
    auto d = std::make_unique<Pdf>(pdf);
    return d->good() ? std::move(d) : nullptr;
}

std::string textOf(const Pdf& d, int page) {
    std::string t = d.text(page);
    for (size_t i; (i = t.find(" / ")) != std::string::npos;) t.replace(i, 3, "/");   // (a gap may be read as a space)
    return t;
}

// Dark spots in a strip of the page at 72 dpi: is anything drawn there?
int ink(const Pdf& d, int page, int x0, int y0, int x1, int y1) {
    const Image img = d.draw(page);
    int n = 0;
    for (int y = std::max(0, y0); y < std::min(img.height(), y1); ++y)
        for (int x = std::max(0, x0); x < std::min(img.width(), x1); ++x) n += img.at(x, y)[1] < 200;
    return n;
}

struct PrintPdf : testing::Test {
    static void SetUpTestSuite() { fbx::xrender::FontManager::init(); FPDF_InitLibrary(); }
    std::string error;
};

TEST_F(PrintPdf, TextComesBackAsItWas) {
    const auto pdf = textPdf("메모.txt", "Hello, printer! fi ffi (a\\b)\n안녕하세요 프린터 漢字\n\ttabbed", Paper::A4, {}, false, error);
    auto d = read(pdf, "text.pdf");
    ASSERT_TRUE(d) << error;
    EXPECT_EQ(d->pages(), 1);
    EXPECT_EQ(d->title(), "메모.txt");
    const std::string t = textOf(*d, 0);
    for (const char* want : {"메모.txt", "Hello, printer! fi ffi (a\\b)", "안녕하세요 프린터 漢字", "tabbed", "1/1"})
        EXPECT_NE(t.find(want), std::string::npos) << want << " in: " << t;
    EXPECT_GT(ink(*d, 0, 54, 70, 300, 120), 150);      // and it's drawn
    EXPECT_NEAR(d->size(0).width, 595.28, 0.1);
    EXPECT_NEAR(d->size(0).height, 841.89, 0.1);
}

TEST_F(PrintPdf, LongLinesWrapInsideTheMargins) {
    std::string words, korean(3 * 400, ' ');
    for (int i = 0; i < 300; ++i) words += "word" + std::to_string(i) + " ";
    for (size_t i = 0; i < korean.size(); i += 3) korean.replace(i, 3, "가");
    const auto pdf = textPdf("t", words + "\n" + korean + "\n" + std::string(500, 'x'), Paper::Letter, {}, false, error);
    auto d = read(pdf, "wrap.pdf");
    ASSERT_TRUE(d) << error;
    std::string t;
    for (int i = 0; i < d->pages(); ++i) t += textOf(*d, i);
    for (int i = 0; i < 300; ++i) EXPECT_NE(t.find("word" + std::to_string(i)), std::string::npos) << i;
    size_t n = 0, x = 0;
    for (size_t i = t.find("가"); i != std::string::npos; i = t.find("가", i + 3)) ++n;
    for (char c : t) x += c == 'x';
    EXPECT_EQ(n, 400u);
    EXPECT_EQ(x, 500u);
    EXPECT_EQ(ink(*d, 0, 612 - 50, 0, 612, 792), 0);   // nothing past the right margin
    EXPECT_EQ(ink(*d, 0, 0, 0, 50, 792), 0);
}

TEST_F(PrintPdf, PagesAndTheOnesChosen) {
    std::string text;
    for (int i = 1; i <= 200; ++i) text += "line " + std::to_string(i) + ";\n";
    auto d = read(textPdf("t", text, Paper::A4, {}, true, error), "pages.pdf");
    ASSERT_TRUE(d) << error;
    const int total = d->pages();
    EXPECT_GE(total, 4);
    EXPECT_NE(textOf(*d, 0).find("line 1;"), std::string::npos);
    EXPECT_NE(textOf(*d, total - 1).find("line 200;"), std::string::npos);
    std::string all;
    for (int i = 0; i < total; ++i) all += textOf(*d, i);
    for (int i = 1; i <= 200; ++i) EXPECT_NE(all.find("line " + std::to_string(i) + ";"), std::string::npos) << i;

    auto second = read(textPdf("t", text, Paper::A4, {2, 2}, true, error));
    ASSERT_TRUE(second);
    EXPECT_EQ(second->pages(), 1);
    EXPECT_EQ(textOf(*second, 0), textOf(*d, 1));
    EXPECT_NE(textOf(*second, 0).find("2/" + std::to_string(total)), std::string::npos);
    EXPECT_EQ(read(textPdf("t", text, Paper::A4, {3, 99}, true, error))->pages(), total - 2);

    EXPECT_EQ(textPdf("t", text, Paper::A4, {50, 60}, true, error), "");
    EXPECT_EQ(error, "it has only " + std::to_string(total) + " pages");
    // A bigger paper, fewer pages.
    EXPECT_LT(read(textPdf("t", text, Paper::A3, {}, true, error))->pages(), total);
}

TEST_F(PrintPdf, OddText) {
    for (const std::string& s : {std::string(), std::string("\n\n\n"), std::string("bad \xff\xfe utf8 \xe2\x82"), std::string("a\0b", 3),
                                std::string("😀 smile ⌨ → ✓"), std::string("שלום עולם, mixed"), std::string("\r\n\r\nx\f y")}) {
        auto d = read(textPdf("", s, Paper::A4, {}, false, error), "odd.pdf");
        ASSERT_TRUE(d) << error;
        EXPECT_EQ(d->pages(), 1);
        (void)textOf(*d, 0);
        (void)ink(*d, 0, 0, 0, 600, 800);
    }
    // Characters no font has (U+0378, U+0379: not assigned) are all drawn as the missing
    // glyph, but each still comes back as itself, not all as the first.
    {
        auto none = read(textPdf("t", "x\u0378\u0379y \u0379\u0378", Paper::A4, {}, false, error), "missing.pdf");
        ASSERT_TRUE(none) << error;
        const std::string t = textOf(*none, 0);
        EXPECT_NE(t.find("x\u0378\u0379y"), std::string::npos) << t;
        EXPECT_NE(t.find("\u0379\u0378"), std::string::npos) << t;
    }
    auto d = read(textPdf("t", "😀 smile", Paper::A4, {}, false, error), "emoji.pdf");
    EXPECT_NE(textOf(*d, 0).find("smile"), std::string::npos);
    // Many different glyphs: more than one font holds.
    std::string many;
    for (int i = 0; i < 700; ++i) {
        const int c = 0xAC00 + i * 7;
        many += static_cast<char>(0xE0 | c >> 12); many += static_cast<char>(0x80 | (c >> 6 & 63)); many += static_cast<char>(0x80 | (c & 63));
    }
    d = read(textPdf("t", many, Paper::A4, {}, false, error), "many.pdf");
    std::string got;
    for (char c : textOf(*d, 0)) if (c != '\n') got += c;
    EXPECT_NE(got.find(many.substr(0, 60)), std::string::npos);
    EXPECT_NE(got.find(many.substr(many.size() - 60)), std::string::npos);
}

TEST_F(PrintPdf, Pictures) {
    std::vector<uint8_t> px(400 * 200 * 4, 255);
    for (size_t i = 0; i < 200 * 100; ++i)        // the left half of the top is red
        px[(i / 200 * 400 + i % 200) * 4 + 1] = px[(i / 200 * 400 + i % 200) * 4 + 2] = 0;
    for (size_t i = 0; i < 400; ++i) { px[(199 * 400 + i) * 4] = 0; px[(199 * 400 + i) * 4 + 3] = 0; }   // see-through: white
    auto d = read(picturePdf("p.png", px.data(), 400, 200, Paper::A4, error), "picture.pdf");
    ASSERT_TRUE(d) << error;
    EXPECT_NEAR(d->size(0).width, 841.89, 0.1);   // lying, as the picture does
    const Image img = d->draw(0);
    auto at = [&](int x, int y) { const unsigned char* b = img.at(x, y); return std::make_tuple(+b[2], +b[1], +b[0]); };
    const int cx = img.width() / 2, cy = img.height() / 2;   // 300 x 150 points, in the middle
    EXPECT_EQ(at(cx - 100, cy - 40), std::make_tuple(255, 0, 0));
    EXPECT_EQ(at(cx + 100, cy - 40), std::make_tuple(255, 255, 255));
    EXPECT_EQ(at(cx - 100, cy + 40), std::make_tuple(255, 255, 255));
    EXPECT_EQ(at(cx - 160, cy - 40), std::make_tuple(255, 255, 255));

    std::vector<uint8_t> big(size_t{6000} * 4000 * 4, 128);
    const auto pdf = picturePdf("big", big.data(), 6000, 4000, Paper::A4, error);
    EXPECT_LT(pdf.size(), 4u << 20);
    EXPECT_GT(ink(*read(pdf), 0, 30, 30, 800, 560), 100000);
    EXPECT_EQ(picturePdf("none", nullptr, 0, 0, Paper::A4, error), "");
    EXPECT_FALSE(error.empty());
}

}  // namespace
