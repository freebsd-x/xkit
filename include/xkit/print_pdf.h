#pragma once
// Makes the PDF that's printed: pages of text and pictures, in memory, no file and no
// library needed. Text stays text (it can be searched and copied), drawn with the fonts
// the window uses, so Korean comes out as it looks. Sizes are in points, 1/72 inch, from
// the top left. UI thread: it draws with the window's fonts.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fbx::xrender { struct FontFace; }

namespace fbx::xkit {

enum class Paper : uint32_t { Letter = 0, A4 = 1, Legal = 2, A3 = 3 };   // shared::PrintPaper's

struct PaperSize { float width, height; };
[[nodiscard]] PaperSize paperSize(Paper paper) noexcept;   // upright

// A colour, each part 0 to 1.
struct PdfColor { float r = 0, g = 0, b = 0; };

class PdfWriter {
public:
    PdfWriter();
    ~PdfWriter();
    PdfWriter(const PdfWriter&) = delete;
    PdfWriter& operator=(const PdfWriter&) = delete;

    void newPage(float width, float height);
    // One line, its baseline at y. Returns how wide it is.
    float text(float x, float y, float size, const std::string& utf8, xrender::FontFace* face, float grey = 0.0f);
    float text(float x, float y, float size, const std::string& utf8, xrender::FontFace* face, PdfColor color);
    // A rectangle filled with a colour (a line, a border).
    void rect(float x, float y, float w, float h, PdfColor color);
    // RGBA; what's see-through shows white.
    void picture(float x, float y, float w, float h, const uint8_t* rgba, uint32_t pixel_w, uint32_t pixel_h);
    [[nodiscard]] int pages() const noexcept;
    [[nodiscard]] std::string finish(const std::string& title);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Which pages: from 1; 0 and 0 for all of them.
struct PrintRange { int from = 0, to = 0; };

// A text in pages: its title at the top of each, "2 / 5" at the bottom, long lines
// wrapped. Empty with `error` set if `range` is past its end, or it's far too long.
[[nodiscard]] std::string textPdf(const std::string& title, const std::string& text, Paper paper, PrintRange range,
                                  bool monospace, std::string& error);

// A picture on a page of its own, turned to lie as it does, as large as it is or as the
// paper allows.
[[nodiscard]] std::string picturePdf(const std::string& title, const uint8_t* rgba, uint32_t width, uint32_t height,
                                     Paper paper, std::string& error);

}  // namespace fbx::xkit
