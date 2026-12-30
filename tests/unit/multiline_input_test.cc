// MultilineTextInputWidget rendering verification.
//
// The text engine shapes a single run and does not break on '\n', so the widget
// splits its content into one RenderText per line. This test paints the widget
// into a DisplayList and inspects the emitted DrawText commands to confirm the
// lines are split and stacked vertically — the core reason the widget exists.

#include "xkit/widget.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include "xrender/display_list.h"
#include "shared/protocol.h"
#include <gtest/gtest.h>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace fbx::xkit;
namespace shared = fbx::shared;

namespace {
struct Line { float x, y; std::string text; };

// Decode every DrawText command (TextData header + inline UTF-8 string).
std::vector<Line> texts(const fbx::xrender::DisplayList& dl) {
    std::vector<Line> out;
    auto cmds = dl.getCommands();
    auto buf  = dl.getDataBuffer();
    for (const auto& c : cmds) {
        if (c.type_ != shared::CommandType::DrawText) continue;
        if (c.data_offset_ + sizeof(shared::TextData) > buf.size()) continue;
        shared::TextData td{};
        std::memcpy(&td, buf.data() + c.data_offset_, sizeof(td));
        size_t str_off = c.data_offset_ + sizeof(td);
        std::string s;
        if (str_off + td.string_length_ <= buf.size())
            s.assign(reinterpret_cast<const char*>(buf.data() + str_off), td.string_length_);
        out.push_back({td.x_, td.y_, s});
    }
    return out;
}

// Build a multiline widget, lay it out, and paint into dl.
void paint(std::shared_ptr<Widget> w, fbx::xrender::DisplayList& dl) {
    auto el = w->createElement();
    el->mount(nullptr);
    (void)el->getRenderNode()->layout(Constraints{0, 400, 0, 400});
    el->getRenderNode()->paint(dl, {0.0f, 0.0f});
}
}  // namespace

TEST(MultilineInput, SplitsOnNewlineIntoStackedLines) {
    auto w = std::make_shared<MultilineTextInputWidget>("Hello\nWorld");
    fbx::xrender::DisplayList dl;
    paint(w, dl);

    auto ls = texts(dl);
    ASSERT_EQ(ls.size(), 2u) << "two lines expected, got " << ls.size();
    EXPECT_EQ(ls[0].text, "Hello");
    EXPECT_EQ(ls[1].text, "World");
    EXPECT_GT(ls[1].y, ls[0].y) << "second line must be below the first";
    EXPECT_FLOAT_EQ(ls[0].x, ls[1].x) << "lines share the same left edge";
}

TEST(MultilineInput, SingleLineEmitsOneDrawText) {
    auto w = std::make_shared<MultilineTextInputWidget>("OneLine");
    fbx::xrender::DisplayList dl;
    paint(w, dl);

    auto ls = texts(dl);
    ASSERT_EQ(ls.size(), 1u);
    EXPECT_EQ(ls[0].text, "OneLine");
}

TEST(MultilineInput, ThreeLinesStackWithIncreasingY) {
    auto w = std::make_shared<MultilineTextInputWidget>("a\nb\nc");
    fbx::xrender::DisplayList dl;
    paint(w, dl);

    auto ls = texts(dl);
    ASSERT_EQ(ls.size(), 3u);
    EXPECT_EQ(ls[0].text, "a");
    EXPECT_EQ(ls[1].text, "b");
    EXPECT_EQ(ls[2].text, "c");
    EXPECT_GT(ls[1].y, ls[0].y);
    EXPECT_GT(ls[2].y, ls[1].y);
}

TEST(MultilineInput, EmptyUnfocusedShowsPlaceholder) {
    auto w = std::make_shared<MultilineTextInputWidget>("");
    w->setPlaceholder("Type your message");
    fbx::xrender::DisplayList dl;
    paint(w, dl);

    auto ls = texts(dl);
    ASSERT_EQ(ls.size(), 1u);
    EXPECT_EQ(ls[0].text, "Type your message");
}

TEST(MultilineInput, TrailingNewlineAddsBlankLineHeight) {
    // A blank line renders no glyphs but still occupies a line of height, so a
    // trailing newline makes the field taller than the same text without it.
    auto one = std::make_shared<MultilineTextInputWidget>("line1");
    auto two = std::make_shared<MultilineTextInputWidget>("line1\n");

    auto measure = [](std::shared_ptr<Widget> w) {
        auto el = w->createElement();
        el->mount(nullptr);
        return el->getRenderNode()->layout(Constraints{0, 400, 0, 400}).height_;
    };
    float h1 = measure(one), h2 = measure(two);
    EXPECT_GT(h2, h1) << "trailing newline should add a blank line's height";

    // The visible text is unchanged (only "line1" draws).
    fbx::xrender::DisplayList dl;
    paint(two, dl);
    auto ls = texts(dl);
    ASSERT_EQ(ls.size(), 1u);
    EXPECT_EQ(ls[0].text, "line1");
}

// ── An editor's extras: numbers, unwrapped lines, colours, sessions ──────────

#include "xkit/syntax.h"
#include <chrono>

namespace {
struct Field {
    std::shared_ptr<MultilineTextInputWidget> w;
    std::shared_ptr<Element> el;
    float width;
    Field(std::shared_ptr<MultilineTextInputWidget> widget, float wide = 400) : w(std::move(widget)), el(w->createElement()), width(wide) {
        el->mount(nullptr);
        frame(); frame();   // (the wrap follows the width of the frame before)
    }
    void frame() { el->syncState(); (void)el->getRenderNode()->layout(Constraints{0, width, 0, 400}); }
    std::vector<Line> draw() {
        frame();
        fbx::xrender::DisplayList dl;
        el->getRenderNode()->paint(dl, {0.0f, 0.0f});
        return texts(dl);
    }
    void send(shared::InputEventType t, int a, int b, uint32_t mods = 0, int ch = 0) {
        shared::InputMessage m{};
        m.type_ = t; m.value_a_ = a; m.value_b_ = b; m.modifiers_ = mods; m.char_value_ = static_cast<decltype(m.char_value_)>(ch);
        (void)el->handleEvent(m);
    }
    void key(int code, char ch = 0, uint32_t mods = 0) { send(shared::InputEventType::KeyPress, code, 1, mods, ch); }
    void click(float x, float y) { send(shared::InputEventType::MouseButton, static_cast<int>(x), static_cast<int>(y), 272u << 16, 1); }
};
bool has(const std::vector<Line>& ls, const std::string& t) { return std::any_of(ls.begin(), ls.end(), [&](const Line& l) { return l.text == t; }); }
float xOf(const std::vector<Line>& ls, const std::string& t) { for (const auto& l : ls) if (l.text == t) return l.x; return -1; }
}  // namespace

TEST(EditorField, NumbersTheLinesOnceEachAndOnlyWhenAsked) {
    const std::string longer = "one two three four five six seven eight nine ten eleven twelve thirteen";
    auto w = std::make_shared<MultilineTextInputWidget>(longer + "\nend");
    Field f(w, 200);
    const auto plain = f.draw();
    EXPECT_FALSE(has(plain, "1"));
    EXPECT_FLOAT_EQ(10, xOf(plain, "end"));
    w->setLineNumbers(true);
    f.frame();
    const auto ls = f.draw();
    EXPECT_EQ(1, std::count_if(ls.begin(), ls.end(), [](const Line& l) { return l.text == "1"; }));
    EXPECT_TRUE(has(ls, "2"));
    EXPECT_FALSE(has(ls, "3"));                                // the wrapped pieces have none
    EXPECT_LT(xOf(ls, "2"), xOf(ls, "end"));
    for (const auto& l : ls) if (l.text == "2") for (const auto& e : ls) if (e.text == "end") EXPECT_FLOAT_EQ(l.y, e.y);
    f.click(3, ls.back().y + 3);                               // on the number: the line's start
    EXPECT_EQ(longer.size() + 1, w->caret().cursor);
}

TEST(EditorField, UnwrappedLinesStayWholeAndFollowTheCaret) {
    const std::string longer = "one two three four five six seven eight nine ten eleven twelve thirteen";
    auto w = std::make_shared<MultilineTextInputWidget>(longer);
    Field f(w, 200);
    EXPECT_FALSE(has(f.draw(), longer));
    w->setWrap(false);
    f.frame();
    auto ls = f.draw();
    ASSERT_TRUE(has(ls, longer));
    EXPECT_FLOAT_EQ(10, xOf(ls, longer));
    f.key(107);                                                // End
    f.key(45, 'x');
    ls = f.draw();
    ASSERT_TRUE(has(ls, longer + "x"));
    EXPECT_LT(xOf(ls, longer + "x"), -100);
    f.key(102);                                                // Home: back again
    EXPECT_FLOAT_EQ(10, xOf(f.draw(), "") == -1 ? f.draw().back().x : 10);
    f.send(shared::InputEventType::MouseWheel, 0, 15, 1);      // Shift+wheel, down: to the right
    const float once = f.draw().back().x;
    EXPECT_LT(once, 10);
    f.send(shared::InputEventType::MouseWheel, 15, 0);         // across, on a touchpad
    EXPECT_LT(f.draw().back().x, once);
    w->setWrap(true);
    f.frame();
    EXPECT_FALSE(has(f.draw(), longer + "x"));
}

TEST(EditorField, ColoursFollowWhatTheLinesAboveLeaveOpen) {
    auto w = std::make_shared<MultilineTextInputWidget>("int a;\nint b;\nint c;");
    w->setHighlighter([](uint32_t s, std::string_view l, std::vector<TextSpan>& o) { return syntax::colour(syntax::Language::C, s, l, o); });
    Field f(w);
    EXPECT_EQ(3, [&] { const auto ls = f.draw(); return std::count_if(ls.begin(), ls.end(), [](const Line& l) { return l.text == "int"; }); }());
    w->replaceRange(0, 0, "/*");                               // now it's all a comment
    auto ls = f.draw();
    EXPECT_TRUE(has(ls, "int b;"));
    EXPECT_FALSE(has(ls, "int"));
    w->replaceRange(2, 2, "*/");
    ls = f.draw();
    EXPECT_TRUE(has(ls, "int"));
    EXPECT_TRUE(has(ls, " b;"));
    // The pieces are placed where the whole line's prefix ends, as the caret is.
    EXPECT_FLOAT_EQ(10 + fbx::xrender::FontManager::measureText("int", 16.0f), xOf(ls, " b;"));
}

TEST(EditorField, KoreanBeingTypedStaysPutWithEverythingOn) {
    auto w = std::make_shared<MultilineTextInputWidget>("");
    w->setLineNumbers(true);
    w->setWrap(false);
    w->setHighlighter([](uint32_t s, std::string_view l, std::vector<TextSpan>& o) { return syntax::colour(syntax::Language::C, s, l, o); });
    Field f(w);
    w->replaceRange(0, 0, "// 한글");
    f.key(105);                                                // ←, over one whole syllable
    EXPECT_EQ(std::string("// 한").size(), w->caret().cursor);
    f.key(14);                                                 // Backspace takes one
    EXPECT_EQ("// 글", w->text());
    f.key(44, 0, 2);                                           // Ctrl+Z
    EXPECT_EQ("// 한글", w->text());
}

TEST(EditorField, SessionsKeepTextCaretAndUndoApart) {
    auto w = std::make_shared<MultilineTextInputWidget>("");
    int edits = 0;
    w->setOnChanged([&](const std::string&) { ++edits; });
    MultilineTextInputWidget::Session first;
    first.edit.text = "first";
    (void)w->swapSession(std::move(first));                    // before it's on screen
    EXPECT_EQ("first", w->text());
    Field f(w);
    EXPECT_EQ("first", w->text());
    EXPECT_EQ(0u, w->caret().cursor);
    f.key(45, 'x');
    EXPECT_EQ("xfirst", w->text());
    EXPECT_EQ(1, edits);
    MultilineTextInputWidget::Session second;
    second.edit.text = "second";
    auto kept = w->swapSession(std::move(second));
    EXPECT_EQ(1, edits);                                       // a change of text, not an edit
    EXPECT_EQ("xfirst", kept.edit.text);
    EXPECT_TRUE(has(f.draw(), "second"));
    f.key(44, 0, 2);                                           // Ctrl+Z: nothing to undo here
    EXPECT_EQ("second", w->text());
    (void)w->swapSession(std::move(kept));
    EXPECT_EQ(1u, w->caret().cursor);
    f.key(44, 0, 2);
    EXPECT_EQ("first", w->text());
}

TEST(EditorField, ATextGivenWhileItIsOffTheScreenIsTheOneShownNext) {
    auto w = std::make_shared<MultilineTextInputWidget>("");
    const auto textOf = [](const char* t) { MultilineTextInputWidget::Session s; s.edit.text = t; return s; };
    {
        Field f(w);
        (void)w->swapSession(textOf("one project's"));
    }                                                          // another page is in its place
    EXPECT_EQ("one project's", w->swapSession({}).edit.text);
    EXPECT_EQ("", w->text());
    (void)w->swapSession(textOf("the next one's"));
    EXPECT_EQ("the next one's", w->text());
    Field again(w);
    EXPECT_EQ("the next one's", w->text());
    EXPECT_TRUE(has(again.draw(), "the next one's"));
}

TEST(Folding, ABlockIsTheLinesFurtherIn) {
    const std::string c = "int f() {\n    if (a) {\n\tb();\n\n    }\n}\n\nint g;\n";
    const auto at = [&](const std::string& s) { return c.find(s); };
    EXPECT_EQ(at("\n}\n"), foldEnd(c, 0));                    // to the brace, which stays
    EXPECT_EQ(at("\n}\n"), foldEnd(c, 0));
    EXPECT_EQ(0u, foldEnd(c, at("    }")));
    EXPECT_EQ(0u, foldEnd(c, at("int g")));
    const std::string py = "def f():\n    a\n\n    b\n\n\nc";
    EXPECT_EQ(py.find("\n\n\nc"), foldEnd(py, 0));             // the blank lines after it aren't of it
    EXPECT_EQ(8u, foldEnd("a\n  b\n c", 0));
    EXPECT_EQ(0u, foldEnd("", 0));
    EXPECT_EQ(0u, foldEnd("a\n\n\n", 0));
    EXPECT_EQ(0u, foldEnd("\n  a", 0));                        // a blank line has none
}

TEST(Folding, FollowsAnEdit) {
    const std::string a = "x\nf\n  1\ng\n  2\n";
    const std::vector<std::size_t> both{a.find('f'), a.find('g')};
    using V = std::vector<std::size_t>;
    EXPECT_EQ(both, foldsAfter(both, a, a));
    EXPECT_EQ((V{both[0] + 2, both[1] + 2}), foldsAfter(both, a, "y\n" + a));
    EXPECT_EQ((V{both[0], both[1] + 3}), foldsAfter(both, a, "x\nfoo(\n  1\ng\n  2\n"));
    EXPECT_EQ((V{both[0] + 1, both[1] + 1}), foldsAfter(both, a, "x\n\nf\n  1\ng\n  2\n"));   // Return before it
    EXPECT_EQ((V{both[0]}), foldsAfter(both, a, "x\nf\n  1\n"));
    EXPECT_EQ(V{}, foldsAfter(both, a, ""));
    EXPECT_EQ((V{both[1]}), foldsAfter(both, a, "x\nf\n1  \ng\n  2\n"));                       // no block any more
}

TEST(EditorField, FoldsABlockAndOpensItWhereTheCaretGoes) {
    const std::string text = "one {\n    two\n    three\n}\nfour";
    auto w = std::make_shared<MultilineTextInputWidget>(text);
    w->setLineNumbers(true);
    Field f(w);
    EXPECT_FALSE(has(f.draw(), "\u25BE"));                     // only where it's asked for
    w->setFolding(true);
    auto ls = f.draw();
    EXPECT_EQ(1, std::count_if(ls.begin(), ls.end(), [](const Line& l) { return l.text == "\u25BE"; }));
    const auto press = [&] { const auto now = f.draw(); for (const auto& l : now) if (l.text == "\u25BE" || l.text == "\u25B8") return f.click(l.x + 3, l.y + 3); };
    w->select(text.size(), text.size());
    press();
    ls = f.draw();
    EXPECT_TRUE(has(ls, "\u25B8") && has(ls, "\u2026") && has(ls, "one {") && has(ls, "}") && has(ls, "four"));
    EXPECT_FALSE(has(ls, "    two") || has(ls, "    three") || has(ls, "2") || has(ls, "3"));
    EXPECT_TRUE(has(ls, "4") && has(ls, "5"));                 // the numbers stay the lines' own
    EXPECT_EQ(text.size(), w->caret().cursor);
    EXPECT_EQ(text, w->text());

    // Up and Down go past it; a letter typed above moves it along.
    w->select(0, 0);
    f.key(108);
    EXPECT_EQ(text.find('}'), w->caret().cursor);
    f.key(103);
    EXPECT_EQ(0u, w->caret().cursor);
    f.key(45, 'x');
    EXPECT_FALSE(has(f.draw(), "    two"));

    // Right from the end of its line goes into it: open.
    f.key(107);
    EXPECT_TRUE(has(f.draw(), "xone {"));
    EXPECT_FALSE(has(f.draw(), "    two"));
    f.key(106);
    EXPECT_TRUE(has(f.draw(), "    two") && has(f.draw(), "    three"));

    // Ctrl+Shift+[ inside folds what the caret is in, and the caret goes to the line that stays.
    w->select(w->text().find("three"), w->text().find("three"));
    f.key(26, 0, 3);
    EXPECT_FALSE(has(f.draw(), "    two"));
    EXPECT_EQ(w->text().find('{') + 1, w->caret().cursor);
    f.key(27, 0, 3);
    EXPECT_TRUE(has(f.draw(), "    two"));

    // What's searched for in there is shown.
    press();
    EXPECT_FALSE(has(f.draw(), "    two"));
    w->select(w->text().find("two"), w->text().find("two") + 3);
    EXPECT_TRUE(has(f.draw(), "    two"));
}

// Ctrl with the arrows, Home, End, Backspace and Delete; and a page at a time.
TEST(EditorField, MovesByWordPageAndWhole) {
    std::string text;
    for (int i = 0; i < 30; ++i) text += "line " + std::to_string(i) + "\n";
    auto w = std::make_shared<MultilineTextInputWidget>(text);
    Field f(w);
    w->select(0, 0);
    f.key(106, 0, 2);                    // Ctrl+Right
    EXPECT_EQ(5u, w->caret().cursor);
    f.key(107, 0, 3);                    // Ctrl+Shift+End
    EXPECT_EQ(5u, w->caret().anchor);
    EXPECT_EQ(text.size(), w->caret().cursor);
    f.key(102, 0, 2);                    // Ctrl+Home
    EXPECT_EQ(0u, w->caret().cursor);
    f.key(109);                          // Page Down (ten lines, with nothing to scroll)
    EXPECT_EQ(text.find("line 10"), w->caret().cursor);
    f.key(104);
    EXPECT_EQ(0u, w->caret().cursor);
    f.key(111, 0, 2);                    // Ctrl+Delete
    EXPECT_TRUE(w->text().starts_with("0\nline 1\n"));
    f.key(44, 0, 2);                     // Ctrl+Z
    EXPECT_EQ(text, w->text());
}

TEST(EditorField, FoldsStayWithTheirText) {
    auto w = std::make_shared<MultilineTextInputWidget>("a\n  b\nc\n  d");
    w->setLineNumbers(true);
    w->setFolding(true);
    Field f(w);
    w->select(6, 6);                                           // at c: folded to the text's end
    f.key(26, 0, 3);
    EXPECT_FALSE(has(f.draw(), "  d"));
    f.key(108);                                                // Down, with nothing below: the end, so it opens
    EXPECT_TRUE(has(f.draw(), "  d"));
    w->select(6, 6);
    f.key(26, 0, 3);
    MultilineTextInputWidget::Session second;
    second.edit.text = "a\n  b\nc\n  d!";
    auto kept = w->swapSession(std::move(second));
    EXPECT_TRUE(has(f.draw(), "  d!"));                        // another text's own
    (void)w->swapSession(std::move(kept));
    EXPECT_FALSE(has(f.draw(), "  d"));
    f.key(30, 0, 2); f.key(14);                                // all of it selected and deleted
    EXPECT_EQ("", w->text());
    (void)f.draw();
}

TEST(EditorField, TheAppMayTypeItsOwnWay) {
    auto w = std::make_shared<MultilineTextInputWidget>("ab");
    std::u32string asked;
    w->setOnTyping([&](char32_t c) {
        asked += c;
        if (c != U'(' && c != U'\b') return false;
        const std::size_t at = w->caret().cursor;
        w->replaceRange(at, at, c == U'(' ? "()" : "<");
        w->select(at + 1, at + 1);
        return true;
    });
    Field f(w);
    w->select(1, 1);
    f.key(10, '(', 1);
    EXPECT_EQ("a()b", w->text());
    EXPECT_EQ(2u, w->caret().cursor);
    f.key(45, 'x');                                            // told, and typed as ever
    EXPECT_EQ("a(x)b", w->text());
    f.key(14);
    EXPECT_EQ("a(x<)b", w->text());
    f.key(28);
    EXPECT_EQ("a(x<\n)b", w->text());
    f.key(106);                                                // an arrow types nothing
    EXPECT_EQ(U"(x\b\n", asked);
    f.key(44, 0, 2);
    f.key(44, 0, 2);
    f.key(44, 0, 2);
    f.key(44, 0, 2);
    EXPECT_EQ("ab", w->text());                                // each taken back
}

TEST(EditorField, MarksAreBoxesBehindTheirLetters) {
    auto w = std::make_shared<MultilineTextInputWidget>("f(a\nb)");
    Field f(w);
    const auto boxes = [&] {
        f.frame();
        fbx::xrender::DisplayList dl;
        f.el->getRenderNode()->paint(dl, {0.0f, 0.0f});
        std::vector<shared::RectData> out;
        for (const auto& c : dl.getCommands()) {
            shared::RectData r{};
            if (c.type_ != shared::CommandType::DrawRect || c.data_offset_ + sizeof(r) > dl.getDataBuffer().size()) continue;
            std::memcpy(&r, dl.getDataBuffer().data() + c.data_offset_, sizeof(r));
            if ((r.a_ > 0.17f && r.a_ < 0.19f) || (r.width_ == 2.0f && !w->marks().empty() && w->marks()[0].first == w->marks()[0].second)) out.push_back(r);
        }
        return out;
    };
    EXPECT_TRUE(boxes().empty());
    w->setMarks({{1, 2}, {5, 6}, {90, 91}});                   // the last isn't there
    const auto b = boxes();
    ASSERT_EQ(2u, b.size());
    EXPECT_GT(b[1].y_, b[0].y_);
    EXPECT_GT(b[0].width_, 0.0f);
    w->setMarks({{3, 3}});                                     // a caret's line, at the first line's end
    const auto c = boxes();
    ASSERT_EQ(1u, c.size());
    EXPECT_EQ(b[0].y_, c[0].y_);
    EXPECT_GT(c[0].x_, b[0].x_);
    w->setMarks({});
    EXPECT_TRUE(boxes().empty());
}

TEST(EditorField, LinesAreMarkedBesideTheirNumbers) {
    using W = MultilineTextInputWidget;
    auto w = std::make_shared<W>("one\ntwo\nthree\nfour\nfive");
    Field f(w);
    const auto bars = [&] {                                    // (the caret's line is a wide, faint one)
        f.frame();
        fbx::xrender::DisplayList dl;
        f.el->getRenderNode()->paint(dl, {0.0f, 0.0f});
        std::vector<shared::RectData> out;
        for (const auto& c : dl.getCommands()) {
            shared::RectData r{};
            if (c.type_ != shared::CommandType::DrawRect || c.data_offset_ + sizeof(r) > dl.getDataBuffer().size()) continue;
            std::memcpy(&r, dl.getDataBuffer().data() + c.data_offset_, sizeof(r));
            if (r.width_ <= 7.0f && r.a_ > 0.9f && r.x_ > 0.0f && r.x_ < 60.0f) out.push_back(r);
        }
        return out;
    };
    w->setLineNumbers(true);
    const size_t none = bars().size();                         // (the caret may be one)
    w->setLineMarks({{1, 2, W::LineMark::Added}});
    ASSERT_EQ(none + 2, bars().size());                        // a bar for each of the two lines
    w->setLineMarks({{0, 1, W::LineMark::Changed}, {3, 0, W::LineMark::Removed}, {3, 1, W::LineMark::Added}, {90, 1, W::LineMark::Added}});
    ASSERT_EQ(none + 4, bars().size());                        // two halves, the short one and a bar; the last isn't there
    w->setLineNumbers(false);
    EXPECT_EQ(none, bars().size());
    w->setLineNumbers(true);
    w->setLineMarks({});
    EXPECT_EQ(none, bars().size());
}

TEST(EditorField, BigFilesStayQuick) {
    std::string t;
    for (int i = 0; i < 5000; ++i) t += "    return value_" + std::to_string(i) + " + 42; // a line of code, number " + std::to_string(i) + "\n";
    auto time = [&](bool extras) {
        auto w = std::make_shared<MultilineTextInputWidget>(t);
        if (extras) {
            w->setLineNumbers(true);
            w->setHighlighter([](uint32_t s, std::string_view l, std::vector<TextSpan>& o) { return syntax::colour(syntax::Language::C, s, l, o); });
        }
        const auto a = std::chrono::steady_clock::now();
        Field f(w, 1200);
        // As scrolled to its end, where the typing is: only those lines are drawn.
        auto draw = [&] {
            f.frame();
            fbx::xrender::DisplayList dl;
            f.el->getRenderNode()->paint(dl, {0.0f, -5000.0f * 18.0f + 600.0f});
            EXPECT_LT(texts(dl).size(), 400u);
        };
        draw();
        const auto b = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i) { f.key(45, 'x'); draw(); }
        const auto c = std::chrono::steady_clock::now();
        using Ms = std::chrono::duration<double, std::milli>;
        std::printf("%s: open %.0f ms, a key %.2f ms\n", extras ? "numbers and colours" : "plain", Ms(b - a).count(), Ms(c - b).count() / 20);
    };
    time(false);
    time(true);
}

// ── Read-only: select and copy, never change ─────────────────────────────────

TEST(ReadOnlyField, KeysThatWouldChangeItDoNothingAndGoOn) {
    auto w = std::make_shared<MultilineTextInputWidget>("hello\nworld");
    w->setReadOnly(true);
    int edits = 0;
    w->setOnChanged([&](const std::string&) { ++edits; });
    Field f(w);
    auto pressed = [&](int code, char ch = 0, uint32_t mods = 0) {
        shared::InputMessage m{};
        m.type_ = shared::InputEventType::KeyPress; m.value_a_ = code; m.value_b_ = 1;
        m.modifiers_ = mods; m.char_value_ = static_cast<decltype(m.char_value_)>(ch);
        return f.el->handleEvent(m);
    };
    EXPECT_FALSE(pressed(30, 'a'));      // typing: not taken, so the app's shortcuts get it
    EXPECT_FALSE(pressed(14));           // Backspace
    EXPECT_FALSE(pressed(111));          // Delete
    EXPECT_FALSE(pressed(28));           // Return
    EXPECT_FALSE(pressed(45, 0, 2));     // Ctrl+X
    EXPECT_FALSE(pressed(47, 0, 2));     // Ctrl+V
    EXPECT_FALSE(pressed(44, 0, 2));     // Ctrl+Z
    EXPECT_FALSE(pressed(28, 0, 2));     // Ctrl+Return
    w->replaceRange(0, 0, ">");          // the app still can
    EXPECT_EQ(">hello\nworld", w->text());
    EXPECT_EQ(1, edits);
    EXPECT_FALSE(f.el->wantsTabKey());
}

TEST(ReadOnlyField, SelectsWithKeysAndHasNoCaret) {
    auto w = std::make_shared<MultilineTextInputWidget>("hello");
    w->setReadOnly(true);
    Field f(w);
    w->select(0, 0);
    f.key(106, 0, 1); f.key(106, 0, 1);  // Shift+→ twice
    EXPECT_EQ(0u, w->caret().anchor);
    EXPECT_EQ(2u, w->caret().cursor);
    f.key(30, 0, 2);                     // Ctrl+A
    EXPECT_EQ(0u, w->caret().anchor);
    EXPECT_EQ(5u, w->caret().cursor);
    EXPECT_EQ("hello", w->text());
}

TEST(ReadOnlyField, AppendingKeepsTheSelection) {
    auto w = std::make_shared<MultilineTextInputWidget>("first line");
    w->setReadOnly(true);
    Field f(w);
    w->select(0, 5);                     // "first", being copied
    w->appendText("\nsecond line");
    f.frame();
    EXPECT_EQ("first line\nsecond line", w->text());
    EXPECT_TRUE(has(f.draw(), "second line"));
    f.key(106, 0, 1);                    // Shift+→ grows the kept selection by one
    EXPECT_EQ(0u, w->caret().anchor);
    EXPECT_EQ(6u, w->caret().cursor);
    w->setText("replaced");              // not an append: the caret goes to the end
    f.frame();
    f.key(106);                          // (a key, so the caret is reported)
    EXPECT_EQ(8u, w->caret().cursor);
}

TEST(EditableField, AppSetTextStillPutsTheCaretAtTheEnd) {
    auto w = std::make_shared<MultilineTextInputWidget>("abc");
    Field f(w);
    w->select(0, 1);
    w->appendText("def");                // editable: unchanged behaviour
    f.frame();
    f.key(106);
    EXPECT_EQ(6u, w->caret().cursor);
}
