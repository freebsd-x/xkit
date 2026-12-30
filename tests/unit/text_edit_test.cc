// Unit tests for the pure text-editing model (cursor + selection).
#include "xkit/text_edit.h"
#include "xkit/line_ends.h"
#include <gtest/gtest.h>

using fbx::xkit::TextEditState;

namespace {
TextEditState at(const std::string& s, std::size_t cur) {
    TextEditState t; t.text = s; t.cursor = cur; t.anchor = cur; return t;
}
}

// ── Insertion at the cursor ──────────────────────────────────────────────────────
TEST(TextEdit, InsertsAtCursorNotEnd) {
    auto t = at("ac", 1);
    t.insert('b');
    EXPECT_EQ(t.text, "abc");
    EXPECT_EQ(t.cursor, 2u);
    EXPECT_FALSE(t.hasSelection());
}

TEST(TextEdit, InsertStringAdvancesCursor) {
    auto t = at("", 0);
    t.insert(std::string("hello"));
    EXPECT_EQ(t.text, "hello");
    EXPECT_EQ(t.cursor, 5u);
}

// ── Backspace / delete honour the cursor ─────────────────────────────────────────
TEST(TextEdit, BackspaceDeletesBeforeCursor) {
    auto t = at("abc", 2);
    t.backspace();
    EXPECT_EQ(t.text, "ac");
    EXPECT_EQ(t.cursor, 1u);
}

TEST(TextEdit, BackspaceAtStartIsNoop) {
    auto t = at("abc", 0);
    t.backspace();
    EXPECT_EQ(t.text, "abc");
    EXPECT_EQ(t.cursor, 0u);
}

TEST(TextEdit, DeleteForwardRemovesAtCursor) {
    auto t = at("abc", 1);
    t.deleteForward();
    EXPECT_EQ(t.text, "ac");
    EXPECT_EQ(t.cursor, 1u);
}

// ── UTF-8: movement and deletion step whole codepoints ───────────────────────────
TEST(TextEdit, MovesByWholeCodepoint) {
    // "é" is 2 bytes (0xC3 0xA9); "aé b" → indices a=0, é=1..2, ' '=3, b=4
    TextEditState t; t.text = "aé b"; t.cursor = 0; t.anchor = 0;
    t.moveRight(false); EXPECT_EQ(t.cursor, 1u);   // past 'a'
    t.moveRight(false); EXPECT_EQ(t.cursor, 3u);   // past whole 'é' (2 bytes)
    t.moveLeft(false);  EXPECT_EQ(t.cursor, 1u);   // back over whole 'é'
}

TEST(TextEdit, BackspaceDeletesWholeCodepoint) {
    TextEditState t; t.text = "aé"; t.cursor = t.text.size(); t.anchor = t.cursor;
    t.backspace();
    EXPECT_EQ(t.text, "a") << "backspace must remove the full 2-byte codepoint";
}

// ── Line-aware Home / End ────────────────────────────────────────────────────────
// What's read as one character is passed and deleted as one.
TEST(TextEdit, CharactersOfSeveralCodepointsAreWhole) {
    for (const std::string c : {"👨‍👩‍👧", "🇰🇷", "👍🏽", "❤️", "🏴󠁧󠁢󠁳󠁣󠁴󠁿", "1️⃣", "\u1112\u1161\u11AB", "가\u11AB", "é", "한", "\r\n"}) {
        TextEditState s;
        s.text = "a" + c + "b";
        s.setCursor(1, false);
        s.moveRight(false);
        EXPECT_EQ(s.cursor, 1 + c.size()) << c;
        s.moveLeft(false);
        EXPECT_EQ(s.cursor, 1u) << c;
        s.deleteForward();
        EXPECT_EQ(s.text, "ab") << c;
        s.text = "a" + c + "b";
        s.setCursor(1 + c.size(), false);
        s.backspace();
        EXPECT_EQ(s.text, "ab") << c;
    }
    TextEditState s;
    s.text = "🇰🇷🇯🇵";                       // two flags: the second goes
    s.moveToEnd(false);
    s.backspace();
    EXPECT_EQ(s.text, "🇰🇷");
    s.text = "e\u0301";                      // an accent of its own: off its letter
    s.moveToEnd(false);
    s.backspace();
    EXPECT_EQ(s.text, "e");
    s.text = "👍👍";                          // two that aren't joined
    s.moveToEnd(false);
    s.backspace();
    EXPECT_EQ(s.text, "👍");
    s.text = "ab\r\ncd";                     // End: before the line's end, not in it
    s.setCursor(0, false);
    s.moveEnd(false);
    EXPECT_EQ(s.cursor, 2u);
}

// Whatever the bytes, moving ends, and goes there and back.
TEST(TextEdit, MovingEndsWhateverTheBytes) {
    unsigned seed = 7;
    const std::string some[] = {"\x80", "\xF0", "\xE1\x84", "\u1112", "\u1161", "\u200D", "👍", "\U0001F1F0", "\r", "\n", " ", "a", "\u0301", "가", "\xFF"};
    for (int round = 0; round < 3000; ++round) {
        TextEditState s;
        for (int i = 0; i < 8; ++i) { seed = seed * 1103515245u + 12345u; s.text += some[(seed >> 16) % std::size(some)]; }
        std::vector<std::size_t> at{0};
        while (at.back() < s.text.size()) { const auto n = s.nextIndex(at.back()); ASSERT_GT(n, at.back()); at.push_back(n); }
        for (std::size_t i = at.size(); --i > 0;) ASSERT_EQ(s.prevIndex(at[i]), at[i - 1]);
        for (std::size_t i = 0; i < s.text.size();) { const auto n = s.wordAfter(i); ASSERT_GT(n, i); i = n; }
        for (std::size_t i = s.text.size(); i > 0;) { const auto n = s.wordBefore(i); ASSERT_LT(n, i); i = n; }
        for (std::size_t i = 0; i <= s.text.size(); ++i) { const auto r = s.wordBounds(i); ASSERT_LE(r.begin, r.end); ASSERT_LE(r.end, s.text.size()); }
    }
}

TEST(TextEdit, MovesAndDeletesByWord) {
    TextEditState s;
    s.text = "one  two.three\n  안녕 “하세요”";
    std::vector<std::string> left;
    for (std::size_t i = 0; i < s.text.size();) { i = s.wordAfter(i); left.push_back(s.text.substr(i)); }
    EXPECT_EQ(left, (std::vector<std::string>{"two.three\n  안녕 “하세요”", ".three\n  안녕 “하세요”", "three\n  안녕 “하세요”", "\n  안녕 “하세요”",
                                              "안녕 “하세요”", "“하세요”", "하세요”", "”", ""}));
    left.clear();
    for (std::size_t i = s.text.size(); i > 0;) { i = s.wordBefore(i); left.push_back(s.text.substr(0, i)); }
    EXPECT_EQ(left, (std::vector<std::string>{"one  two.three\n  안녕 “하세요", "one  two.three\n  안녕 “", "one  two.three\n  안녕 ", "one  two.three\n  ",
                                              "one  two.three", "one  two.", "one  two", "one  ", ""}));
    s.text = "one two";
    s.moveToEnd(false);
    s.deleteWordBefore();
    EXPECT_EQ(s.text, "one ");
    s.setCursor(0, false);
    s.deleteWordAfter();
    EXPECT_EQ(s.text, "");
    s.text = "say “안녕” now";                // a double click leaves the quotes
    s.selectWordAt(s.text.find("녕"));
    EXPECT_EQ(s.selectedText(), "안녕");
}

TEST(LineEnds, TakenOffAndPutBack) {
    using fbx::xkit::takeDosEnds, fbx::xkit::withDosEnds;
    for (const std::string file : {"a\r\nb\r\n", "a\r\n\r\n\r\nb", "\r\n"}) {
        std::string t = file;
        EXPECT_TRUE(takeDosEnds(t));
        EXPECT_EQ(t.find('\r'), std::string::npos);
        EXPECT_EQ(withDosEnds(t), file);
        EXPECT_EQ(withDosEnds(t + "\nnew"), file + "\r\nnew");
    }
    for (const std::string file : {"", "a", "a\nb\n", "a\r\nb\n", "a\nb\r\n", "a\r\r\nb", "a\rb\r\n", "a\r\nb\r"}) {   // left as they are
        std::string t = file;
        EXPECT_FALSE(takeDosEnds(t));
        EXPECT_EQ(t, file);
    }
}

TEST(TextEdit, HomeEndActOnCurrentLine) {
    auto t = at("ab\ncde", 5);            // cursor between 'd' and 'e' on line 2
    t.moveHome(false); EXPECT_EQ(t.cursor, 3u);   // start of "cde"
    t.moveEnd(false);  EXPECT_EQ(t.cursor, 6u);   // end of "cde"
}

// ── Vertical movement preserves column ───────────────────────────────────────────
TEST(TextEdit, UpDownPreserveColumn) {
    auto t = at("abcd\nefgh", 7);         // line 2, column 2 (between 'f' and 'g')
    t.moveUp(false);
    EXPECT_EQ(t.cursor, 2u) << "up keeps column 2 on line 1";
    t.moveDown(false);
    EXPECT_EQ(t.cursor, 7u) << "down returns to column 2 on line 2";
}

TEST(TextEdit, DownClampsToShorterLine) {
    auto t = at("longline\nhi", 6);       // column 6 on line 1
    t.moveDown(false);
    EXPECT_EQ(t.cursor, t.text.size()) << "clamps to end of the short second line";
}

TEST(TextEdit, UpOnFirstLineGoesToStart) {
    auto t = at("abc\ndef", 2);
    t.moveUp(false);
    EXPECT_EQ(t.cursor, 0u);
}

// ── Selection: extend, query, replace ────────────────────────────────────────────
TEST(TextEdit, ShiftRightExtendsSelection) {
    auto t = at("abcde", 1);
    t.moveRight(true);
    t.moveRight(true);
    EXPECT_TRUE(t.hasSelection());
    EXPECT_EQ(t.selBegin(), 1u);
    EXPECT_EQ(t.selEnd(), 3u);
    EXPECT_EQ(t.selectedText(), "bc");
}

TEST(TextEdit, SelectAllThenTypeReplaces) {
    auto t = at("old text", 3);
    t.selectAll();
    EXPECT_EQ(t.selectedText(), "old text");
    t.insert(std::string("new"));
    EXPECT_EQ(t.text, "new");
    EXPECT_EQ(t.cursor, 3u);
    EXPECT_FALSE(t.hasSelection());
}

TEST(TextEdit, BackspaceDeletesSelection) {
    auto t = at("abcde", 1);
    t.moveRight(true); t.moveRight(true);   // select "bc"
    t.backspace();
    EXPECT_EQ(t.text, "ade");
    EXPECT_EQ(t.cursor, 1u);
    EXPECT_FALSE(t.hasSelection());
}

TEST(TextEdit, PlainMoveCollapsesSelectionToEdge) {
    auto t = at("abcde", 1);
    t.moveRight(true); t.moveRight(true);   // select "bc", cursor at 3
    t.moveLeft(false);                      // collapse to selection start
    EXPECT_FALSE(t.hasSelection());
    EXPECT_EQ(t.cursor, 1u);

    auto u = at("abcde", 1);
    u.moveRight(true); u.moveRight(true);
    u.moveRight(false);                     // collapse to selection end
    EXPECT_FALSE(u.hasSelection());
    EXPECT_EQ(u.cursor, 3u);
}

TEST(TextEdit, InsertOverSelectionReplacesIt) {
    auto t = at("a[X]b", 1);
    t.setCursor(1, false); t.setCursor(4, true);   // select "[X]"
    EXPECT_EQ(t.selectedText(), "[X]");
    t.insert('Y');
    EXPECT_EQ(t.text, "aYb");
    EXPECT_EQ(t.cursor, 2u);
}

TEST(TextEdit, ClampFixesOutOfRangeIndices) {
    TextEditState t; t.text = "hi"; t.cursor = 99; t.anchor = 42;
    t.clamp();
    EXPECT_EQ(t.cursor, 2u);
    EXPECT_EQ(t.anchor, 2u);
}

// ── Word / line selection ─────────────────────────────────────────────────────────
TEST(TextEdit, SelectWordPicksWholeWord) {
    auto t = at("the quick brown", 6);   // inside "quick"
    t.selectWordAt(6);
    EXPECT_EQ(t.selectedText(), "quick");
    EXPECT_EQ(t.selBegin(), 4u);
    EXPECT_EQ(t.selEnd(), 9u);
}

TEST(TextEdit, SelectWordOnWhitespaceSelectsTheBlankRun) {
    auto t = at("a   b", 2);              // in the run of spaces
    t.selectWordAt(2);
    EXPECT_EQ(t.selectedText(), "   ");
}

TEST(TextEdit, SelectWordStopsAtPunctuation) {
    auto t = at("foo.bar", 5);           // inside "bar", '.' is a separate class
    t.selectWordAt(5);
    EXPECT_EQ(t.selectedText(), "bar");
}

TEST(TextEdit, SelectWordAtEndPicksLastWord) {
    std::string s = "hello";
    auto t = at(s, s.size());            // caret past the end
    t.selectWordAt(s.size());
    EXPECT_EQ(t.selectedText(), "hello");
}

TEST(TextEdit, SelectLinePicksCurrentLineWithoutNewline) {
    auto t = at("ab\ncde\nfg", 5);       // inside "cde"
    t.selectLineAt(5);
    EXPECT_EQ(t.selectedText(), "cde");
    EXPECT_EQ(t.selBegin(), 3u);
    EXPECT_EQ(t.selEnd(), 6u);
}

// ── Soft word-wrap ─────────────────────────────────────────────────────────────────
namespace {
// Fake monospace metric: 10px per codepoint (ASCII-only in these tests).
auto mono = [](const std::string& s) { return static_cast<float>(s.size()) * 10.0f; };
std::string seg(const std::string& t, const fbx::xkit::WrapSegment& s) {
    return t.substr(s.start, s.end - s.start);
}
}

TEST(WrapText, NoWrapWhenItFits) {
    std::string t = "hello";
    auto segs = fbx::xkit::wrapText(t, 100.0f, mono);
    ASSERT_EQ(segs.size(), 1u);
    EXPECT_EQ(seg(t, segs[0]), "hello");
}

TEST(WrapText, BreaksBetweenWords) {
    std::string t = "aa bb cc";            // 8 chars
    auto segs = fbx::xkit::wrapText(t, 55.0f, mono);   // fits 5 chars/line
    ASSERT_EQ(segs.size(), 2u);
    EXPECT_EQ(seg(t, segs[0]), "aa ");
    EXPECT_EQ(seg(t, segs[1]), "bb cc");
}

TEST(WrapText, CharBreaksAWordTooWide) {
    std::string t = "abcdefg";             // no spaces, 7 chars
    auto segs = fbx::xkit::wrapText(t, 35.0f, mono);   // 3 chars/line
    ASSERT_EQ(segs.size(), 3u);
    EXPECT_EQ(seg(t, segs[0]), "abc");
    EXPECT_EQ(seg(t, segs[1]), "def");
    EXPECT_EQ(seg(t, segs[2]), "g");
}

TEST(WrapText, PreservesHardNewlines) {
    std::string t = "ab\ncd";
    auto segs = fbx::xkit::wrapText(t, 1000.0f, mono);
    ASSERT_EQ(segs.size(), 2u);
    EXPECT_EQ(seg(t, segs[0]), "ab");
    EXPECT_TRUE(segs[0].newline) << "first segment is newline-terminated";
    EXPECT_EQ(seg(t, segs[1]), "cd");
    EXPECT_FALSE(segs[1].newline);
}

TEST(WrapText, WrapWithinEachParagraph) {
    std::string t = "aa bb\ncc dd ee";      // two paragraphs
    auto segs = fbx::xkit::wrapText(t, 55.0f, mono);   // 5 chars/line
    // "aa bb" fits one line (newline-terminated); "cc dd ee" wraps to "cc " + "dd ee".
    ASSERT_EQ(segs.size(), 3u);
    EXPECT_EQ(seg(t, segs[0]), "aa bb");
    EXPECT_TRUE(segs[0].newline);
    EXPECT_EQ(seg(t, segs[1]), "cc ");
    EXPECT_EQ(seg(t, segs[2]), "dd ee");
}

// ── Undo history ────────────────────────────────────────────────────────────────
namespace {
using fbx::xkit::UndoHistory;
using fbx::xkit::EditSnapshot;
EditSnapshot snap(const std::string& s) { return {s, s.size(), s.size()}; }
}

TEST(UndoHistory, UndoAndRedoWalkTheStates) {
    UndoHistory h;
    h.push(snap(""));        // before typing "a"
    h.push(snap("a"));       // before typing "b"
    EditSnapshot cur = snap("ab"), out;

    ASSERT_TRUE(h.undo(cur, out));
    EXPECT_EQ(out.text, "a");
    cur = out;
    ASSERT_TRUE(h.undo(cur, out));
    EXPECT_EQ(out.text, "");
    cur = out;
    EXPECT_FALSE(h.undo(cur, out)) << "nothing left to undo";

    // Redo back up
    ASSERT_TRUE(h.redo(cur, out));
    EXPECT_EQ(out.text, "a");
    cur = out;
    ASSERT_TRUE(h.redo(cur, out));
    EXPECT_EQ(out.text, "ab");
    cur = out;
    EXPECT_FALSE(h.redo(cur, out));
}

TEST(UndoHistory, NewEditClearsRedo) {
    UndoHistory h;
    h.push(snap(""));
    EditSnapshot cur = snap("a"), out;
    ASSERT_TRUE(h.undo(cur, out));       // cur "a" → "", redo has "a"
    EXPECT_TRUE(h.canRedo());
    h.push(snap(""));                    // a fresh edit
    EXPECT_FALSE(h.canRedo()) << "a new edit must invalidate redo";
}

TEST(UndoHistory, EmptyStacksReportCorrectly) {
    UndoHistory h;
    EXPECT_FALSE(h.canUndo());
    EXPECT_FALSE(h.canRedo());
    EditSnapshot cur = snap("x"), out;
    EXPECT_FALSE(h.undo(cur, out));
    EXPECT_FALSE(h.redo(cur, out));
}

TEST(WrapText, EmptyAndBlankLines) {
    EXPECT_EQ(fbx::xkit::wrapText("", 100.0f, mono).size(), 1u);
    auto segs = fbx::xkit::wrapText("a\n\nb", 100.0f, mono);
    ASSERT_EQ(segs.size(), 3u);      // "a", "", "b"
    EXPECT_EQ(seg(std::string("a\n\nb"), segs[1]), "");
}

// ── What a long document's history costs ──
TEST(UndoHistory, EveryStateComesBackAsItWas) {
    // Edits of every shape, some words over and over (the parts alike on both sides are many).
    std::vector<EditSnapshot> states;
    fbx::xkit::TextEditState e;
    UndoHistory h;
    uint32_t seed = 7;
    const auto roll = [&](std::size_t n) { seed = seed * 1103515245u + 12345u; return static_cast<std::size_t>(seed >> 8) % n; };
    const std::string pieces[] = {"a", "aa", "aaa\n", "한글", "글", " ", "", "xyxy"};
    for (int i = 0; i < 400; ++i) {
        states.push_back({e.text, e.cursor, e.anchor});
        h.push(states.back());
        const auto at = [&] { std::size_t p = roll(e.text.size() + 1); while (p < e.text.size() && (static_cast<unsigned char>(e.text[p]) & 0xC0) == 0x80) ++p; return p; };
        e.anchor = at(); e.cursor = roll(3) ? e.anchor : at();
        e.insert(pieces[roll(8)]);
    }
    const EditSnapshot last{e.text, e.cursor, e.anchor};
    EditSnapshot cur = last, out;
    for (std::size_t i = states.size(); i-- > 0; cur = out) {
        ASSERT_TRUE(h.undo(cur, out));
        ASSERT_EQ(out.text, states[i].text) << "step " << i;
        ASSERT_EQ(out.cursor, states[i].cursor);
        ASSERT_EQ(out.anchor, states[i].anchor);
    }
    EXPECT_FALSE(h.canUndo());
    for (std::size_t i = 1; i <= states.size(); ++i, cur = out) {
        ASSERT_TRUE(h.redo(cur, out));
        ASSERT_EQ(out.text, i < states.size() ? states[i].text : last.text) << "redo " << i;
    }
    EXPECT_FALSE(h.canRedo());
}

TEST(EditStack, KeepsWhatChangedAndNotTheDocument) {
    fbx::xkit::EditStack s;
    std::string text(1000000, 'x');
    for (int i = 0; i < 100; ++i) { s.push(snap(text)); text.insert(500000, "word "); }
    EXPECT_EQ(s.size(), 100u);
    EXPECT_LT(s.keptBytes(), 20000u) << "100 copies of the document would be 100 MB";
}

TEST(EditStack, LetsGoOfTheOldestPastItsLimit) {
    fbx::xkit::EditStack s(5000);
    for (int i = 0; i < 20; ++i) s.push(snap(std::string(1000, static_cast<char>('a' + i))));
    EXPECT_LE(s.keptBytes(), 5000u);
    ASSERT_GE(s.size(), 3u);
    EXPECT_LT(s.size(), 8u);
    for (int i = 19; !s.empty(); --i) EXPECT_EQ(s.pop().text, std::string(1000, static_cast<char>('a' + i)));
}
