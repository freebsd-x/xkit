// What the one-line and the multi-line text field share: the caret's node, undo,
// the input method. Not installed: private to xkit.
#pragma once

#include "widget_internal.h"

namespace fbx::xkit {

class RenderCursorBox : public RenderBox {
public:
    using RenderBox::RenderBox;
    void setColor(const Color& color) {
        backgroundColor_ = color;
    }
};

// Byte index of the next UTF-8 codepoint boundary after i.
inline std::size_t cpNext(const std::string& s, std::size_t i) noexcept {
    if (i >= s.size()) return s.size();
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    return i;
}
// Map a horizontal offset x (px, relative to the text's left edge) to the nearest
// character's edge in `disp`, by measuring prefixes. Clamps to [0, size].
inline std::size_t indexFromX(const std::string& disp, float x, float fs) noexcept {
    if (x <= 0.0f || disp.empty()) return 0;
    std::size_t i = 0;
    float prev = 0.0f;
    while (i < disp.size()) {
        std::size_t j = detail::charAfter(disp, i);
        float w = fbx::xrender::FontManager::measureText(disp.substr(0, j), fs);
        if (w >= x) return (x - prev) <= (w - x) ? i : j;   // nearer boundary wins
        prev = w; i = j;
    }
    return disp.size();
}

// Record a pre-edit checkpoint at the start of each undo group: a new group begins
// when the edit kind changes or on an explicit boundary (space, newline, paste…).
inline void undoCheckpoint(UndoHistory& h, const TextEditState& e,
                           EditKind k, EditKind& last) {
    if (k != last || k == EditKind::Boundary) h.push({e.text, e.cursor, e.anchor});
    last = k;
}

// Typing a boundary right after a text-replacement shortcut swaps the shortcut
// for its phrase, before the boundary goes in. Called before the keystroke's
// own checkpoint, so the first undo drops the boundary and the second restores
// the shortcut. Callers skip password fields.
// A Unicode codepoint as UTF-8 (key events carry the layout's character).
inline std::string utf8Of(uint32_t cp) {
    std::string s;
    if (cp < 0x80) s += static_cast<char>(cp);
    else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x110000) {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return s;
}

// What's pasted, for a field of one line: no line breaks at its ends, a space for those
// inside; a password without any.
inline std::string oneLine(const std::string& pasted, bool password) {
    const std::size_t from = pasted.find_first_not_of("\r\n");
    if (from == std::string::npos) return {};
    std::string out;
    for (std::size_t i = from, to = pasted.find_last_not_of("\r\n"); i <= to; ++i) {
        if (pasted[i] != '\r' && pasted[i] != '\n') out += pasted[i];
        else if (!password && pasted[i - 1] != '\r' && pasted[i - 1] != '\n') out += ' ';
    }
    return out;
}

// Focused text fields activate the compositor IME; locale 0 means "the system
// default input method" (Settings → Input Method). Password fields never get
// one (they deactivate instead).
// `g_ime_field`: the field it's on for. One that goes away once another has the
// keyboard (a page rebuilt, a dialog closed) must not turn it off for that one.
inline const void* g_ime_field = nullptr;
inline void imeDeactivate() noexcept {
    auto* bus = XApplication::getBus();
    if (!bus) return;
    bus->Call("com.freebsdx.IME", static_cast<uint32_t>(shared::IMEOpcode::Deactivate), {},
              [](const shared::XBusMessage&) {});
}
inline void imeLeave(const void* field) noexcept {
    if (g_ime_field != field) return;
    g_ime_field = nullptr;
    imeDeactivate();
}
inline void imeActivate(const void* field, uint32_t locale, bool password) noexcept {
    g_ime_field = field;
    auto* bus = XApplication::getBus();
    if (!bus) return;
    if (password) { imeDeactivate(); return; }
    shared::IMEActivateRequest req{};
    req.locale_ = locale;
    bus->Call("com.freebsdx.IME", static_cast<uint32_t>(shared::IMEOpcode::Activate),
              {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, [](const shared::XBusMessage&) {});
}

// Type what the input method finished, in place of what it was made from.
inline void imeInsert(TextEditState& e, const shared::ImeText& t) {
    if (!e.hasSelection()) e.anchor = t.replaceFrom(e.text, e.cursor);
    e.insert(t.text());
}
// Tell the input method what it asked: what's selected or before the caret, and where
// the caret is in the window.
inline void imeAnswer(int32_t query, const TextEditState& e, Offset caret, float height) noexcept {
    auto* bus = XApplication::getBus();
    if (!bus) return;
    shared::IMEContext c{};
    c.query_ = static_cast<uint32_t>(query);
    c.x_ = caret.x_; c.y_ = caret.y_; c.height_ = height;
    c.selected_ = e.hasSelection() ? 1u : 0u;
    const std::size_t from = e.hasSelection() ? e.selBegin() : 0, to = std::min(e.hasSelection() ? e.selEnd() : e.cursor, e.text.size());
    std::size_t begin = std::max(from, to - std::min(to, sizeof(c.text_)));
    while (begin < to && (static_cast<unsigned char>(e.text[begin]) & 0xC0) == 0x80) ++begin;
    c.bytes_ = static_cast<uint32_t>(to - begin);
    std::memcpy(c.text_, e.text.data() + begin, to - begin);
    bus->Call("com.freebsdx.IME", static_cast<uint32_t>(shared::IMEOpcode::Context),
              {reinterpret_cast<const uint8_t*>(&c), sizeof(c)}, nullptr);
}

inline void expandReplacement(TextEditState& e, UndoHistory& h, EditKind& last, char boundary) {
    if (!shared::textreplace::isBoundary(boundary) || e.hasSelection()) return;
    std::size_t begin = 0;
    const std::string* phrase = shared::textreplace::match(textReplacements(), e.text, e.cursor, begin);
    if (!phrase) return;
    undoCheckpoint(h, e, EditKind::Boundary, last);
    e.anchor = begin;          // select the shortcut, then replace it
    e.insert(*phrase);
}
inline bool applyUndo(UndoHistory& h, TextEditState& e) {
    EditSnapshot cur{e.text, e.cursor, e.anchor}, out;
    if (!h.undo(cur, out)) return false;
    e.text = out.text; e.cursor = out.cursor; e.anchor = out.anchor; return true;
}
inline bool applyRedo(UndoHistory& h, TextEditState& e) {
    EditSnapshot cur{e.text, e.cursor, e.anchor}, out;
    if (!h.redo(cur, out)) return false;
    e.text = out.text; e.cursor = out.cursor; e.anchor = out.anchor; return true;
}
// A press-drag selects by character (single click), word (double), or line (triple).
enum class DragMode { Char, Word, Line };

// Whether a key with these modifiers types its character: not with Super, nor with Ctrl
// (Ctrl+S where nothing saves typed an "s"). AltGr is Alt here, and does.
inline bool typing(uint32_t modifiers) { return !(modifiers & 8u) && (!(modifiers & 2u) || (modifiers & 4u)); }

// Ctrl+Z (undo) / Ctrl+Y or Ctrl+Shift+Z (redo).
inline bool isUndoKey(bool ctrl, bool shift, int kc) { return ctrl && !shift && kc == 44; }
inline bool isRedoKey(bool ctrl, bool shift, int kc) {
    return (ctrl && kc == 21) || (ctrl && shift && kc == 44);
}

// Paints a single line of editable text: selection highlight, the text (split
// around the cursor with any IME preedit inserted), and a caret bar. All x
// offsets come from measuring substrings, so the caret sits at the real insertion
// point rather than always at the end.
class RenderTextField : public RenderNode {
public:
    explicit RenderTextField(float fontSize) noexcept : fontSize_(fontSize) {}
    void setFontSize(float fs) noexcept { fontSize_ = fs; }
    void setDisplay(const std::string& d) noexcept { display_ = d; }
    void setPreedit(const std::string& p) noexcept { preedit_ = p; }
    [[nodiscard]] std::string visibleText() const override { return display_ + preedit_; }   // masked for passwords
    void setCursorIndex(std::size_t c) noexcept { cursor_ = c; }
    void setSelection(std::size_t b, std::size_t e) noexcept { sel_b_ = b; sel_e_ = e; }
    void setFocused(bool f) noexcept { focused_ = f; }
    void setColors(Color text, Color caret, Color sel) noexcept {
        text_c_ = text; caret_c_ = caret; sel_c_ = sel;
    }
    // Pieces of the display string in colours of their own, in order.
    struct Coloured { std::size_t begin, end; Color color; };
    void setColoured(std::vector<Coloured> c) noexcept { coloured_ = std::move(c); }
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        return c.clamp({measure(display_) + measure(preedit_) + 2.0f, fontSize_});
    }
    // In a one-line field with `room` for it: moved left by what this gives, the text
    // that doesn't fit is cut at the field's edges, and the caret is in sight.
    float scrollInto(float room) noexcept {
        room_ = std::max(1.0f, room);
        const float most = std::max(0.0f, measure(display_) + measure(preedit_) + 2.0f - room_);
        if (!focused_) scroll_ = 0.0f;   // its start
        else if (const float at = caretX(); at < scroll_) scroll_ = at;
        else if (at + 2.0f > scroll_ + room_) scroll_ = at + 2.0f - room_;
        scroll_ = std::clamp(scroll_, 0.0f, most);
        return scroll_;
    }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        std::optional<ClipScope> clip;   // (letters reach a little above and below their line)
        if (room_ > 0.0f && measure(display_) + measure(preedit_) + 2.0f > room_)
            clip.emplace(dl, fbx::shared::ScissorData{o.x_ + scroll_, o.y_ - fontSize_, room_, fontSize_ * 3.0f});
        std::size_t cur = std::min(cursor_, display_.size());
        if (sel_e_ > sel_b_ && sel_e_ <= display_.size()) {
            float x0 = measure(display_.substr(0, sel_b_));
            float x1 = measure(display_.substr(0, sel_e_));
            rect(dl, o.x_ + x0, o.y_, x1 - x0, fontSize_, sel_c_);
        }
        std::string before = display_.substr(0, cur);
        float x = o.x_;
        run(dl, x, o.y_, 0, cur);
        x += measure(before);
        if (!preedit_.empty()) { glyphs(dl, x, o.y_, preedit_, caret_c_); x += measure(preedit_); }
        if (focused_) rect(dl, x, o.y_, 1.5f, fontSize_, caret_c_);
        run(dl, x, o.y_, cur, display_.size());
    }
    // The caret, from the field's own corner.
    [[nodiscard]] float caretX() const noexcept { return measure(display_.substr(0, std::min(cursor_, display_.size()))) + measure(preedit_); }
    [[nodiscard]] float fontSize() const noexcept { return fontSize_; }
private:
    [[nodiscard]] float measure(const std::string& s) const noexcept {
        return s.empty() ? 0.0f : fbx::xrender::FontManager::measureText(s, fontSize_);
    }
    // Bytes [b, e) of the display string at x, each piece in its colour.
    void run(fbx::xrender::DisplayList& dl, float x, float y, std::size_t b, std::size_t e) {
        std::size_t at = b;
        auto piece = [&](std::size_t to, Color c) {
            if (to <= at) return;
            // (Placed by the width of all before it, as the caret is.)
            glyphs(dl, x + measure(display_.substr(b, at - b)), y, display_.substr(at, to - at), c);
            at = to;
        };
        for (const auto& c : coloured_) {
            if (c.end <= at) continue;
            if (c.begin >= e) break;
            piece(std::max(at, c.begin), text_c_);
            piece(std::min(e, c.end), c.color);
        }
        piece(e, text_c_);
    }
    static void rect(fbx::xrender::DisplayList& dl, float x, float y, float w, float h, Color c) {
        fbx::shared::RectData r{};
        r.x_ = x; r.y_ = y; r.width_ = w; r.height_ = h;
        r.r_ = c.r; r.g_ = c.g; r.b_ = c.b; r.a_ = c.a;
        dl.addCommand(fbx::shared::CommandType::DrawRect,
                      {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
    }
    void glyphs(fbx::xrender::DisplayList& dl, float x, float y, const std::string& s, Color c) {
        if (s.empty()) return;
        fbx::shared::TextData td{};
        td.x_ = x; td.y_ = y; td.font_size_ = fontSize_;
        td.r_ = c.r; td.g_ = c.g; td.b_ = c.b; td.a_ = c.a;
        td.string_length_ = static_cast<uint32_t>(s.size());
        std::vector<uint8_t> p(sizeof(td) + s.size());
        std::memcpy(p.data(), &td, sizeof(td));
        std::memcpy(p.data() + sizeof(td), s.data(), s.size());
        dl.addCommand(fbx::shared::CommandType::DrawText, p);
    }
    std::string display_, preedit_;
    std::vector<Coloured> coloured_;
    std::size_t cursor_{0}, sel_b_{0}, sel_e_{0};
    bool  focused_{false};
    float fontSize_;
    float room_{0.0f}, scroll_{0.0f};   // in a one-line field (0: draws all of it)
    Color text_c_{1, 1, 1, 1}, caret_c_{1, 1, 1, 1}, sel_c_{0.3f, 0.5f, 0.9f, 0.5f};
};

// A one-line field's box: its text stays inside it.

} // namespace fbx::xkit
