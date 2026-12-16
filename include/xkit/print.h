#pragma once
#include "xkit/print_pdf.h"
#include <functional>
#include <string>

namespace fbx::xkit {

// Printing. The desktop asks the user what to print on, in its own window, so an app
// needs no permission for it and can't print by itself:
//
//   Print::document("notes.txt", {}, [=](const Print::Job& job, std::string& error) {
//       return textPdf("notes.txt", text, job.paper, job.range, true, error);
//   });
//
// The app makes the PDF after the user pressed Print, for the paper and pages chosen.
// "Save as PDF" is taken care of: the file picker comes up for where to. What went wrong
// is told to the user.
class Print {
public:
    struct Job {
        Paper      paper = Paper::A4;
        PrintRange range;
        bool       save = false;    // to be saved as a PDF rather than printed
    };
    struct Document {
        int  pages = 0;             // how many, if that doesn't depend on the paper
        bool own_pages = false;     // a PDF with pages of its own: make() gives all of it
    };                              // for a printer, which prints those of `range`
    // Returns the PDF; nothing, and why in `error`, if it can't.
    using Make = std::function<std::string(const Job&, std::string& error)>;

    // UI thread. While the desktop's window is open, another call does nothing.
    static void document(const std::string& title, Document document, Make make);

    // Ctrl+P, pressed: for an app's own shortcut handler.
    [[nodiscard]] static bool isShortcut(int type, int code, int pressed, int modifiers) noexcept;
};

}  // namespace fbx::xkit
