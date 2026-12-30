// Text: the label and the one-line text field.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

#include "widget_text_internal.h"

namespace fbx::xkit {

class TextElement : public Element {
public:
    explicit TextElement(std::shared_ptr<Widget> widget) {
        widget_ = std::move(widget);
        auto text_widget = std::static_pointer_cast<TextWidget>(widget_);
        auto node = std::make_shared<RenderText>(text_widget->text(), text_widget->font_size());
        if (text_widget->hasColor()) applyColor(*node, *text_widget);
        applyFont(*node, *text_widget);
        renderNode_ = node;
        apply_widget_props(renderNode_, widget_);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override { parent_ = parent; renderNode_->setOwnerElement(shared_from_this()); }
    void update(std::shared_ptr<Widget> newWidget) noexcept override { 
        widget_ = std::move(newWidget); 
        auto text_widget = std::static_pointer_cast<TextWidget>(widget_);
        auto text_node = std::static_pointer_cast<RenderText>(renderNode_);
        text_node->setText(text_widget->text());
        if (text_widget->hasColor()) applyColor(*text_node, *text_widget);
        text_node->setWrap(text_widget->wraps());
        apply_widget_props(renderNode_, widget_);
    }
    // (A colour it was given stays on the node: without one now, it starts afresh.)
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        if (std::static_pointer_cast<TextWidget>(widget_)->hasColor() && !std::static_pointer_cast<TextWidget>(next)->hasColor()) return false;
        update(next);
        return true;
    }
    void unmount() noexcept override { parent_.reset(); }

    // A retained label changed with setText()/setColor() after mounting (a
    // clock, a status line, a dialog message): carry it to the render node.
    // Without this the node kept the text it was created with.
    void syncState() noexcept override {
        Element::syncState();
        auto text_widget = std::static_pointer_cast<TextWidget>(widget_);
        auto text_node = std::static_pointer_cast<RenderText>(renderNode_);
        if (text_node->text() != text_widget->text()) text_node->setText(text_widget->text());
        if (text_widget->hasColor()) applyColor(*text_node, *text_widget);
        applyFont(*text_node, *text_widget);
    }

    // Its own colour, or its role, which the node resolves as it paints.
    static void applyColor(RenderText& node, const TextWidget& w) noexcept {
        if (w.colorRole() != ThemeRole::None) node.setColorRole(w.colorRole());
        else node.setColor(w.color());
    }

    // setFontFamily / setFontWeight / setFontStyle never reached the renderer
    // (every label drew in the default regular face).
    static void applyFont(RenderText& node, const TextWidget& w) noexcept {
        node.setFontSize(w.font_size());   // (setFontSize() after mounting, too)
        node.setFontFamily(w.fontFamily());
        // Snap to the weights loaded before the sandbox (and that the engine
        // draws with), so text is measured with the face it's drawn in.
        const uint16_t wt = w.fontWeight() ? w.fontWeight() : 400;   // 0 = default
        node.setFontWeight(wt < 350 ? fbx::xrender::FontWeight::Light
                         : wt < 500 ? fbx::xrender::FontWeight::Regular
                         : wt < 650 ? fbx::xrender::FontWeight::SemiBold
                                    : fbx::xrender::FontWeight::Bold);
        node.setFontStyle(w.fontStyle() ? fbx::xrender::FontStyle::Italic : fbx::xrender::FontStyle::Normal);
        node.setWrap(w.wraps());
    }

    void onThemeChanged(const Theme& theme) noexcept override {
        auto text_widget = std::static_pointer_cast<TextWidget>(widget_);
        // Unstyled text stays unstyled: RenderText takes the theme's colour at
        // paint time and makes it readable on what is behind it. Stamping
        // theme.text here made every label look app-coloured, which skipped
        // that (black light-theme text on dark buttons).
        (void)theme;
        if (!text_widget->hasColor()) std::static_pointer_cast<RenderText>(renderNode_)->clearColor();
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto tw = std::static_pointer_cast<const TextWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        std::string lbl = renderNode_->accessibilityLabel().empty()
                              ? tw->text()
                              : renderNode_->accessibilityLabel();
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "Label", .label = lbl,
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }
};

std::shared_ptr<Element> TextWidget::createElement() noexcept { return std::make_shared<TextElement>(shared_from_this()); }

class RenderTextFieldBox : public RenderFlexRow {
public:
    explicit RenderTextFieldBox(std::shared_ptr<RenderTextField> field) noexcept : field_(std::move(field)) {}
    // Room kept each side of the text when the app gave the field no padding of its own.
    void setInset(float inset) noexcept { inset_ = inset; }
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        Size size = RenderFlexRow::performLayout(c);
        // Sized to its text (no width given): the inset each side is part of it, or the
        // text would be wider than its room and scrolled.
        const float wanted = field_->getSize().width_ + 2.0f * (padding() + inset_);
        if (inset_ > 0.0f && c.max_width_ > c.min_width_ && size.width_ < wanted)
            size.width_ = std::max(c.min_width_, std::min(c.max_width_, wanted));
        const Offset at = field_->getOffset();
        // The text in the middle of the box's height, and in from its left edge; the
        // box itself is no bigger for it (a field in a fixed-size panel still fits).
        const float y = (size.height_ - field_->fontSize()) * 0.5f;
        const float room = std::max(1.0f, size.width_ - 2.0f * (padding() + inset_));
        field_->setOffset({at.x_ + inset_ - field_->scrollInto(room), y});
        return size;
    }
private:
    std::shared_ptr<RenderTextField> field_;
    float inset_ = 0.0f;
};

class TextInputElement : public Element {
public:
    explicit TextInputElement(std::shared_ptr<TextInputWidget> widget) {
        widget_ = std::static_pointer_cast<Widget>(widget);
        edit_.text = given_ = widget->text();
        edit_.cursor = edit_.anchor = edit_.text.size();   // start at the end
        field_node_ = std::make_shared<RenderTextField>(widget->fontSize() * textScale());
        renderNode_ = std::make_shared<RenderTextFieldBox>(field_node_);
        renderNode_->addChild(field_node_);
        renderNode_->setCursor(CursorShape::Text);
        applyProps();
        // A field made after the app started (a form, a dialog) takes the theme
        // now: until the next theme change it would keep no colours of its own.
        onThemeChanged(ThemeManager::getInstance().getCurrentTheme());
    }
    void syncState() noexcept override {
        Element::syncState();
        // A colour the app gave it while it's on screen (the Browser's address field
        // follows the theme), as containers do: it kept the one it was mounted with.
        if (widget_->hasBackground()) renderNode_->setBackgroundColor(widget_->backgroundColor());
        // A value the app set (setText) while the field is mounted: adopt it.
        // Only update() did, which runs when the widget is replaced — so
        // setText on a live field (Calculator's keys, clearing a field after
        // sending) changed text() but not the screen, and the next keystroke
        // edited the stale text and wrote it back over the app's value.
        // While typing the two always match (commit() writes back).
        auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        if (tw->text() != edit_.text) {
            edit_.text = tw->text();
            edit_.cursor = edit_.anchor = edit_.text.size();
            refreshField(/*force=*/true);
            return;
        }
        // Keep the caret/selection in step with focus changes even when no
        // keystroke redrew this frame. Change-detected (sig_) so a steady field
        // doesn't re-emit and re-damage every frame (that caused flicker).
        refreshField();
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        // Let the widget move focus here programmatically, and honour autofocus.
        auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        std::weak_ptr<Element> weak = shared_from_this();
        tw->setFocusHook([weak]() {
            if (auto e = weak.lock()) XApplication::requestFocus(e);
        });
        tw->setSelectAllHook([this]() { chooseAll(); });
        if (tw->autofocus()) XApplication::requestFocus(shared_from_this());
    }
    void update(std::shared_ptr<Widget> newWidget) noexcept override {
        std::static_pointer_cast<TextInputWidget>(widget_)->setSelectAllHook(nullptr);
        widget_ = std::move(newWidget);
        auto text_widget = std::static_pointer_cast<TextInputWidget>(widget_);
        text_widget->setSelectAllHook([this]() { chooseAll(); });
        // Adopt an externally-set value (e.g. a URL bar rewritten by code) but keep
        // the caret valid.
        if (text_widget->text() != edit_.text) {
            edit_.text = text_widget->text();
            edit_.cursor = edit_.anchor = edit_.text.size();
        }
        std::weak_ptr<Element> weak = shared_from_this();
        text_widget->setFocusHook([weak]() {
            if (auto e = weak.lock()) XApplication::requestFocus(e);
        });
        applyProps();
        refreshField(/*force=*/true);
    }
    // What was typed stays, unless the new widget was given another text than the one before it:
    // built from a state that doesn't follow each key, it comes with the first text again.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        if (widget_->hasBackground() && !next->hasBackground()) return false;   // (its own fill comes with the theme)
        const auto w = std::static_pointer_cast<TextInputWidget>(next);
        const std::string given = w->text();
        if (given == given_) w->setText(edit_.text);
        update(next);
        given_ = given;
        return true;
    }
    // The widget's own, then the field's: a small inset on the left (unless the app
    // gave it a padding), with the text in the middle of the box's height (the box's
    // layout does that), so a fixed-height field (the 40 px one signing in) doesn't
    // jam its text into the top-left corner. After them: apply_widget_props sets a
    // padding of its own, which a padding set first was lost to.
    void applyProps() noexcept {
        apply_widget_props(renderNode_, widget_);
        constexpr float kInset = 10.0f;
        std::static_pointer_cast<RenderTextFieldBox>(renderNode_)->setInset(widget_->padding() > 0.0f ? 0.0f : kInset);
    }
    void onFocused() noexcept override { sendImeActivate(); }
    void unmount() noexcept override {
        std::static_pointer_cast<TextInputWidget>(widget_)->setSelectAllHook(nullptr);
        sendImeDeactivate();
        renderNode_->clearChildren();
        parent_.reset();
    }
    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (keyForHidden(event, renderNode_)) return false;
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            XApplication::requestFocus(shared_from_this());
            sendImeActivate();
            bool shift = (event.modifiers_ & 1);
            std::size_t idx = indexAtX(static_cast<float>(event.value_a_));
            int clicks = countClicks(idx);
            if (clicks == 2) {          // double-click → select word; drag by word
                auto r = masked() ? TextEditState::Range{0, edit_.text.size()} : edit_.wordBounds(idx);
                edit_.anchor = r.begin; edit_.cursor = r.end;
                sel_lo_ = r.begin; sel_hi_ = r.end; drag_mode_ = DragMode::Word;
            } else if (clicks >= 3) {   // triple-click → select line; drag by line
                std::size_t a = edit_.lineStart(idx), b = edit_.lineEnd(idx);
                edit_.anchor = a; edit_.cursor = b;
                sel_lo_ = a; sel_hi_ = b; drag_mode_ = DragMode::Line;
            } else {                    // single click → caret; drag by character
                edit_.setCursor(idx, shift); drag_mode_ = DragMode::Char;
            }
            XApplication::capturePointer(shared_from_this());   // capture for any drag
            last_kind_ = EditKind::Boundary;   // a click ends the current undo group
            refreshField();
            return true;
        } else if (event.type_ == shared::InputEventType::MouseMove) {
            // Only while we own the capture (a drag we started) — otherwise this is
            // a hover and should fall through to cursor-shape handling.
            if (XApplication::getPointerCapture().get() == this) {
                std::size_t idx = indexAtX(static_cast<float>(event.value_a_));
                if (drag_mode_ == DragMode::Char) edit_.setCursor(idx, /*extend=*/true);
                else                              extendByUnit(idx);
                refreshField();
                return true;
            }
            return Element::handleEvent(event);
        } else if (event.type_ == shared::InputEventType::ImePreedit) {
            if (!ime_text_.take(event)) return true;   // (more of it follows)
            preedit_ = ime_text_.text();
            refreshField();
            return true;
        } else if (event.type_ == shared::InputEventType::ImeQuery) {
            const auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
            if (tw && tw->passwordMode()) return true;   // never leaves the field
            const Offset o = field_node_->getAbsoluteOffset();
            imeAnswer(event.value_a_, edit_, {o.x_ + field_node_->caretX(), o.y_}, field_node_->fontSize());
            return true;
        } else if (event.type_ == shared::InputEventType::ImeCommit) {
            preedit_.clear();
            if (!ime_text_.take(event)) return true;
            if (!ime_text_.text().empty()) {
                undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                imeInsert(edit_, ime_text_);
                commit();
            }
            return true;
        } else if (event.type_ == shared::InputEventType::KeyPress && event.value_b_ != 0) {
            const bool ctrl  = (event.modifiers_ & 2);
            const bool shift = (event.modifiers_ & 1);
            const int  kc    = event.value_a_;   // Linux evdev keycode
            if (kc == 1) return false;           // Esc: the app's (XApplication::setOnEscape)
            // With nothing chosen the first field hears the keys: those that turn the
            // page (Home, Page Up, End, Page Down) aren't for it then.
            if ((kc == 102 || kc == 104 || kc == 107 || kc == 109) && XApplication::getFocusedElement().get() != this)
                return false;
            if (isUndoKey(ctrl, shift, kc)) {
                if (applyUndo(history_, edit_)) commit();
                last_kind_ = EditKind::Boundary; return true;
            } else if (isRedoKey(ctrl, shift, kc)) {
                if (applyRedo(history_, edit_)) commit();
                last_kind_ = EditKind::Boundary; return true;
            } else if (ctrl && (kc == 46 || kc == 45) && masked()) {
                return true;                     // (a password isn't copied: anyone could paste it, to see it)
            } else if (ctrl && kc == 46) {       // Ctrl+C — copy selection (or all)
                if (auto bus = XApplication::getBus())
                    Clipboard::setString(*bus, edit_.hasSelection() ? edit_.selectedText() : edit_.text);
                return true;
            } else if (ctrl && kc == 45) {       // Ctrl+X — cut selection
                if (edit_.hasSelection()) {
                    if (auto bus = XApplication::getBus()) Clipboard::setString(*bus, edit_.selectedText());
                    undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                    edit_.deleteSelection();
                    commit();
                }
                return true;
            } else if (ctrl && kc == 47) {       // Ctrl+V — paste (replaces selection)
                undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                if (auto bus = XApplication::getBus())
                    Clipboard::getString(*bus, [this, there = weak_from_this()](const std::string& pasted) {
                        if (there.expired()) return;   // (closed meanwhile)
                        edit_.insert(oneLine(pasted, masked())); commit();
                    });
                return true;
            } else if (ctrl && kc == 30) {       // Ctrl+A — select all
                edit_.selectAll(); last_kind_ = EditKind::Boundary; refreshField(); return true;
            } else if (kc == 28 || kc == 96) {   // Return / KP-Enter — submit
                if (event.value_b_ == 2) return true;   // (held: sent once, not on into the page that comes)
                auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
                if (const auto& cb = tw->onSubmit()) cb(edit_.text);
                return true;
            } else if (ctrl && (kc == 105 || kc == 106)) {   // Ctrl+← → — by word (a password shows none)
                edit_.setCursor(kc == 105 ? wordLeft() : wordRight(), shift);
                last_kind_ = EditKind::Boundary; refreshField(); return true;
            } else if (ctrl && (kc == 14 || kc == 111)) {    // Ctrl+Backspace, Ctrl+Delete — a word
                undoCheckpoint(history_, edit_, EditKind::Boundary, last_kind_);
                if (!edit_.hasSelection()) edit_.anchor = kc == 14 ? wordLeft() : wordRight();
                edit_.deleteSelection(); commit(); return true;
            } else if (kc == 105) { edit_.moveLeft(shift);  last_kind_ = EditKind::Boundary; refreshField(); return true; }  // ←
            else if   (kc == 106) { edit_.moveRight(shift); last_kind_ = EditKind::Boundary; refreshField(); return true; }  // →
            else if   (kc == 102) { edit_.moveHome(shift);  last_kind_ = EditKind::Boundary; refreshField(); return true; }  // Home
            else if   (kc == 107) { edit_.moveEnd(shift);   last_kind_ = EditKind::Boundary; refreshField(); return true; }  // End
            else if   (kc == 14)  { undoCheckpoint(history_, edit_, EditKind::Delete, last_kind_);
                                    edit_.backspace();      commit();       return true; }  // Backspace
            else if   (kc == 111) { undoCheckpoint(history_, edit_, EditKind::Delete, last_kind_);
                                    edit_.deleteForward();  commit();       return true; }  // Delete
            else if   (event.char_value_ != 0 && typing(event.modifiers_)) {                                            // Printable
                // char_value_ is a Unicode codepoint (the keyboard layout's
                // character): insert it as UTF-8, not as one truncated byte.
                const uint32_t cp = static_cast<uint32_t>(event.char_value_);
                const char ch = cp < 0x80 ? static_cast<char>(cp) : '\0';
                EditKind k = (ch == ' ' || ch == '\t') ? EditKind::Boundary : EditKind::Insert;
                if (auto tw = std::static_pointer_cast<TextInputWidget>(widget_); !tw || !tw->passwordMode())
                    expandReplacement(edit_, history_, last_kind_, ch);
                undoCheckpoint(history_, edit_, k, last_kind_);
                edit_.insert(utf8Of(cp));
                commit();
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
        refreshField(/*force=*/true);
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        // Its name: its label, else its placeholder ("Search"), which says what
        // goes in it; "Text field" lets the reader look around it for one.
        std::string lbl = renderNode_->accessibilityLabel();
        if (lbl.empty() && tw) lbl = tw->placeholder();
        if (lbl.empty()) lbl = "Text field";
        bool is_focused = (XApplication::getFocusedElement().get() == this);
        // A password field never exposes what's typed: the semantic tree is
        // spoken by the screen reader and sent to the compositor. Say how many
        // characters there are, as screen readers do for secure fields.
        const bool secure = tw && tw->passwordMode();
        std::string value = edit_.text;
        if (secure) {
            size_t chars = 0;
            for (unsigned char c : edit_.text) if ((c & 0xC0) != 0x80) ++chars;   // UTF-8 code points
            value = chars ? trf(chars == 1 ? "{0} character" : "{0} characters", {std::to_string(chars)}) : "";
            lbl = trf("{0}, secure", {lbl});
        }
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "TextInput", .label = lbl, .value = value,
            .focused = is_focused,
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_
        };
    }

private:
    // All of it chosen, a text the app has just set too: that's adopted here, or it would
    // be at the next frame, with nothing chosen (the Browser's address field, a page going
    // on by itself: an address typed then was added to the new one).
    void chooseAll() noexcept {
        const auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        const bool set = tw->text() != edit_.text;
        if (set) edit_.text = tw->text();
        edit_.selectAll();
        last_kind_ = EditKind::Boundary;
        refreshField(/*force=*/set);
    }
    void sendImeActivate() noexcept {
        auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        imeActivate(this, tw ? tw->locale() : 0, tw && tw->passwordMode());
    }
    void sendImeDeactivate() noexcept { imeLeave(this); }

    [[nodiscard]] std::size_t wordLeft() const noexcept { return masked() ? 0 : edit_.wordBefore(edit_.cursor); }
    [[nodiscard]] std::size_t wordRight() const noexcept { return masked() ? edit_.text.size() : edit_.wordAfter(edit_.cursor); }

    // The rendered form of the buffer: in password mode a dot for each character, as
    // Windows has it (an asterisk sits near the top of the line, not in its middle).
    static constexpr const char* kDot = "\u2022";
    static constexpr std::size_t kDotBytes = 3;
    [[nodiscard]] bool masked() const {
        auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        return tw && tw->passwordMode();
    }
    [[nodiscard]] std::string displayString() const {
        if (!masked()) return edit_.text;
        std::string dots;
        for (std::size_t i = 0; i < edit_.text.size(); i = cpNext(edit_.text, i)) dots += kDot;
        return dots;
    }
    // A byte index into the text, as one into what's shown (the same but for passwords).
    [[nodiscard]] std::size_t toDisplay(std::size_t at) const {
        if (!masked()) return at;
        std::size_t n = 0;
        for (std::size_t i = 0; i < edit_.text.size() && i < at; i = cpNext(edit_.text, i)) ++n;
        return n * kDotBytes;
    }
    // And back: the dot at `shown` is the character it stands for.
    [[nodiscard]] std::size_t fromDisplay(std::size_t shown) const {
        if (!masked()) return shown;
        std::size_t i = 0;
        for (std::size_t n = shown / kDotBytes; n > 0 && i < edit_.text.size(); --n) i = cpNext(edit_.text, i);
        return i;
    }
    // Map a window-space x to a caret byte index (the text node is persistent, so
    // its offset is always valid).
    [[nodiscard]] std::size_t indexAtX(float win_x) const {
        return fromDisplay(indexFromX(displayString(), win_x - field_node_->getAbsoluteOffset().x_,
                                      widgetFontSize()));
    }
    // Returns the consecutive-click count (1/2/3+) for a press at byte index `idx`:
    // increments while presses land at the same spot within the double-click window,
    // else resets to 1. Wraps back to 1 after a triple so a 4th click starts over.
    int countClicks(std::size_t idx) noexcept {
        auto now = std::chrono::steady_clock::now();
        bool quick = (now - last_click_) < std::chrono::milliseconds(400);
        bool same  = (idx == last_click_idx_);
        click_count_ = (quick && same && click_count_ < 3) ? click_count_ + 1 : 1;
        last_click_ = now; last_click_idx_ = idx;
        return click_count_;
    }
    // Word/line drag: grow the selection from the initially-clicked unit
    // (sel_lo_..sel_hi_) to the unit under the pointer, snapping to unit bounds.
    void extendByUnit(std::size_t idx) noexcept {
        std::size_t b, e;
        if (drag_mode_ == DragMode::Word && !masked()) { auto r = edit_.wordBounds(idx); b = r.begin; e = r.end; }
        else { b = edit_.lineStart(idx); e = edit_.lineEnd(idx); }
        if (b >= sel_hi_)      { edit_.anchor = sel_lo_; edit_.cursor = e; }   // forward
        else if (e <= sel_lo_) { edit_.anchor = sel_hi_; edit_.cursor = b; }   // backward
        else                   { edit_.anchor = sel_lo_; edit_.cursor = sel_hi_; }
    }
    [[nodiscard]] float widgetFontSize() const {
        auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        return tw ? tw->fontSize() : 16.0f;
    }
    // Push the edited buffer to the widget (so text() reflects what was typed),
    // refresh the visuals, and notify the change observer.
    void commit() noexcept {
        if (auto tw = std::static_pointer_cast<TextInputWidget>(widget_)) {
            tw->setText(edit_.text);
            refreshField();
            if (const auto& cb = tw->onChange()) cb(edit_.text);
        }
    }
    // Recompute what the field node should draw. Change-detected via sig_ so a
    // steady field emits no per-frame change (avoids repaint flicker).
    void refreshField(bool force = false) noexcept {
        auto tw = std::static_pointer_cast<TextInputWidget>(widget_);
        bool focused  = (XApplication::getFocusedElement().get() == this);
        bool password = tw && tw->passwordMode();
        bool empty    = edit_.text.empty() && preedit_.empty();
        if (tw) field_node_->setFontSize(tw->fontSize() * textScale());   // (the text size setting, live)
        std::string disp;
        bool ph = false;
        std::size_t cur = edit_.cursor, sb = edit_.selBegin(), se = edit_.selEnd();
        if (empty && !focused && tw && !tw->placeholder().empty()) {
            disp = tw->placeholder(); ph = true; cur = 0; sb = se = 0;
        } else {
            disp = displayString();
            if (password) { cur = toDisplay(cur); sb = toDisplay(sb); se = toDisplay(se); }
        }
        std::string sig = disp + '\x01' + std::to_string(cur) + ':' + std::to_string(sb) + ':'
                        + std::to_string(se) + (focused ? "F" : "f") + (ph ? "P" : "p") + preedit_;
        if (!force && sig == sig_) return;
        sig_ = sig;
        field_node_->setDisplay(disp);
        field_node_->setPreedit(ph ? std::string{} : preedit_);
        field_node_->setCursorIndex(cur);
        field_node_->setSelection(sb, se);
        field_node_->setFocused(focused && !ph);
        field_node_->setColors(ph ? placeholder_color_ : text_color_, caret_color_, selection_color_);
    }

    TextEditState edit_;
    std::string   given_;     // the text its widget came with (take)
    std::string   preedit_;   // in-progress IME composition
    shared::ImeText ime_text_;
    std::string   sig_;       // last-rendered signature (change-detection)
    UndoHistory   history_;
    EditKind      last_kind_{EditKind::Boundary};
    // Multi-click (double/triple) detection + press-drag unit selection.
    std::chrono::steady_clock::time_point last_click_{};
    std::size_t   last_click_idx_{static_cast<std::size_t>(-1)};
    int           click_count_{0};
    DragMode      drag_mode_{DragMode::Char};
    std::size_t   sel_lo_{0}, sel_hi_{0};   // initially-clicked unit bounds (word/line drag)
    std::shared_ptr<RenderTextField> field_node_;
    Color text_color_{}, caret_color_{}, selection_color_{}, placeholder_color_{};   // the theme's
};
std::shared_ptr<Element> TextInputWidget::createElement() noexcept { return std::make_shared<TextInputElement>(std::static_pointer_cast<TextInputWidget>(shared_from_this())); }

} // namespace fbx::xkit
