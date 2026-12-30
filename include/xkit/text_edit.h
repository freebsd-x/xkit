#pragma once
// text_edit.h — pure text-editing model for xkit's text fields.
//
// Holds a UTF-8 buffer, a cursor (insertion point) and a selection anchor, and
// the operations a caret needs: insert/delete at the cursor, codepoint-aware
// movement, line-aware Home/End/Up/Down, and shift-to-extend selection. No
// rendering or input plumbing, so it is exhaustively unit-testable.
//
// Indices are BYTE offsets into `text`. Movement never lands in the middle of a
// UTF-8 codepoint. The selection is the range [selBegin, selEnd); it is empty
// when anchor == cursor.

#include <string>
#include <string_view>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>
#include <functional>
#include <utility>

namespace fbx::xkit {

// Coloured text (MultilineTextInputWidget::setHighlighter): what a piece of a line
// is. The field picks the colours, to read on its background in either theme.
enum class TextStyle : uint8_t { Plain, Keyword, Type, String, Number, Comment, Meta };
struct TextSpan { uint32_t begin, end; TextStyle style; };   // bytes of the line

// One visual line produced by soft-wrapping. Rendered text is text[start, end).
// `newline` marks a segment terminated by a real '\n' at position `end` (that byte
// is not rendered and the next segment starts at end+1); a soft-wrap segment has
// newline=false and the next segment starts at `end`.
struct WrapSegment { std::size_t start, end; bool newline; };

namespace detail {
// The codepoint boundary after and before i.
inline std::size_t cpAfter(std::string_view s, std::size_t i) noexcept {
    if (i >= s.size()) return s.size();
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    return i;
}
inline std::size_t cpBefore(std::string_view s, std::size_t i) noexcept {
    if (i == 0) return 0;
    --i;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    return i;
}
// The one that starts at i (a byte that starts none is itself).
inline char32_t cpAt(std::string_view s, std::size_t i) noexcept {
    const auto c = static_cast<unsigned char>(s[i]);
    const std::size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (n == 1 || i + n > s.size()) return c;
    char32_t v = c & (0xFFu >> (n + 1));
    for (std::size_t k = 1; k < n; ++k) v = v << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
    return v;
}
inline bool accent(char32_t c) noexcept {      // goes on the letter before it, typed after it
    return (c >= 0x300 && c <= 0x36F) || (c >= 0x483 && c <= 0x489) || (c >= 0x591 && c <= 0x5BD) || (c >= 0x610 && c <= 0x61A) ||
           (c >= 0x64B && c <= 0x65F) || (c >= 0x900 && c <= 0x903) || c == 0x93C || (c >= 0x93E && c <= 0x94F) ||
           c == 0xE31 || (c >= 0xE34 && c <= 0xE3A) || (c >= 0xE47 && c <= 0xE4E) || (c >= 0x1AB0 && c <= 0x1AFF) ||
           (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20DC) || (c >= 0x302A && c <= 0x302F) || c == 0x3099 || c == 0x309A ||
           (c >= 0xFE20 && c <= 0xFE2F);
}
inline bool joins(char32_t c) noexcept {       // goes with what's before it: joiner, a key's box, variation, skin tone, a flag's tags
    return c == 0x200D || (c >= 0x20DD && c <= 0x20FF) || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F) ||
           (c >= 0xE0100 && c <= 0xE01EF);
}
inline bool picture(char32_t c) noexcept { return (c >= 0x2190 && c <= 0x2BFF) || (c >= 0x1F000 && c <= 0x1FAFF); }
inline bool flagLetter(char32_t c) noexcept { return c >= 0x1F1E6 && c <= 0x1F1FF; }
// Hangul in parts, as macOS names files: 1 a first consonant, 2 a vowel, 3 a last consonant,
// 4 a syllable without a last one, 5 with; 0 anything else.
inline int jamo(char32_t c) noexcept {
    if ((c >= 0x1100 && c <= 0x115F) || (c >= 0xA960 && c <= 0xA97C)) return 1;
    if ((c >= 0x1160 && c <= 0x11A7) || (c >= 0xD7B0 && c <= 0xD7C6)) return 2;
    if ((c >= 0x11A8 && c <= 0x11FF) || (c >= 0xD7CB && c <= 0xD7FB)) return 3;
    return c >= 0xAC00 && c <= 0xD7A3 ? ((c - 0xAC00) % 28 == 0 ? 4 : 5) : 0;
}
// Whether the caret can be at i: not inside what's read as one character (a family or a flag
// in emoji, a letter and its accent, a syllable in parts, the two of a DOS line's end).
inline bool caretFits(std::string_view s, std::size_t i) noexcept {
    if (i == 0 || i >= s.size()) return true;
    if (static_cast<unsigned char>(s[i]) < 0x80) return !(s[i] == '\n' && s[i - 1] == '\r');
    if (static_cast<unsigned char>(s[i - 1]) < 0x20) return true;
    const std::size_t p = cpBefore(s, i);
    const char32_t was = cpAt(s, p), c = cpAt(s, i);
    if (accent(c) || joins(c)) return false;
    if (was == 0x200D) return !picture(c);
    if (flagLetter(c) && flagLetter(was)) {      // in pairs, from the first
        std::size_t n = 0;
        for (std::size_t k = i; k > 0; ++n) if (k = cpBefore(s, k); !flagLetter(cpAt(s, k))) break;
        return n % 2 == 0;
    }
    const int a = jamo(was), b = jamo(c);
    if (a == 1) return !(b == 1 || b == 2 || b == 4 || b == 5);
    if (a == 2 || a == 4) return !(b == 2 || b == 3);
    return !((a == 3 || a == 5) && b == 3);
}
// The next place for it after i, and the last one before.
inline std::size_t charAfter(std::string_view s, std::size_t i) noexcept {
    do i = cpAfter(s, i); while (!caretFits(s, i));
    return i;
}
inline std::size_t charBefore(std::string_view s, std::size_t i) noexcept {
    do i = cpBefore(s, i); while (!caretFits(s, i));
    return i;
}
}  // namespace detail

// ── Undo / redo ──────────────────────────────────────────────────────────────────
// The editable state as it was, and two stacks of them. The element records a pre-edit
// checkpoint at the start of each undo group (coalescing runs of the same edit kind);
// undo/redo swap the live state against the stacks.
struct EditSnapshot { std::string text; std::size_t cursor = 0, anchor = 0; };
enum class EditKind { Insert, Delete, Boundary };

// The newest of a stack is kept whole, each older one as what differs from the next: a long
// document isn't copied for every word typed in it. Past `most` bytes the oldest are let go.
class EditStack {
public:
    static constexpr std::size_t kMost = std::size_t{64} << 20;
    explicit EditStack(std::size_t most = kMost) noexcept : most_(most) {}

    [[nodiscard]] bool empty() const noexcept { return !any_; }
    [[nodiscard]] std::size_t size() const noexcept { return any_ ? older_.size() + 1 : 0; }
    [[nodiscard]] std::size_t keptBytes() const noexcept { return bytes_; }   // beside the whole one
    void clear() noexcept { older_.clear(); bytes_ = 0; top_ = {}; any_ = false; }

    void push(EditSnapshot s) {
        if (any_) {
            const std::string &was = top_.text, &now = s.text;
            const std::size_t both = std::min(was.size(), now.size());
            const std::size_t head = static_cast<std::size_t>(std::mismatch(was.begin(), was.begin() + static_cast<std::ptrdiff_t>(both), now.begin()).first - was.begin());
            std::size_t tail = 0;
            while (tail < both - head && was[was.size() - 1 - tail] == now[now.size() - 1 - tail]) ++tail;
            older_.push_back({head, now.size() - head - tail, was.substr(head, was.size() - head - tail), top_.cursor, top_.anchor});
            bytes_ += costOf(older_.back());
            while (bytes_ > most_ && !older_.empty()) { bytes_ -= costOf(older_.front()); older_.pop_front(); }
        }
        top_ = std::move(s);
        any_ = true;
    }
    // (Not of an empty one.)
    EditSnapshot pop() {
        EditSnapshot out = std::move(top_);
        top_ = {};
        any_ = !older_.empty();
        if (any_) {
            const Step& d = older_.back();
            top_.text.reserve(out.text.size() - d.now + d.was.size());
            top_.text.append(out.text, 0, d.at).append(d.was).append(out.text, d.at + d.now, std::string::npos);
            top_.cursor = d.cursor;
            top_.anchor = d.anchor;
            bytes_ -= costOf(d);
            older_.pop_back();
        }
        return out;
    }

private:
    struct Step { std::size_t at, now; std::string was; std::size_t cursor, anchor; };   // `now` bytes at `at` of the newer were `was`
    static std::size_t costOf(const Step& d) noexcept { return sizeof(Step) + d.was.size(); }
    EditSnapshot top_;
    bool any_ = false;
    std::deque<Step> older_;
    std::size_t bytes_ = 0, most_;
};

class UndoHistory {
public:
    // Record the pre-edit state as a new undo checkpoint; a fresh edit invalidates
    // the redo stack.
    void push(const EditSnapshot& pre) { undo_.push(pre); redo_.clear(); }
    [[nodiscard]] bool canUndo() const noexcept { return !undo_.empty(); }
    [[nodiscard]] bool canRedo() const noexcept { return !redo_.empty(); }
    void clear() noexcept { undo_.clear(); redo_.clear(); }

    // Move one step back/forward: stash `cur` on the opposite stack and return the
    // popped state in `out`. False (out untouched) when the stack is empty.
    bool undo(const EditSnapshot& cur, EditSnapshot& out) {
        if (undo_.empty()) return false;
        redo_.push(cur); out = undo_.pop(); return true;
    }
    bool redo(const EditSnapshot& cur, EditSnapshot& out) {
        if (redo_.empty()) return false;
        undo_.push(cur); out = redo_.pop(); return true;
    }
private:
    EditStack undo_, redo_;
};

// Greedy word-wrap `text` to `avail` px, measuring candidate substrings with
// `measure`. Breaks between words; char-breaks a single word too wide to fit.
// avail <= 0 disables wrapping (splits on '\n' only). Always returns >= 1 segment.
inline std::vector<WrapSegment> wrapText(
    const std::string& text, float avail,
    const std::function<float(const std::string&)>& measure) {
    std::vector<WrapSegment> out;
    const std::size_t n = text.size();
    std::size_t lineStart = 0;
    while (true) {
        std::size_t nl = text.find('\n', lineStart);
        bool hasNl = (nl != std::string::npos);
        std::size_t lineEnd = hasNl ? nl : n;

        if (lineStart == lineEnd) {               // empty logical line
            out.push_back({lineStart, lineEnd, hasNl});
        } else if (avail <= 0.0f) {               // wrapping disabled
            out.push_back({lineStart, lineEnd, hasNl});
        } else {
            std::size_t segStart = lineStart;
            while (segStart < lineEnd) {
                std::size_t segEnd = segStart;
                // Extend token by token while it still fits.
                while (segEnd < lineEnd) {
                    std::size_t tokEnd = segEnd;
                    while (tokEnd < lineEnd && text[tokEnd] != ' ') ++tokEnd;
                    while (tokEnd < lineEnd && text[tokEnd] == ' ') ++tokEnd;
                    if (measure(text.substr(segStart, tokEnd - segStart)) <= avail)
                        segEnd = tokEnd;
                    else
                        break;
                }
                if (segEnd == segStart) {          // first word too wide → char-break
                    std::size_t e = detail::charAfter(text, segStart);   // >= 1 character
                    while (e < lineEnd) {
                        std::size_t j = detail::charAfter(text, e);
                        if (measure(text.substr(segStart, j - segStart)) > avail) break;
                        e = j;
                    }
                    segEnd = e;
                }
                bool lastOfLine = (segEnd == lineEnd);
                out.push_back({segStart, segEnd, lastOfLine && hasNl});
                segStart = segEnd;
            }
        }
        if (!hasNl) break;
        lineStart = nl + 1;
    }
    if (out.empty()) out.push_back({0, 0, false});
    return out;
}

struct TextEditState {
    std::string text;
    std::size_t cursor = 0;   // insertion point, in [0, text.size()]
    std::size_t anchor = 0;   // selection anchor; == cursor means no selection

    // ── Selection queries ──────────────────────────────────────────────────────
    [[nodiscard]] bool        hasSelection() const noexcept { return anchor != cursor; }
    [[nodiscard]] std::size_t selBegin()     const noexcept { return std::min(anchor, cursor); }
    [[nodiscard]] std::size_t selEnd()       const noexcept { return std::max(anchor, cursor); }
    [[nodiscard]] std::string selectedText() const {
        return hasSelection() ? text.substr(selBegin(), selEnd() - selBegin()) : std::string{};
    }
    void clearSelection() noexcept { anchor = cursor; }
    void selectAll() noexcept { anchor = 0; cursor = text.size(); }

    // Keep indices valid (e.g. after the buffer is replaced externally).
    void clamp() noexcept {
        cursor = std::min(cursor, text.size());
        anchor = std::min(anchor, text.size());
    }

    // ── UTF-8 helpers ───────────────────────────────────────────────────────────
    // Byte index of the character before / after i (of several codepoints, for some).
    [[nodiscard]] std::size_t prevIndex(std::size_t i) const noexcept { return detail::charBefore(text, i); }
    [[nodiscard]] std::size_t nextIndex(std::size_t i) const noexcept { return detail::charAfter(text, i); }
    // Where the word before / after i starts. A line's end is a stop of its own.
    [[nodiscard]] std::size_t wordBefore(std::size_t i) const noexcept {
        while (i > 0 && classBefore(i) == 2) i = prevIndex(i);
        if (i == 0 || text[i - 1] == '\n') return prevIndex(i);
        for (const int k = classBefore(i); i > 0 && text[i - 1] != '\n' && classBefore(i) == k;) i = prevIndex(i);
        return i;
    }
    [[nodiscard]] std::size_t wordAfter(std::size_t i) const noexcept {
        if (i >= text.size()) return text.size();
        if (lineEnds(i)) i = nextIndex(i);
        else for (const int k = classAt(i); k != 2 && i < text.size() && !lineEnds(i) && classAt(i) == k;) i = nextIndex(i);
        while (i < text.size() && classAt(i) == 2) i = nextIndex(i);
        return i;
    }

    // ── Line helpers (lines split on '\n') ──────────────────────────────────────
    [[nodiscard]] std::size_t lineStart(std::size_t i) const noexcept {
        while (i > 0 && text[i - 1] != '\n') --i;
        return i;
    }
    [[nodiscard]] std::size_t lineEnd(std::size_t i) const noexcept {
        while (i < text.size() && text[i] != '\n') ++i;
        return i;
    }
    // Codepoint distance from the start of the cursor's line (the visual column
    // in a monospace sense; used to preserve column across Up/Down).
    [[nodiscard]] std::size_t column() const noexcept {
        std::size_t ls = lineStart(cursor), col = 0;
        for (std::size_t i = ls; i < cursor; i = nextIndex(i)) ++col;
        return col;
    }
    // Byte index `col` codepoints into the line beginning at `ls`, clamped to the
    // line's end.
    [[nodiscard]] std::size_t indexAtColumn(std::size_t ls, std::size_t col) const noexcept {
        std::size_t le = lineEnd(ls), i = ls;
        for (std::size_t c = 0; c < col && i < le; ++c) i = nextIndex(i);
        return i;
    }

    // ── Movement (extend = shift held → grow the selection) ─────────────────────
    void setCursor(std::size_t index, bool extend) noexcept {
        cursor = std::min(index, text.size());
        if (!detail::caretFits(text, cursor)) cursor = prevIndex(cursor);   // (End, in a file with DOS line ends)
        if (!extend) anchor = cursor;
    }
    void moveLeft(bool extend) noexcept {
        // Collapsing a selection leftwards jumps to its start, not one char back.
        if (hasSelection() && !extend) { cursor = selBegin(); anchor = cursor; return; }
        setCursor(prevIndex(cursor), extend);
    }
    void moveRight(bool extend) noexcept {
        if (hasSelection() && !extend) { cursor = selEnd(); anchor = cursor; return; }
        setCursor(nextIndex(cursor), extend);
    }
    void moveHome(bool extend) noexcept { setCursor(lineStart(cursor), extend); }
    void moveEnd(bool extend)  noexcept { setCursor(lineEnd(cursor),   extend); }
    void moveToStart(bool extend) noexcept { setCursor(0, extend); }
    void moveToEnd(bool extend)   noexcept { setCursor(text.size(), extend); }
    void moveUp(bool extend) noexcept {
        std::size_t ls = lineStart(cursor);
        if (ls == 0) { setCursor(0, extend); return; }       // already on first line
        std::size_t col = column();
        std::size_t prevLs = lineStart(ls - 1);
        setCursor(indexAtColumn(prevLs, col), extend);
    }
    void moveDown(bool extend) noexcept {
        std::size_t le = lineEnd(cursor);
        if (le == text.size()) { setCursor(text.size(), extend); return; } // last line
        std::size_t col = column();
        std::size_t nextLs = le + 1;                          // skip the '\n'
        setCursor(indexAtColumn(nextLs, col), extend);
    }

    // ── Editing ─────────────────────────────────────────────────────────────────
    // Remove the selection if there is one; returns true if anything was removed.
    bool deleteSelection() {
        if (!hasSelection()) return false;
        std::size_t b = selBegin(), e = selEnd();
        text.erase(b, e - b);
        cursor = b; anchor = b;
        return true;
    }
    void insert(const std::string& s) {
        deleteSelection();
        text.insert(cursor, s);
        cursor += s.size();
        anchor = cursor;
    }
    void insert(char c) { insert(std::string(1, c)); }
    void backspace() {
        if (deleteSelection()) return;
        if (cursor == 0) return;
        // (An accent is taken off its letter; anything else goes whole.)
        const std::size_t last = detail::cpBefore(text, cursor);
        const std::size_t prev = detail::accent(detail::cpAt(text, last)) ? last : prevIndex(cursor);
        text.erase(prev, cursor - prev);
        cursor = prev; anchor = prev;
    }
    void deleteForward() {
        if (deleteSelection()) return;
        if (cursor >= text.size()) return;
        std::size_t nxt = nextIndex(cursor);
        text.erase(cursor, nxt - cursor);
        anchor = cursor;
    }

    // ── Word / line selection (double / triple click) ────────────────────────────
    void deleteWordBefore() { if (!hasSelection()) anchor = wordBefore(cursor); deleteSelection(); }
    void deleteWordAfter()  { if (!hasSelection()) anchor = wordAfter(cursor);  deleteSelection(); }

    // Character class for word segmentation: 1 = word (alnum, '_', or any non-ASCII
    // byte), 2 = blank (space/tab), 3 = other (punctuation). A "word" is a maximal
    // run of one class.
    [[nodiscard]] int classAt(std::size_t i) const noexcept {
        const char32_t c = detail::cpAt(text, i);
        if (c < 0x80) return charClass(static_cast<unsigned char>(c));
        if (c == 0xA0 || c == 0x3000) return 2;
        const bool mark = c == 0xAB || c == 0xBB || c == 0xB7 || (c >= 0x2010 && c <= 0x2027 && c != 0x2019) || (c >= 0x2030 && c <= 0x205E) ||
                          (c >= 0x3001 && c <= 0x3003) || (c >= 0x3008 && c <= 0x3011) || (c >= 0xFF01 && c <= 0xFF0F) || c == 0xFF1A || c == 0xFF1B || c == 0xFF1F;
        return mark ? 3 : 1;
    }
    [[nodiscard]] int classBefore(std::size_t i) const noexcept { return classAt(prevIndex(i)); }
    [[nodiscard]] bool lineEnds(std::size_t i) const noexcept { return text[i] == '\n' || (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n'); }
    static int charClass(unsigned char c) noexcept {
        if (c >= 0x80) return 1;                                   // UTF-8 lead/continuation
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_') return 1;
        if (c == ' ' || c == '\t') return 2;
        return 3;
    }
    struct Range { std::size_t begin, end; };
    [[nodiscard]] Range wordBounds(std::size_t i) const noexcept {
        if (text.empty()) return {0, 0};
        if (i >= text.size() || !detail::caretFits(text, i) || (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) i = prevIndex(i);
        const int k = classAt(i);
        std::size_t b = i, e = nextIndex(i);
        while (b > 0 && classBefore(b) == k) b = prevIndex(b);
        while (e < text.size() && classAt(e) == k) e = nextIndex(e);
        return {b, e};
    }
    void selectWordAt(std::size_t i) noexcept {
        Range r = wordBounds(i);
        anchor = r.begin; cursor = r.end;
    }
    void selectLineAt(std::size_t i) noexcept {
        i = std::min(i, text.size());
        anchor = lineStart(i); cursor = lineEnd(i);
    }
};

// ── Blocks that can be folded ────────────────────────────────────────────────
// A line has a block when the next one that isn't blank starts further in. The block goes on
// to the last line that does; blank lines after that aren't of it, nor is a closing bracket.
[[nodiscard]] inline std::size_t foldEnd(std::string_view text, std::size_t line) noexcept {
    // How far in the line at `at` starts (a tab goes to the next of every 4), or -1: blank.
    const auto in = [&](std::size_t at) {
        long n = 0;
        for (; at < text.size() && text[at] != '\n'; ++at) {
            if (text[at] == ' ') ++n;
            else if (text[at] == '\t') n += 4 - n % 4;
            else if (text[at] != '\r') return n;
        }
        return -1L;
    };
    const long header = in(line);
    if (header < 0) return 0;
    std::size_t end = 0;
    for (std::size_t nl = text.find('\n', line); nl != std::string_view::npos;) {
        const std::size_t at = nl + 1;
        const long n = in(at);
        if (n >= 0 && n <= header) break;
        nl = text.find('\n', at);
        if (n >= 0) end = nl == std::string_view::npos ? text.size() : nl;
    }
    return end;      // where its last line ends (before the newline); 0: no block
}

// The folded lines (each by where it starts, in order) after an edit: those whose line and
// block are still there.
[[nodiscard]] inline std::vector<std::size_t> foldsAfter(const std::vector<std::size_t>& folds, std::string_view was, std::string_view now) {
    const std::size_t most = std::min(was.size(), now.size());
    std::size_t head = 0, tail = 0;
    while (head < most && was[head] == now[head]) ++head;
    while (tail < most - head && was[was.size() - 1 - tail] == now[now.size() - 1 - tail]) ++tail;
    const auto good = [&](std::size_t at) { return at < now.size() && (at == 0 || now[at - 1] == '\n') && foldEnd(now, at) != 0; };
    std::vector<std::size_t> out;
    for (const std::size_t f : folds) {
        if (f >= was.size() - tail && good(f + now.size() - was.size())) out.push_back(f + now.size() - was.size());
        else if (f <= head && good(f)) out.push_back(f);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

}  // namespace fbx::xkit
