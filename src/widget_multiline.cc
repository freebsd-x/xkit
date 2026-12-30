// The multi-line text field.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

#include "widget_text_internal.h"
#include "xkit/line_ends.h"
#include <limits>

namespace fbx::xkit {

// ── Multi-line text field ───────────────────────────────────────────────────────
// Content is a RenderFlexColumn of one RenderTextField per line (the text engine
// shapes a single run and does not break on '\n', so lines are split here). Shares
// the single-line cursor/selection model (TextEditState): the caret and any
// selection are rendered on the correct line at the correct column. Return inserts
// a newline; Ctrl+Return submits.
// The multi-line editor's node: a column that takes the width it's given. The
// editor soft-wraps to its own previous-frame width, so a column that
// shrink-wrapped its content fed back on itself — the width started at the
// placeholder's, text wrapped to it, the column shrank to the wrapped lines,
// and so on down to one character per line. An editor fills its space;
// unbounded (scroll sentinel) it still sizes to its content.
// The multi-line field's text as one node. Each visual line's place follows from
// its number (a line is the font size tall, kGap apart, inside kPad of padding), so
// only the lines inside the window are painted and nothing per line is kept. (A node
// per line, every one laid out and painted each frame, cost a 5,000-line file
// ~170 ms a frame, typing or not.)
class RenderEditorLines : public RenderNode {
public:
    static constexpr float kPad = 10.0f, kGap = 2.0f;
    struct State {
        std::string text;                     // the field's (or the placeholder)
        std::vector<WrapSegment> segments;    // its visual lines
        bool placeholder = false;
        std::size_t cursor = 0, sel_b = 0, sel_e = 0;
        std::string preedit;
        bool focused = false;
        Color text_c{1, 1, 1, 1}, caret_c{1, 1, 1, 1}, sel_c{0.3f, 0.5f, 0.9f, 0.4f};
        // An editor's extras. With numbers or colours, which logical line each visual
        // one is of, and where each of those starts.
        bool numbers = false, wrap = true, folding = false;
        float gutter = 0.0f;                  // the numbers' room, left of the text
        std::vector<std::size_t> folds;       // the folded lines: where each starts
        std::vector<uint32_t> line_of;
        std::vector<std::size_t> line_start;
        MultilineTextInputWidget::Highlighter highlighter;
        std::vector<uint32_t> line_state;     // what each line starts in, as far as known
        std::array<Color, 7> style_c{};       // by TextStyle
        MultilineTextInputWidget::Marks marks;
        std::vector<MultilineTextInputWidget::MarkedLines> line_marks;
        std::array<Color, 3> line_mark_c{};   // by LineMark
    };
    explicit RenderEditorLines(float fs) noexcept : fs_(fs) {}
    void setFontSize(float fs) noexcept { fs_ = fs; }
    [[nodiscard]] State& state() noexcept { return st_; }
    [[nodiscard]] const State& state() const noexcept { return st_; }
    [[nodiscard]] float lineHeight() const noexcept { return fs_ + kGap; }
    [[nodiscard]] std::size_t lineCount() const noexcept { return std::max<std::size_t>(1, st_.segments.size()); }
    // Where the text starts, from the node's left: past the numbers, less what it's
    // scrolled sideways by.
    [[nodiscard]] float textX() const noexcept { return kPad + st_.gutter - scroll_x_; }
    [[nodiscard]] float viewWidth() const noexcept { return std::max(0.0f, size_.width_ - 2.0f * kPad - st_.gutter); }
    [[nodiscard]] float scrollX() const noexcept { return scroll_x_; }
    void setScrollX(float x) noexcept { scroll_x_ = st_.wrap ? 0.0f : std::max(0.0f, x); }
    // The widest line on screen: how far sideways there is anything to see.
    [[nodiscard]] float widestShown() const {
        float w = 0.0f;
        for (const TextLine& l : visibleLines()) w = std::max(w, fbx::xrender::FontManager::measureText(l.text, fs_));
        return w;
    }
    // Where visual line i's top is, from the node's top-left.
    [[nodiscard]] float lineTop(std::size_t i) const noexcept { return kPad + static_cast<float>(i) * lineHeight(); }
    // The visual line at y (from the node's top), clamped to the lines there are.
    [[nodiscard]] std::size_t lineAt(float y) const noexcept {
        const float f = std::floor((y - kPad + kGap * 0.5f) / lineHeight());
        if (!(f > 0.0f)) return 0;
        return std::min(static_cast<std::size_t>(f), lineCount() - 1);
    }

    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        const std::size_t n = lineCount();
        float w = c.max_width_;
        if (!(w < 50000.0f)) {   // unbounded: as wide as the widest line (rare)
            w = 0.0f;
            for (const auto& sg : st_.segments)
                w = std::max(w, fbx::xrender::FontManager::measureText(st_.text.substr(sg.start, sg.end - sg.start), fs_));
            w += 2.0f * kPad + 2.0f + st_.gutter;
        }
        const float h = 2.0f * kPad + static_cast<float>(n) * fs_ + static_cast<float>(n - 1) * kGap;
        return c.clamp({w, h});
    }

    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        // The lines inside the window (the scroll view's offset is in o).
        int win_w = 0, win_h = 0;
        XApplication::windowSize(win_w, win_h);
        const float bottom = win_h > 0 ? static_cast<float>(win_h) : 1e9f;
        const std::size_t n = lineCount();
        const std::size_t first = lineAt(-o.y_);
        if (st_.numbers && !st_.placeholder) paintNumbers(dl, o, first, bottom);
        // Scrolled sideways, the text stays clear of the numbers and the other edge.
        std::optional<ClipScope> clip;
        if (!st_.wrap) clip.emplace(dl, fbx::shared::ScissorData{o.x_ + st_.gutter, std::max(0.0f, o.y_), std::max(0.0f, size_.width_ - st_.gutter),
                                                                 std::max(0.0f, std::min(bottom, o.y_ + size_.height_) - std::max(0.0f, o.y_))});
        for (std::size_t i = first; i < n; ++i) {
            const float y = o.y_ + lineTop(i);
            if (y > bottom) break;
            const WrapSegment sg = i < st_.segments.size() ? st_.segments[i] : WrapSegment{0, 0, false};
            if (!st_.placeholder) paintMarks(dl, sg, o.x_ + textX(), y);
            RenderTextField tf(fs_);
            tf.setDisplay(st_.text.substr(sg.start, sg.end - sg.start));
            const bool caret_here = st_.focused && !st_.placeholder && caretOn(i);
            tf.setFocused(caret_here);
            tf.setCursorIndex(caret_here ? st_.cursor - sg.start : 0);
            tf.setPreedit(caret_here ? st_.preedit : std::string{});
            const std::size_t lo = std::max(st_.sel_b, sg.start), hi = std::min(st_.sel_e, sg.end);
            tf.setSelection(!st_.placeholder && hi > lo ? lo - sg.start : 0, !st_.placeholder && hi > lo ? hi - sg.start : 0);
            tf.setColors(st_.text_c, st_.caret_c, st_.sel_c);
            if (st_.highlighter && !st_.placeholder) tf.setColoured(coloursOf(i));
            tf.paintSelf(dl, {o.x_ + textX(), y});
            // (After a folded line: there's more.)
            if (!st_.folds.empty() && foldedAt(i) && (i + 1 == n || st_.line_of[i + 1] != st_.line_of[i])) {
                Color c = st_.text_c;
                c.a *= 0.55f;
                text(dl, o.x_ + textX() + fbx::xrender::FontManager::measureText(st_.text.substr(sg.start, sg.end - sg.start), fs_) + 6.0f, y, fs_, "\u2026", c);
            }
        }
    }
    // Whether visual line i's line is folded; and where that line starts, if it has a block.
    [[nodiscard]] bool foldedAt(std::size_t i) const noexcept {
        return i < st_.line_of.size() && std::binary_search(st_.folds.begin(), st_.folds.end(), st_.line_start[st_.line_of[i]]);
    }
    [[nodiscard]] std::optional<std::size_t> blockAt(std::size_t i) const noexcept {
        if (!st_.folding || i >= st_.line_of.size()) return std::nullopt;
        const std::size_t at = st_.line_start[st_.line_of[i]];
        return foldEnd(st_.text, at) != 0 ? std::optional(at) : std::nullopt;
    }

    // The lines inside the window, as paintSelf draws them (with the preedit
    // on the caret's line). For FBX_UI_DUMP.
    [[nodiscard]] std::vector<TextLine> visibleLines() const override {
        std::vector<TextLine> out;
        int win_w = 0, win_h = 0;
        XApplication::windowSize(win_w, win_h);
        const float bottom = win_h > 0 ? static_cast<float>(win_h) : 1e9f;
        const Offset o = getAbsoluteOffset();
        for (std::size_t i = lineAt(-o.y_); i < st_.segments.size(); ++i) {
            const float y = lineTop(i);
            if (o.y_ + y > bottom) break;
            const WrapSegment& sg = st_.segments[i];
            std::string t = st_.text.substr(sg.start, sg.end - sg.start);
            if (st_.focused && caretOn(i) && !st_.preedit.empty())
                t.insert(std::min(st_.cursor - sg.start, t.size()), st_.preedit);
            out.push_back({{textX(), y}, std::move(t)});
        }
        return out;
    }

    // Is the caret on visual line i? At a line's end it stays there only if the line
    // ends in a newline or is the last; a soft wrap hands it to the next (column 0).
    [[nodiscard]] bool caretOn(std::size_t i) const noexcept {
        if (i >= st_.segments.size()) return i == 0;
        const WrapSegment& sg = st_.segments[i];
        if (st_.cursor >= sg.start && st_.cursor < sg.end) return true;
        if (st_.cursor == sg.end) return sg.newline || i + 1 == st_.segments.size();
        return false;
    }

private:
    static void text(fbx::xrender::DisplayList& dl, float x, float y, float fs, const std::string& s, Color c) {
        RenderTextField tf(fs);
        tf.setDisplay(s);
        tf.setColors(c, c, c);
        tf.paintSelf(dl, {x, y});
    }
    // What's marked of one visual line.
    void paintMarks(fbx::xrender::DisplayList& dl, const WrapSegment& sg, float x, float y) const {
        const std::size_t line_end = std::min(sg.end, st_.text.size());
        for (const auto& [from, to] : st_.marks) {
            const std::size_t b = std::max(from, sg.start), e = std::min(to, line_end);
            const bool caret = from == to;
            if (caret ? from < sg.start || from > line_end || (from == line_end && !sg.newline && sg.end < st_.text.size()) : b >= e) continue;
            const std::string before = st_.text.substr(sg.start, b - sg.start);
            const float left = fbx::xrender::FontManager::measureText(before, fs_);
            fbx::shared::RectData r{};
            r.x_ = x + left; r.y_ = y - kGap * 0.5f; r.height_ = lineHeight();
            r.width_ = fbx::xrender::FontManager::measureText(before + st_.text.substr(b, e - b), fs_) - left;
            r.r_ = st_.text_c.r; r.g_ = st_.text_c.g; r.b_ = st_.text_c.b; r.a_ = 0.18f;
            if (caret) r.width_ = 2.0f, r.r_ = st_.caret_c.r, r.g_ = st_.caret_c.g, r.b_ = st_.caret_c.b, r.a_ = 1.0f;
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
        }
    }
    void paintNumbers(fbx::xrender::DisplayList& dl, Offset o, std::size_t first, float bottom) {
        const std::size_t n = std::min(st_.segments.size(), st_.line_of.size());
        const uint32_t caret_line = lineHolding(st_.cursor);
        const float right = o.x_ + kPad + st_.gutter - kNumberGap - foldRoom();
        for (std::size_t i = first; i < n; ++i) {
            const float y = o.y_ + lineTop(i);
            if (y > bottom) break;
            const bool here = st_.line_of[i] == caret_line;
            if (here) {
                fbx::shared::RectData r{};
                r.x_ = o.x_; r.y_ = y - kGap * 0.5f; r.width_ = size_.width_; r.height_ = lineHeight();
                r.r_ = st_.text_c.r; r.g_ = st_.text_c.g; r.b_ = st_.text_c.b; r.a_ = 0.06f;
                dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
            }
            const bool goes_on = i > 0 && st_.line_of[i - 1] == st_.line_of[i];   // the rest of a wrapped line
            paintLineMark(dl, st_.line_of[i], goes_on, right + 4.0f, y - kGap * 0.5f);
            if (goes_on) continue;
            const std::string s = std::to_string(st_.line_of[i] + 1);
            Color c = st_.text_c;
            if (!here) c.a *= 0.55f;
            text(dl, right - fbx::xrender::FontManager::measureText(s, fs_), y, fs_, s, c);
            if (blockAt(i)) text(dl, right + kNumberGap, y, fs_, foldedAt(i) ? "\u25B8" : "\u25BE", c);
        }
    }
    // Told apart by their shapes too: new lines a whole bar, changed ones a broken one, and
    // where some were removed a short line across, between the two that are left.
    void paintLineMark(fbx::xrender::DisplayList& dl, uint32_t line, bool goes_on, float x, float y) const {
        using Mark = MultilineTextInputWidget::LineMark;
        const auto box = [&](Mark m, float top, float width, float height) {
            const Color& c = st_.line_mark_c[static_cast<std::size_t>(m)];
            fbx::shared::RectData r{};
            r.x_ = x; r.y_ = top; r.width_ = width; r.height_ = height;
            r.r_ = c.r; r.g_ = c.g; r.b_ = c.b; r.a_ = c.a;
            dl.addCommand(fbx::shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
        };
        auto it = std::upper_bound(st_.line_marks.begin(), st_.line_marks.end(), line, [](uint32_t l, const auto& m) { return l < m.line; });
        const float h = lineHeight();
        // (Lines can be gone above one that's new: both are looked at.)
        for (int back = 0; back < 2 && it != st_.line_marks.begin(); ++back) {
            const auto& m = *--it;
            if (m.mark == Mark::Removed) {
                if (m.line == line && !goes_on) box(m.mark, y - 1.0f, 7.0f, 2.0f);
            } else if (line - m.line < m.lines) {
                if (m.mark == Mark::Added) box(m.mark, y, 3.0f, h);
                else box(m.mark, y + 1.0f, 3.0f, h * 0.5f - 2.0f), box(m.mark, y + h * 0.5f + 1.0f, 3.0f, h * 0.5f - 2.0f);
            }
        }
    }
    // The logical line byte i is on.
    [[nodiscard]] uint32_t lineHolding(std::size_t i) const noexcept {
        const auto it = std::upper_bound(st_.line_start.begin(), st_.line_start.end(), i);
        return it == st_.line_start.begin() ? 0 : static_cast<uint32_t>(it - st_.line_start.begin() - 1);
    }
    [[nodiscard]] std::string_view logicalLine(std::size_t l) const noexcept {
        const std::size_t b = st_.line_start[l];
        const std::size_t e = l + 1 < st_.line_start.size() ? st_.line_start[l + 1] - 1 : st_.text.size();
        return std::string_view(st_.text).substr(b, e - b);
    }
    // Visual line i's pieces in their colours. What the lines above it leave open (a
    // comment) is worked out once and kept (line_state) until an edit above.
    [[nodiscard]] std::vector<RenderTextField::Coloured> coloursOf(std::size_t i) {
        std::vector<RenderTextField::Coloured> out;
        if (i >= st_.line_of.size()) return out;
        const std::size_t l = st_.line_of[i];
        if (st_.line_state.empty()) st_.line_state.push_back(0);
        while (st_.line_state.size() <= l) {
            spans_.clear();
            st_.line_state.push_back(st_.highlighter(st_.line_state.back(), logicalLine(st_.line_state.size() - 1), spans_));
        }
        spans_.clear();
        (void)st_.highlighter(st_.line_state[l], logicalLine(l), spans_);
        const std::size_t b = st_.segments[i].start - st_.line_start[l], e = st_.segments[i].end - st_.line_start[l];
        for (const TextSpan& s : spans_)
            if (s.style != TextStyle::Plain && s.end > b && s.begin < e)
                out.push_back({std::max<std::size_t>(s.begin, b) - b, std::min<std::size_t>(s.end, e) - b,
                               st_.style_c[static_cast<std::size_t>(s.style)]});
        return out;
    }

public:
    static constexpr float kNumberGap = 12.0f;   // between the numbers and the text
    [[nodiscard]] float foldRoom() const noexcept { return st_.folding ? fs_ : 0.0f; }   // for the arrows, there too
private:
    float fs_;
    float scroll_x_{0.0f};
    std::vector<TextSpan> spans_;
    State st_;
};

class MultilineTextInputElement : public Element {
public:
    explicit MultilineTextInputElement(std::shared_ptr<MultilineTextInputWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        edit_.text = given_ = widget->text();
        edit_.cursor = edit_.anchor = edit_.text.size();
        fs_   = widget->fontSize() * textScale();
        renderNode_ = std::make_shared<RenderEditorLines>(fs_);
        renderNode_->setCursor(CursorShape::Text);
        apply_widget_props(renderNode_, widget_);
        adoptOptions(*widget);
        // A field made after the app started (a form, a dialog) takes the theme
        // now: until the next theme change it would keep no colours of its own.
        onThemeChanged(ThemeManager::getInstance().getCurrentTheme());
    }
    void syncState() noexcept override {
        Element::syncState();
        // Adopt a value the app set on the live editor (see TextInputElement).
        auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        adoptText(*w);
        adoptFontSize(*w);
        adoptOptions(*w);
        refresh();   // change-detected: keeps the caret in step with focus
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        std::weak_ptr<Element> weak = shared_from_this();
        w->setFocusHook([weak]() { if (auto e = weak.lock()) XApplication::requestFocus(e); });
        installEditHooks(*w);
        if (w->autofocus()) XApplication::requestFocus(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        widget_ = std::move(newWidget);
        auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        adoptText(*w);
        std::weak_ptr<Element> weak = shared_from_this();
        w->setFocusHook([weak]() { if (auto e = weak.lock()) XApplication::requestFocus(e); });
        installEditHooks(*w);
        adoptFontSize(*w);
        adoptOptions(*w);
        apply_widget_props(renderNode_, widget_);
        refresh(/*force=*/true);
    }
    // As a one-line field's: what was typed, what can be undone and the caret stay, unless the
    // new widget was given another text than the one before it.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        if (widget_->hasBackground() && !next->hasBackground()) return false;   // (its own fill comes with the theme)
        const auto w = std::static_pointer_cast<MultilineTextInputWidget>(next);
        const auto was = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        std::string given = w->text();
        if (given == given_) w->setText(edit_.text);
        given_ = std::move(given);
        // (Another highlighter can't be told from the same one made again. What the lines were
        // coloured by is worked out anew: an editor of long texts is best kept in a member.)
        if (w->highlighter() || was->highlighter()) highlighter_version_ = w->highlighterVersion() + 1;
        update(next);
        w->noteCaret({edit_.cursor, edit_.anchor});
        return true;
    }
    void onFocused() noexcept override { imeOn(); }
    void unmount() noexcept override { imeLeave(this); renderNode_->clearChildren(); parent_.reset(); }

    [[nodiscard]] bool wantsTabKey() const noexcept override {
        auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        return w && !w->readOnly() && !w->tabText().empty();
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (keyForHidden(event, renderNode_)) return false;
        const bool keyed = event.type_ == shared::InputEventType::KeyPress ||
                           event.type_ == shared::InputEventType::ImeCommit;
        if (keyed) reveal_ = true;   // a key moves the caret: keep it in view
        const bool used = handleInput(event);
        if (reveal_) revealCaret();
        reportCaret();
        return used;
    }

    [[nodiscard]] bool handleInput(const shared::InputMessage& event) noexcept {
        if (read_only_ && !allowedReadOnly(event)) return false;   // on to the app's shortcuts
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            XApplication::requestFocus(shared_from_this());
            imeOn();   // the system default input method (off, read-only)
            goal_valid_ = false;   // a click sets a new horizontal goal
            last_kind_ = EditKind::Boundary;   // and ends the current undo group
            // Snapshot the line geometry now (nodes still carry valid offsets); a
            // press-drag reuses the snapshot so it survives the rebuilds in refresh().
            snapshotLineGeometry();
            if (foldAtClick(static_cast<float>(event.value_a_), static_cast<float>(event.value_b_))) return true;
            std::size_t idx = indexFromClick(static_cast<float>(event.value_a_),
                                             static_cast<float>(event.value_b_));
            int clicks = countClicks(idx);
            if (clicks == 2) {          // double-click → select word; drag by word
                auto r = edit_.wordBounds(idx);
                edit_.anchor = r.begin; edit_.cursor = r.end;
                sel_lo_ = r.begin; sel_hi_ = r.end; drag_mode_ = DragMode::Word;
            } else if (clicks >= 3) {   // triple-click → select line; drag by line
                std::size_t a = edit_.lineStart(idx), b = edit_.lineEnd(idx);
                edit_.anchor = a; edit_.cursor = b;
                sel_lo_ = a; sel_hi_ = b; drag_mode_ = DragMode::Line;
            } else {                    // single click → caret; drag by character
                edit_.setCursor(idx, (event.modifiers_ & 1)); drag_mode_ = DragMode::Char;
            }
            XApplication::capturePointer(shared_from_this());   // capture for any drag
            refresh();
            return true;
        } else if (event.type_ == shared::InputEventType::MouseMove) {
            if (XApplication::getPointerCapture().get() == this) {
                goal_valid_ = false;
                last_kind_ = EditKind::Boundary;
                std::size_t idx = indexFromClick(static_cast<float>(event.value_a_),
                                                 static_cast<float>(event.value_b_));
                if (drag_mode_ == DragMode::Char) edit_.setCursor(idx, /*extend=*/true);
                else                              extendByUnit(idx);
                refresh();
                revealSideways();
                return true;
            }
            return Element::handleEvent(event);
        } else if (const auto across = turnedAcross(event); across && !linesNode().state().wrap) {
            auto& node = linesNode();                  // Shift+wheel, or across on a touchpad
            const float most = std::max(node.scrollX(), node.widestShown() + kSideMargin - node.viewWidth());
            node.setScrollX(std::min(node.scrollX() + static_cast<float>(across) / shared::kWheelNotch * 40.0f, std::max(0.0f, most)));
            XApplication::requestFrame();
            return true;
        } else if (event.type_ == shared::InputEventType::ImePreedit) {
            if (!ime_text_.take(event)) return true;   // (more of it follows)
            preedit_ = ime_text_.text();
            refresh();
            return true;
        } else if (event.type_ == shared::InputEventType::ImeQuery) {
            const auto& node = linesNode();
            const Offset o = renderNode_->getAbsoluteOffset();
            imeAnswer(event.value_a_, edit_,
                      {o.x_ + node.textX() + (segments_.empty() ? 0.0f : caretX()), o.y_ + node.lineTop(caretSegmentIndex(edit_.cursor))},
                      node.lineHeight());
            return true;
        } else if (event.type_ == shared::InputEventType::ImeCommit) {
            preedit_.clear();
            if (!ime_text_.take(event)) return true;
            if (!ime_text_.text().empty()) {
                undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                imeInsert(edit_, ime_text_);
                commitEdit();
            }
            return true;
        } else if (event.type_ == shared::InputEventType::KeyPress && event.value_b_ != 0) {
            const bool ctrl  = (event.modifiers_ & 2);
            const bool shift = (event.modifiers_ & 1);
            const int  kc    = event.value_a_;   // Linux evdev keycode
            if (kc != 103 && kc != 108 && kc != 104 && kc != 109) goal_valid_ = false;  // any non-vertical key drops the goal x
            if (isUndoKey(ctrl, shift, kc)) {
                if (applyUndo(history_, edit_)) commitEdit();
                last_kind_ = EditKind::Boundary; return true;
            } else if (isRedoKey(ctrl, shift, kc)) {
                if (applyRedo(history_, edit_)) commitEdit();
                last_kind_ = EditKind::Boundary; return true;
            } else if (ctrl && shift && (kc == 26 || kc == 27) && linesNode().state().folding) {   // Ctrl+Shift+[ and ]
                foldHere(kc == 26);
                return true;
            } else if (kc == 1) {                // Esc: the app's (XApplication::setOnEscape)
                return false;
            } else if (ctrl && kc == 46) {       // Ctrl+C
                if (auto bus = XApplication::getBus())
                    Clipboard::setString(*bus, edit_.hasSelection() ? edit_.selectedText() : edit_.text);
                return true;
            } else if (ctrl && kc == 45) {       // Ctrl+X
                if (edit_.hasSelection()) {
                    if (auto bus = XApplication::getBus()) Clipboard::setString(*bus, edit_.selectedText());
                    undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                    edit_.deleteSelection();
                    commitEdit();
                }
                return true;
            } else if (ctrl && kc == 47) {       // Ctrl+V
                undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                if (auto bus = XApplication::getBus())
                    Clipboard::getString(*bus, [this, there = weak_from_this()](const std::string& pasted) {
                        if (there.expired()) return;   // (closed meanwhile)
                        // (With Windows' line ends, in a text that has none: as the text has them.)
                        std::string lines = pasted;
                        if (edit_.text.find('\r') == std::string::npos) (void)takeDosEnds(lines);
                        edit_.insert(lines); commitEdit();
                    });
                return true;
            } else if (ctrl && kc == 30) {       // Ctrl+A
                edit_.selectAll(); last_kind_ = EditKind::Boundary; refresh(); return true;
            } else if (typing(event.modifiers_) && appTyped(kc, event.char_value_)) {
                last_kind_ = EditKind::Boundary; return true;
            } else if (kc == 28 || kc == 96) {   // Return / KP-Enter
                if (ctrl) {   // Ctrl+Return submits; plain Return inserts a newline
                    auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
                    if (const auto& cb = w->onSubmit()) cb(edit_.text);
                } else {
                    undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                    auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
                    edit_.insert('\n' + (w->autoIndent() ? indentBefore(edit_.selBegin()) : std::string{}));
                    commitEdit();
                }
                return true;
            } else if (kc == 15 && !ctrl) {      // Tab (when it's the field's: wantsTabKey)
                auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
                if (w->tabText().empty()) return false;
                undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                edit_.insert(w->tabText());
                commitEdit();
                return true;
            } else if (ctrl && (kc == 105 || kc == 106 || kc == 102 || kc == 107)) {   // by word, or to the text's start or end
                edit_.setCursor(kc == 105 ? edit_.wordBefore(edit_.cursor) : kc == 106 ? edit_.wordAfter(edit_.cursor)
                                : kc == 102 ? 0 : edit_.text.size(), shift);
                last_kind_ = EditKind::Boundary; refresh(); return true;
            } else if (ctrl && (kc == 14 || kc == 111)) {    // Ctrl+Backspace, Ctrl+Delete — a word
                undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                kc == 14 ? edit_.deleteWordBefore() : edit_.deleteWordAfter();
                commitEdit(); return true;
            } else if (!ctrl && (kc == 104 || kc == 109)) {  // Page Up, Page Down
                visualMove((kc == 104 ? -1 : 1) * pageLines(), shift);
                last_kind_ = EditKind::Boundary; refresh(); return true;
            } else if (kc == 105) { edit_.moveLeft(shift);  last_kind_ = EditKind::Boundary; refresh(); return true; }  // ←
            else if   (kc == 106) { edit_.moveRight(shift); last_kind_ = EditKind::Boundary; refresh(); return true; }  // →
            else if   (kc == 103) { visualMove(-1, shift);  last_kind_ = EditKind::Boundary; refresh(); return true; }  // ↑
            else if   (kc == 108) { visualMove(+1, shift);  last_kind_ = EditKind::Boundary; refresh(); return true; }  // ↓
            else if   (kc == 102) { visualHome(shift);      last_kind_ = EditKind::Boundary; refresh(); return true; }  // Home
            else if   (kc == 107) { visualEnd(shift);       last_kind_ = EditKind::Boundary; refresh(); return true; }  // End
            else if   (kc == 14)  { undoCheckpoint(history_, edit_, EditKind::Delete, last_kind_);
                                    edit_.backspace();      commitEdit(); return true; }  // Backspace
            else if   (kc == 111) { undoCheckpoint(history_, edit_, EditKind::Delete, last_kind_);
                                    edit_.deleteForward();  commitEdit(); return true; }  // Delete
            else if   (event.char_value_ != 0 && typing(event.modifiers_)) {                                          // Printable
                const uint32_t cp = static_cast<uint32_t>(event.char_value_);
                const char ch = cp < 0x80 ? static_cast<char>(cp) : '\0';
                EditKind k = (ch == ' ' || ch == '\t') ? EditKind::Boundary : EditKind::Insert;
                expandReplacement(edit_, history_, last_kind_, ch);
                undoCheckpoint(history_, edit_, k, last_kind_);
                edit_.insert(utf8Of(cp));
                commitEdit();
                return true;
            }
            return true;
        }
        return Element::handleEvent(event);
    }

    void onThemeChanged(const Theme& theme) noexcept override {
        text_color_        = theme.text;
        caret_color_       = theme.text;
        selection_color_   = Color{theme.accent.r, theme.accent.g, theme.accent.b, 0.4f};
        placeholder_color_ = Color{theme.text.r, theme.text.g, theme.text.b, 0.4f};
        if (!widget_->hasBackground()) { renderNode_->setBackgroundColor(theme.surface); renderNode_->setFieldFill(); }
        refresh(/*force=*/true);
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        bool is_focused = (XApplication::getFocusedElement().get() == this);
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = read_only_ ? "StaticText" : "TextArea", .label = renderNode_->accessibilityLabel(), .value = edit_.text,
            .focused = is_focused,
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }

private:
    // In a read-only field: what may still be done. Selecting (mouse, Shift+arrows,
    // Home, End, Ctrl+A) and copying (Ctrl+C); key releases and the mouse go on as
    // usual. Typing, deleting, pasting, undo, Return and the input method don't.
    [[nodiscard]] static bool allowedReadOnly(const shared::InputMessage& event) noexcept {
        using T = shared::InputEventType;
        if (event.type_ == T::ImePreedit || event.type_ == T::ImeCommit) return false;
        if (event.type_ != T::KeyPress || event.value_b_ == 0) return true;
        const int kc = event.value_a_;
        const bool ctrl = (event.modifiers_ & 2) != 0;
        if (ctrl) return kc == 46 || kc == 30 || kc == 105 || kc == 106 || kc == 102 || kc == 107;   // Ctrl+C, Ctrl+A, and moving
        return kc == 1 || kc == 105 || kc == 106 || kc == 103 || kc == 108 || kc == 102 || kc == 107;   // ← → ↑ ↓ Home End
    }

    // The keyboard came here: the input method on, or off in a read-only field. (It
    // is this field's either way, so one going away elsewhere leaves it alone.)
    void imeOn() noexcept {
        if (!read_only_) { imeActivate(this, 0, false); return; }
        g_ime_field = this;
        imeDeactivate();
    }

    // Adopt a value the app set on the live field. The caret goes to the end; but in a
    // read-only field, text added at the end keeps the selection, and a field
    // scrolled to its bottom stays there (a log, a transcript).
    void adoptText(const MultilineTextInputWidget& w) noexcept {
        if (w.text() == edit_.text) return;
        const bool appended = w.readOnly() && w.text().size() > edit_.text.size() &&
                              w.text().compare(0, edit_.text.size(), edit_.text) == 0;
        RenderScrollView* sv = appended ? scrollView() : nullptr;
        const bool follow = sv && sv->atEnd(+1.0f);
        edit_.text = w.text();
        if (!appended) edit_.cursor = edit_.anchor = edit_.text.size();
        ++text_version_;
        if (follow) {
            sv->setScrollY(std::numeric_limits<float>::max());   // its layout clamps it to the new bottom
            XApplication::requestFrame();
        }
    }

    // Whether the app does what this key would (setOnTyping).
    [[nodiscard]] bool appTyped(int kc, int64_t character) noexcept {
        const auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        if (!w->onTyping() || !preedit_.empty()) return false;
        const char32_t c = kc == 28 || kc == 96 ? U'\n' : kc == 14 ? U'\b'
                         : kc == 15 || kc == 111 || character < 32 ? U'\0' : static_cast<char32_t>(character);
        if (c == U'\0') return false;
        const auto cb = w->onTyping();                         // (it may set another)
        return cb(c);
    }

    // The leading spaces and tabs of the line holding byte i, up to i.
    [[nodiscard]] std::string indentBefore(std::size_t i) const {
        const std::string& t = edit_.text;
        std::size_t ls = i == 0 ? 0 : t.rfind('\n', i - 1);
        ls = ls == std::string::npos ? 0 : (i == 0 ? 0 : ls + 1);
        std::size_t e = ls;
        while (e < i && (t[e] == ' ' || t[e] == '\t')) ++e;
        return t.substr(ls, e - ls);
    }

    MultilineTextInputWidget::Session swapSession(MultilineTextInputWidget::Session next) {
        auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        if (!preedit_.empty()) {   // half a syllable belongs to the text it was typed into
            const std::string typed = std::exchange(preedit_, {});
            undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
            edit_.insert(typed);
            commitEdit();
            if (g_ime_field == this) imeActivate(this, 0, false);   // the input method drops its copy
        }
        auto& node = linesNode();
        RenderScrollView* sv = scrollView();
        MultilineTextInputWidget::Session old{std::move(edit_), std::move(history_), node.scrollX(), sv ? sv->getScrollY() : 0.0f, std::move(folds_)};
        folds_ = foldsAfter(next.folds, next.edit.text, next.edit.text);   // (those that still are)
        folds_of_other_ = true;
        edit_ = std::move(next.edit);
        edit_.clamp();
        history_ = std::move(next.history);
        goal_valid_ = false;
        last_kind_ = EditKind::Boundary;
        reveal_ = false;
        ++text_version_;
        w->setText(edit_.text);
        refresh(/*force=*/true);
        node.setScrollX(next.scroll_x);
        if (sv) sv->setScrollY(next.scroll_y);                      // (its layout clamps it)
        reportCaret();
        XApplication::requestFrame();
        return old;
    }

    void installEditHooks(MultilineTextInputWidget& w) {
        std::weak_ptr<Element> weak = shared_from_this();
        auto self = [weak]() {
            return std::static_pointer_cast<MultilineTextInputElement>(weak.lock());
        };
        if (auto s = w.takeWaiting()) (void)swapSession(std::move(*s));
        w.setSwapHook([self, widget = &w](MultilineTextInputWidget::Session next) {
            if (auto e = self()) return e->swapSession(std::move(next));
            // Its element is gone (another page is in its place): `next` waits for the one
            // to come, as before the first. (Dropped, the text of a file closed since came
            // back under the next one's name.)
            auto* const field = widget;
            field->setSwapHook(nullptr);                       // (this function, and all it holds)
            return field->swapSession(std::move(next));
        });
        w.setEditHooks(
            [self](std::size_t anchor, std::size_t cursor) {
                if (auto e = self()) {
                    e->edit_.anchor = anchor; e->edit_.cursor = cursor; e->edit_.clamp();
                    e->goal_valid_ = false; e->last_kind_ = EditKind::Boundary;
                    e->reveal_ = true;
                    e->refresh(); e->revealCaret(); e->reportCaret();
                    XApplication::requestFrame();
                }
            },
            [self](std::size_t begin, std::size_t end, const std::string& s) {
                if (auto e = self()) {
                    undoCheckpoint(e->history_, e->edit_, EditKind::Boundary, e->last_kind_);
                    e->edit_.anchor = begin; e->edit_.cursor = end; e->edit_.clamp();
                    e->edit_.insert(s);
                    e->last_kind_ = EditKind::Boundary;
                    e->reveal_ = true;
                    e->commitEdit(); e->revealCaret(); e->reportCaret();
                    XApplication::requestFrame();
                }
            });
    }

    // A size the app set (zoom): the lines are drawn and wrapped at it from now on.
    void adoptFontSize(const MultilineTextInputWidget& w) noexcept {
        if (w.fontSize() * textScale() == fs_ || !(w.fontSize() > 0.0f)) return;
        fs_ = w.fontSize() * textScale();
        linesNode().setFontSize(fs_);
        refresh(/*force=*/true);
    }

    // Line numbers, wrapping and colours, as the app has them now.
    void adoptOptions(const MultilineTextInputWidget& w) noexcept {
        auto& st = linesNode().state();
        if (st.marks != w.marks()) st.marks = w.marks();
        if (st.line_marks != w.lineMarks()) st.line_marks = w.lineMarks();
        const bool colours = w.highlighterVersion() != highlighter_version_;
        const bool folding = w.folding() && w.lineNumbers();
        if (!colours && st.numbers == w.lineNumbers() && st.folding == folding && st.wrap == w.wrap() && read_only_ == w.readOnly()) return;
        st.folding = folding;
        if (!folding) folds_.clear();
        read_only_ = w.readOnly();
        st.numbers = w.lineNumbers();
        st.wrap = w.wrap();
        if (st.wrap) linesNode().setScrollX(0.0f);
        if (colours) {
            highlighter_version_ = w.highlighterVersion();
            st.highlighter = w.highlighter();
            st.line_state.clear();
        }
        refresh(/*force=*/true);
    }

    // ── Folding ──
    void setFold(std::size_t line, bool on) noexcept {
        const auto it = std::lower_bound(folds_.begin(), folds_.end(), line);
        const bool is = it != folds_.end() && *it == line;
        if (is == on) return;
        if (on) {
            const std::size_t end = foldEnd(edit_.text, line), stays = std::min(edit_.text.find('\n', line), edit_.text.size());
            if (end == 0) return;
            folds_.insert(it, line);
            // What was selected or typed at in there: at the end of the line that stays.
            for (std::size_t* c : {&edit_.cursor, &edit_.anchor})
                if (*c > stays && *c <= end) *c = stays;
        } else {
            folds_.erase(it);
        }
        ++text_version_;      // (wrapped anew)
        refresh();
        reportCaret();
        XApplication::requestFrame();
    }
    // The arrow beside a line, pressed.
    [[nodiscard]] bool foldAtClick(float x, float y) noexcept {
        const auto& node = linesNode();
        const float from = drag_origin_.x_ + RenderEditorLines::kPad + node.state().gutter - node.foldRoom() - 4.0f;
        if (!node.state().folding || x < from || x >= from + node.foldRoom() + 4.0f) return false;
        const std::size_t i = node.lineAt(y - drag_origin_.y_);
        const auto line = node.blockAt(i);
        if (line) setFold(*line, !node.foldedAt(i));
        return line.has_value();
    }
    // The caret's line, or the nearest above it whose block it's in; opened: the caret's own.
    void foldHere(bool fold) noexcept {
        std::size_t at = edit_.lineStart(edit_.cursor);
        if (!fold) return setFold(at, false);
        const std::size_t caret = at;
        for (;;) {
            const std::size_t end = foldEnd(edit_.text, at);
            if (end != 0 && (at == caret || end >= caret) && !std::binary_search(folds_.begin(), folds_.end(), at)) return setFold(at, true);
            if (at == 0) return;
            at = edit_.lineStart(at - 1);
        }
    }
    // Before the text is shown: the folds follow an edit, and one opens where the caret went.
    void keepFolds() noexcept {
        if (folds_.empty()) { folds_of_other_ = false; return; }
        const auto& st = linesNode().state();
        if (wrapped_version_ != text_version_ && !std::exchange(folds_of_other_, false) && !st.placeholder && st.text != edit_.text)
            folds_ = foldsAfter(folds_, st.text, edit_.text);
        const auto opened = std::erase_if(folds_, [&](std::size_t line) {
            const std::size_t end = foldEnd(edit_.text, line), stays = std::min(edit_.text.find('\n', line), edit_.text.size());
            return edit_.cursor > stays && edit_.cursor <= end;
        });
        if (opened) ++text_version_;
    }

    // Tell the widget (and its onCaret) where the caret went, when it moved.
    void reportCaret() noexcept {
        auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
        if (!w) return;
        const MultilineTextInputWidget::Caret c{edit_.cursor, edit_.anchor};
        const auto was = w->caret();
        if (c.cursor == was.cursor && c.anchor == was.anchor) return;
        w->noteCaret(c);
        if (const auto& cb = w->onCaret()) cb(c);
    }

    // Scroll the nearest scroll view around the field so the caret's line shows, a
    // line clear of its edges when it can. Its layout clamps what is set here.
    [[nodiscard]] RenderScrollView* scrollView() const noexcept {
        for (auto n = renderNode_->parent(); n; n = n->parent())
            if (auto* sv = dynamic_cast<RenderScrollView*>(n.get())) return sv;
        return nullptr;
    }
    // Unwrapped, the caret's place in its line is kept in view too.
    void revealSideways() noexcept {
        auto& node = linesNode();
        if (node.state().wrap || segments_.empty() || !(node.viewWidth() > 2.0f * kSideMargin)) return;
        const float x = caretX(), from = node.scrollX();
        if (x < from + kSideMargin) node.setScrollX(x - kSideMargin);
        else if (x > from + node.viewWidth() - kSideMargin) node.setScrollX(x - node.viewWidth() + kSideMargin);
        if (node.scrollX() != from) XApplication::requestFrame();
    }
    void revealCaret() noexcept {
        reveal_ = false;
        revealSideways();
        RenderScrollView* sv = scrollView();
        if (!sv || segments_.empty()) return;
        const float view_h = sv->getSize().height_;
        if (!(view_h > 0.0f)) return;
        const auto& node = linesNode();
        const float lh = node.lineHeight();
        const float top = renderNode_->getAbsoluteOffset().y_ + node.lineTop(caretSegmentIndex(edit_.cursor));
        const float view_top = sv->getAbsoluteOffset().y_;
        const float margin = view_h > 4.0f * lh ? lh : 0.0f;
        float delta = 0.0f;
        if (top < view_top + margin)
            delta = top - (view_top + margin);
        else if (top + lh > view_top + view_h - margin)
            delta = top + lh - (view_top + view_h - margin);
        if (delta == 0.0f) return;
        sv->setScrollY(sv->getScrollY() + delta);
        XApplication::requestFrame();
    }

    void commitEdit() noexcept {
        goal_valid_ = false;   // a text edit moves the caret horizontally
        ++text_version_;
        if (auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_)) {
            w->setText(edit_.text);
            refresh();
            if (const auto& cb = w->onChange()) cb(edit_.text);
        }
    }
    [[nodiscard]] RenderEditorLines& linesNode() const noexcept {
        return *std::static_pointer_cast<RenderEditorLines>(renderNode_);
    }
    // Where the text is on screen, as a press finds it: a drag maps against the same.
    void snapshotLineGeometry() noexcept { drag_origin_ = renderNode_->getAbsoluteOffset(); }
    // Byte index at (cx,cy): the visual line under cy (clamped), then cx within it.
    [[nodiscard]] std::size_t indexFromClick(float cx, float cy) const noexcept {
        if (segments_.empty()) return 0;
        const auto& node = linesNode();
        const WrapSegment& g = segments_[std::min(node.lineAt(cy - drag_origin_.y_), segments_.size() - 1)];
        std::string lineText = edit_.text.substr(g.start, g.end - g.start);
        const float x = cx - drag_origin_.x_;
        if (node.state().gutter > 0.0f && x < node.state().gutter) return g.start;   // on the numbers
        return g.start + indexFromX(lineText, x - node.textX(), fs_);
    }
    void mapCaret(float cx, float cy, bool extend) noexcept {
        edit_.setCursor(indexFromClick(cx, cy), extend);
    }
    int countClicks(std::size_t idx) noexcept {
        auto now = std::chrono::steady_clock::now();
        bool quick = (now - last_click_) < std::chrono::milliseconds(400);
        bool same  = (idx == last_click_idx_);
        click_count_ = (quick && same && click_count_ < 3) ? click_count_ + 1 : 1;
        last_click_ = now; last_click_idx_ = idx;
        return click_count_;
    }
    // Word/line drag: grow the selection from the initially-clicked unit to the unit
    // under the pointer, snapping to unit bounds.
    void extendByUnit(std::size_t idx) noexcept {
        std::size_t b, e;
        if (drag_mode_ == DragMode::Word) { auto r = edit_.wordBounds(idx); b = r.begin; e = r.end; }
        else { b = edit_.lineStart(idx); e = edit_.lineEnd(idx); }
        if (b >= sel_hi_)      { edit_.anchor = sel_lo_; edit_.cursor = e; }
        else if (e <= sel_lo_) { edit_.anchor = sel_hi_; edit_.cursor = b; }
        else                   { edit_.anchor = sel_lo_; edit_.cursor = sel_hi_; }
    }
    // Hand the lines node what it draws when anything visible changed: the wrapped
    // text again only when the text or the width did, and then only the logical
    // lines not wrapped before at that width. Change-detected (sig_) so a steady
    // field emits no per-frame damage.
    void refresh(bool force = false) noexcept {
        keepFolds();
        bool focused = (XApplication::getFocusedElement().get() == this);
        bool empty   = edit_.text.empty() && preedit_.empty();
        std::size_t c = edit_.cursor, sb = edit_.selBegin(), se = edit_.selEnd();
        // Content width also affects the wrap, so it's part of the signature — a
        // resize re-wraps even when the text/caret are unchanged.
        int wrap_w = static_cast<int>(renderNode_->getSize().width_);
        const bool placeholder = empty && !focused;

        std::string sig = std::string(placeholder ? "P" : "p") + std::to_string(text_version_) + '\x01' + preedit_ + '\x01'
                        + std::to_string(c) + ':' + std::to_string(sb) + ':' + std::to_string(se)
                        + (focused ? "F" : "f") + '\x01' + std::to_string(wrap_w);
        if (!force && sig == sig_) return;
        sig_ = sig;

        auto& st = linesNode().state();
        st.text_c = placeholder ? placeholder_color_ : text_color_;
        st.caret_c = read_only_ ? kTransparent : caret_color_;
        st.sel_c = selection_color_;
        st.focused = focused;
        st.preedit = preedit_;
        st.cursor = c; st.sel_b = sb; st.sel_e = se;
        if (placeholder) {
            auto w = std::static_pointer_cast<MultilineTextInputWidget>(widget_);
            st.text = w ? w->placeholder() : std::string{};
            st.placeholder = true;
            segments_ = {{0, st.text.size(), false}};
            st.segments = segments_;
            wrapped_version_ = static_cast<uint64_t>(-1);
            return;
        }
        const bool indexed = st.numbers || st.highlighter;
        if (force || st.placeholder || wrapped_version_ != text_version_) {
            st.gutter = 0.0f;
            if (st.numbers) {
                const auto lines = 1 + std::count(edit_.text.begin(), edit_.text.end(), '\n');
                const std::size_t digits = std::max<std::size_t>(2, std::to_string(lines).size());
                st.gutter = fbx::xrender::FontManager::measureText(std::string(digits, '0'), fs_) + RenderEditorLines::kNumberGap + linesNode().foldRoom();
            }
        }
        // Soft-wrap to the field's laid-out content width (from the previous frame;
        // one-frame lag on resize is fine). <=0 (not yet laid out) disables wrapping.
        const float avail = renderNode_->getSize().width_ - 2.0f * RenderEditorLines::kPad - st.gutter;
        if (force || st.placeholder || wrapped_version_ != text_version_ || wrapped_avail_ != avail) {
            rewrap(avail, st.wrap);
            if (st.highlighter) {
                // What the lines start in still holds down to the first one changed.
                std::size_t known = 0;
                if (!st.placeholder && !st.line_state.empty()) {
                    const auto at = static_cast<std::size_t>(
                        std::mismatch(st.text.begin(), st.text.end(), edit_.text.begin(), edit_.text.end()).first - st.text.begin());
                    known = static_cast<std::size_t>(std::upper_bound(st.line_start.begin(), st.line_start.end(), at) - st.line_start.begin());
                }
                if (st.line_state.size() > known) st.line_state.resize(known);
                setStyleColours(st);
            }
            const Theme& t = ThemeManager::getInstance().getCurrentTheme();
            st.line_mark_c = {t.success, t.accent, t.danger};
            st.text = edit_.text;
            st.segments = segments_;
            st.folds = folds_;
            st.placeholder = false;
            wrapped_version_ = text_version_;
            st.line_of.clear();
            st.line_start.clear();
            if (indexed) {
                // (All the lines, the folded ones too: their numbers and colours go on below.)
                st.line_start.push_back(0);
                for (std::size_t nl = st.text.find('\n'); nl != std::string::npos; nl = st.text.find('\n', nl + 1)) st.line_start.push_back(nl + 1);
                st.line_of.reserve(segments_.size());
                uint32_t line = 0;
                for (const WrapSegment& s : segments_) {
                    while (line + 1 < st.line_start.size() && st.line_start[line + 1] <= s.start) ++line;
                    st.line_of.push_back(line);
                }
            }
        }
    }

    // The colours of highlighted text, made to read on what is behind it.
    void setStyleColours(RenderEditorLines::State& st) const noexcept {
        const bool dark = ThemeManager::getInstance().isDarkMode();
        const Color behind = widget_->hasBackground() ? widget_->backgroundColor() : ThemeManager::getInstance().getCurrentTheme().surface;
        const std::array<Color, 7> c = dark
            ? std::array<Color, 7>{text_color_, Color{0.78f, 0.58f, 0.95f, 1}, Color{0.45f, 0.74f, 0.96f, 1}, Color{0.62f, 0.81f, 0.50f, 1},
                                   Color{0.91f, 0.66f, 0.42f, 1}, Color{0.58f, 0.62f, 0.68f, 1}, Color{0.92f, 0.56f, 0.56f, 1}}
            : std::array<Color, 7>{text_color_, Color{0.50f, 0.14f, 0.62f, 1}, Color{0.05f, 0.36f, 0.66f, 1}, Color{0.13f, 0.42f, 0.12f, 1},
                                   Color{0.62f, 0.30f, 0.02f, 1}, Color{0.38f, 0.42f, 0.47f, 1}, Color{0.68f, 0.16f, 0.18f, 1}};
        for (std::size_t i = 0; i < c.size(); ++i) st.style_c[i] = i == 0 ? c[i] : ensureContrast(c[i], behind);
    }

    // Wrap the text into visual lines, each logical line looked up in what was wrapped
    // before at this width and size: an edit wraps only the line it changed.
    void rewrap(float avail, bool wrap) noexcept {
        if (avail != wrapped_avail_ || fs_ != wrapped_fs_ || wrap != wrapped_wrap_) {
            wrap_cache_.clear();
            wrapped_wrap_ = wrap;
            wrapped_avail_ = avail;
            wrapped_fs_ = fs_;
        }
        const std::string& t = edit_.text;
        const float fs = fs_;
        const auto measure = [fs](const std::string& s) { return fbx::xrender::FontManager::measureText(s, fs); };
        segments_.clear();
        std::size_t lines = 0;
        for (std::size_t ls = 0;; ++lines) {
            const std::size_t nl = t.find('\n', ls);
            const bool has_nl = nl != std::string::npos;
            const std::size_t le = has_nl ? nl : t.size();
            std::string line = t.substr(ls, le - ls);
            auto it = wrap_cache_.find(line);
            if (it == wrap_cache_.end()) {
                std::vector<std::pair<uint32_t, uint32_t>> parts;
                for (const WrapSegment& w : wrapText(line, wrap || line.size() > kLongLine ? avail : 0.0f, measure))
                    parts.emplace_back(static_cast<uint32_t>(w.start), static_cast<uint32_t>(w.end));
                it = wrap_cache_.emplace(std::move(line), std::move(parts)).first;
            }
            for (std::size_t k = 0; k < it->second.size(); ++k)
                segments_.push_back({ls + it->second[k].first, ls + it->second[k].second,
                                     has_nl && k + 1 == it->second.size()});
            if (!has_nl) break;
            const std::size_t hidden = std::binary_search(folds_.begin(), folds_.end(), ls) ? foldEnd(t, ls) : 0;
            if (hidden >= t.size()) break;                     // (folded to the text's end)
            ls = (hidden ? hidden : nl) + 1;
        }
        if (segments_.empty()) segments_.push_back({0, 0, false});
        if (wrap_cache_.size() > 4 * (lines + 64)) wrap_cache_.clear();   // (kept to what's near)
    }

    // Which visual segment the caret at byte c belongs to. At a segment's end the
    // caret stays on that segment only if it is newline-terminated or the last
    // segment; a soft-wrap boundary hands it to the next segment (column 0).
    [[nodiscard]] bool caretOnSegment(std::size_t c, std::size_t i) const noexcept {
        const WrapSegment& sg = segments_[i];
        if (c >= sg.start && c < sg.end) return true;
        if (c == sg.end) return sg.newline || (i + 1 == segments_.size());
        return false;
    }
    [[nodiscard]] std::size_t caretSegmentIndex(std::size_t c) const noexcept {
        for (std::size_t i = 0; i < segments_.size(); ++i)
            if (caretOnSegment(c, i)) return i;
        return segments_.empty() ? 0 : segments_.size() - 1;
    }
    // The caret's x within its visual line (px from the line's left edge).
    [[nodiscard]] float caretX() const noexcept {
        std::size_t c = edit_.cursor;
        const WrapSegment& s = segments_[caretSegmentIndex(c)];
        return fbx::xrender::FontManager::measureText(
            edit_.text.substr(s.start, c - s.start), fs_);
    }
    // Move the caret one visual line up/down, preserving the horizontal *pixel*
    // position. A sticky goal_x_ survives a run of Up/Down so passing through a
    // short line and back returns to the original column.
    void visualMove(int dir, bool extend) noexcept {
        if (segments_.empty()) return;
        if (!goal_valid_) { goal_x_ = caretX(); goal_valid_ = true; }
        long cur = static_cast<long>(caretSegmentIndex(edit_.cursor));
        long tgt = cur + dir;
        if (tgt < 0) { edit_.setCursor(0, extend); return; }
        if (tgt >= static_cast<long>(segments_.size())) {
            edit_.setCursor(edit_.text.size(), extend); return;
        }
        const WrapSegment& d = segments_[static_cast<std::size_t>(tgt)];
        std::string lineText = edit_.text.substr(d.start, d.end - d.start);
        edit_.setCursor(d.start + indexFromX(lineText, goal_x_, fs_), extend);
    }
    // The lines a page has: what's in sight, less one to go on from.
    [[nodiscard]] int pageLines() const noexcept {
        const RenderScrollView* sv = scrollView();
        const float line = linesNode().lineTop(1) - linesNode().lineTop(0);
        return sv && line > 0.0f ? std::max(1, static_cast<int>(sv->getSize().height_ / line) - 1) : 10;
    }
    // Home/End act on the current *visual* line (soft-wrap aware).
    void visualHome(bool extend) noexcept {
        if (segments_.empty()) { edit_.moveHome(extend); return; }
        edit_.setCursor(segments_[caretSegmentIndex(edit_.cursor)].start, extend);
    }
    void visualEnd(bool extend) noexcept {
        if (segments_.empty()) { edit_.moveEnd(extend); return; }
        edit_.setCursor(segments_[caretSegmentIndex(edit_.cursor)].end, extend);
    }

    TextEditState edit_;
    std::string   given_;     // the text its widget came with (take)
    std::string   preedit_;
    shared::ImeText ime_text_;
    std::string   sig_;
    float         fs_{16.0f};
    // Visual segments from soft-wrap (the lines node has a copy to draw).
    std::vector<WrapSegment> segments_;
    // The text's edits, counted: the wrap is redone only when it changed.
    uint64_t text_version_{0}, wrapped_version_{static_cast<uint64_t>(-1)};
    std::vector<std::size_t> folds_;   // the folded lines: where each starts, in order
    bool folds_of_other_{false};       // they came with another text: nothing to follow
    bool read_only_{false};   // the widget's, as of the last adoptOptions
    // Logical lines wrapped before, at this width and font size.
    std::unordered_map<std::string, std::vector<std::pair<uint32_t, uint32_t>>> wrap_cache_;
    float wrapped_avail_{-1.0f}, wrapped_fs_{0.0f};
    bool wrapped_wrap_{true};
    static constexpr std::size_t kLongLine = 10000;   // wrapped even with wrapping off: drawing it whole is slow
    static constexpr float kSideMargin = 24.0f;       // kept clear beside the caret when scrolled sideways
    uint32_t highlighter_version_{0};
    // Where the text was on screen when the press began (a drag maps against it).
    Offset drag_origin_{0, 0};
    // The caret moved by a key or the app: scroll it into view.
    bool reveal_{false};
    // Multi-click (double/triple) detection + press-drag unit selection.
    std::chrono::steady_clock::time_point last_click_{};
    std::size_t   last_click_idx_{static_cast<std::size_t>(-1)};
    int           click_count_{0};
    DragMode      drag_mode_{DragMode::Char};
    std::size_t   sel_lo_{0}, sel_hi_{0};   // initially-clicked unit bounds (word/line drag)
    // Sticky horizontal goal (px) for Up/Down; dropped by any horizontal move.
    bool          goal_valid_{false};
    float         goal_x_{0.0f};
    UndoHistory   history_;
    EditKind      last_kind_{EditKind::Boundary};
    Color         text_color_{}, caret_color_{}, selection_color_{}, placeholder_color_{};   // the theme's
};
std::shared_ptr<Element> MultilineTextInputWidget::createElement() noexcept { return std::make_shared<MultilineTextInputElement>(std::static_pointer_cast<MultilineTextInputWidget>(shared_from_this())); }

} // namespace fbx::xkit
