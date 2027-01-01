#include "xkit/list_view.h"
#include "xkit/application.h"
#include "xkit/element.h"
#include "xkit/overlay.h"
#include <chrono>
#include <algorithm>
#include <unordered_map>
#include "shared/icons.h"

namespace fbx::xkit {

void ListViewWidget::setRows(std::vector<ListRow> rows) noexcept {
    const bool had = count_ > 0;
    rows_ = std::move(rows);
    picked_.assign(rows_.size(), false);
    count_ = 0;
    current_ = kNone;
    ++version_;
    if (had) told();
}

std::vector<size_t> ListViewWidget::pickedRows() const {
    std::vector<size_t> out;
    for (size_t i = 0; i < picked_.size(); ++i) if (picked_[i]) out.push_back(i);
    return out;
}

void ListViewWidget::pick(size_t row, bool on) noexcept {
    if (row >= rows_.size() || picked_[row] == on) return;
    picked_[row] = on;
    count_ += on ? 1 : static_cast<size_t>(-1);
    told();
}

void ListViewWidget::pickAll() noexcept {
    picked_.assign(rows_.size(), true);
    count_ = rows_.size();
    told();
}

void ListViewWidget::pickNone() noexcept {
    if (!count_) return;
    picked_.assign(rows_.size(), false);
    count_ = 0;
    told();
}

void ListViewWidget::pickRange(size_t from, size_t to) noexcept {
    if (from >= rows_.size() || to >= rows_.size()) return;
    if (from > to) std::swap(from, to);
    picked_.assign(rows_.size(), false);
    for (size_t i = from; i <= to; ++i) picked_[i] = true;
    count_ = to - from + 1;
    told();
}

bool ListViewWidget::goOnFrom(const ListViewWidget& was) {
    // (What's drawn is kept by this number: the same rows, the same number, and other ones a
    // new one, whatever count this widget had come to.)
    const bool same = rows_ == was.rows_ && columns_ == was.columns_;
    version_ = same ? was.version_ : std::max(version_, was.version_) + 1;
    if (count_ || current_ != kNone) return false;
    if (rows_.size() == was.rows_.size() && same) {
        picked_ = was.picked_;
        count_ = was.count_;
        current_ = was.current_;
        return false;
    }
    if (!was.count_ && was.current_ == kNone) return false;
    const auto name = [](const ListRow& r) { return r.text + '\0' + (r.cells.empty() ? std::string() : r.cells[0]); };
    std::unordered_map<std::string, std::vector<size_t>> at;   // where each name is now
    for (size_t i = 0; i < rows_.size(); ++i) at[name(rows_[i])].push_back(i);
    std::unordered_map<std::string, size_t> seen;
    for (size_t i = 0; i < was.rows_.size(); ++i) {
        const auto it = at.find(name(was.rows_[i]));
        if (it == at.end()) continue;
        const size_t n = seen[it->first]++;
        if (n >= it->second.size()) continue;
        const size_t to = it->second[n];
        if (was.picked(i)) { picked_[to] = true; ++count_; }
        if (i == was.current_) current_ = to;
    }
    return count_ != was.count_;
}

namespace {

constexpr float kMore = 44.0f;         // the "⋯" at the end of a row
constexpr float kSide = 16.0f;

void rect(fbx::xrender::DisplayList& dl, float x, float y, float w, float h, Color c, float radius = 0.0f) {
    shared::RectData r{.x_ = x, .y_ = y, .width_ = w, .height_ = h, .r_ = c.r, .g_ = c.g, .b_ = c.b, .a_ = c.a,
                       .border_radius_ = radius, .shadow_blur_ = 0.0f, .shadow_alpha_ = 0.0f};
    dl.addCommand(shared::CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
}

float widthOf(const std::string& s, float size) { return fbx::xrender::FontManager::measureText(s, size); }

// As much as fits, with the middle left out: a name's ending says what it is.
std::string fitted(const std::string& s, float size, float room) {
    if (widthOf(s, size) <= room) return s;
    std::vector<size_t> at;            // where its letters start
    for (size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || (static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) at.push_back(i);
    const size_t letters = at.size() - 1;
    auto with = [&](size_t keep) {
        // Half of it, up to 12; but ".tar.gz" whole, as long as a few letters stay before it.
        const size_t tail = std::min(std::clamp<size_t>(keep / 2, 8, 12), keep - keep / 4), head = keep - tail;
        return s.substr(0, at[head]) + "…" + s.substr(at[letters - tail]);
    };
    size_t lo = 0, hi = letters;       // lo fits (or is all there is)
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        (widthOf(with(mid), size) <= room ? lo : hi) = mid;
    }
    return with(lo);
}

class RenderListView : public RenderNode {
public:
    std::shared_ptr<ListViewWidget> list;
    size_t hover = ListViewWidget::kNone;

    [[nodiscard]] static float rowHeight() noexcept { return 40.0f * std::max(1.0f, textScale()); }
    [[nodiscard]] size_t count() const noexcept { return list->rows().size(); }
    [[nodiscard]] float endWidth(const ListRow& row) const noexcept { return row.button.empty() && !list->hasMenu(row) ? kSide : kMore; }

    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override {
        const float w = c.max_width_ < 50000.0f ? c.max_width_ : 600.0f;
        return c.clamp({w, rowHeight() * static_cast<float>(count())});
    }

    // The row at y from its top, or kNone.
    [[nodiscard]] size_t rowAt(float y) const noexcept {
        if (y < 0.0f) return ListViewWidget::kNone;
        const auto i = static_cast<size_t>(y / rowHeight());
        return i < count() ? i : ListViewWidget::kNone;
    }

    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        const auto& theme = ThemeManager::getInstance().getCurrentTheme();
        const float h = rowHeight();
        each(o, [&](size_t i, float y) {
            const ListRow& row = list->rows()[i];
            if (list->picked(i)) rect(dl, o.x_ + 4, y + 1, size_.width_ - 8, h - 2, {theme.accent.r, theme.accent.g, theme.accent.b, 0.30f}, radius::control);
            else if (i == hover) rect(dl, o.x_ + 4, y + 1, size_.width_ - 8, h - 2, theme.hover, radius::control);
            if (i == list->current()) rect(dl, o.x_ + 4, y + 10, 3, h - 20, theme.accent, 1.5f);
            icon(dl, row.icon, o.x_ + kSide, y + h / 2, row.dim ? 0.45f : 1.0f);
            if (!row.glyph.empty()) text(dl, row.glyph, 16.0f, o.x_ + kSide, y, h, 0.85f);
            const Shown& s = shown(i);
            text(dl, s.text, 15.0f, o.x_ + textX(row), y, h, row.dim ? 0.45f : 1.0f);
            if (!s.detail.empty()) text(dl, s.detail, 12.0f, o.x_ + s.detail_x, y, h, 0.6f);
            for (const auto& [cell, x] : s.cells) text(dl, cell, 12.0f, o.x_ + x, y, h, row.dim ? 0.35f : 0.7f);
            if (!row.button.empty()) text(dl, row.button, 14.0f, o.x_ + size_.width_ - kMore / 2 - 6, y, h, i == hover ? 1.0f : 0.7f);
            else if (list->hasMenu(row)) text(dl, ICON_MORE, 15.0f, o.x_ + size_.width_ - kMore / 2 - 6, y, h, 0.8f);
        });
    }

    [[nodiscard]] std::vector<TextLine> visibleLines() const override {
        std::vector<TextLine> out;
        const Offset o = getAbsoluteOffset();
        const float h = rowHeight();
        each(o, [&](size_t i, float y) {
            const ListRow& row = list->rows()[i];
            const Shown& s = shown(i);
            const float top = y - o.y_ + (h - 15.0f * textScale()) / 2;
            out.push_back({{textX(row), top}, s.text});
            if (!s.detail.empty()) out.push_back({{s.detail_x, top}, s.detail});
            for (const auto& [cell, x] : s.cells) if (!cell.empty()) out.push_back({{x, top}, cell});
            if (!row.button.empty()) out.push_back({{size_.width_ - kMore / 2 - 6, top}, row.button});
            else if (list->hasMenu(row)) out.push_back({{size_.width_ - kMore / 2 - 6, top}, ICON_MORE});
        });
        return out;
    }

    // Tab shows the row the keys are on.
    [[nodiscard]] std::pair<Offset, Size> ringArea() const noexcept override {
        const size_t i = list->current() == ListViewWidget::kNone ? 0 : list->current();
        const float h = rowHeight();
        return {{6.0f, static_cast<float>(i) * h + 5.0f}, {std::max(0.0f, size_.width_ - 12.0f), h - 10.0f}};
    }

private:
    struct Shown { std::string text, detail; float detail_x = 0.0f; std::vector<std::pair<std::string, float>> cells; };

    [[nodiscard]] float columnsWidth() const noexcept {
        float w = 0.0f;
        for (const auto& c : list->columns()) w += c.width * textScale();
        return w;
    }

    // The rows in the window (the scroll view's offset is in o).
    template <typename F>
    void each(Offset o, F&& f) const {
        int win_w = 0, win_h = 0;
        XApplication::windowSize(win_w, win_h);
        const float bottom = win_h > 0 ? static_cast<float>(win_h) : 1e9f;
        const float h = rowHeight();
        for (auto i = static_cast<size_t>(std::max(0.0f, -o.y_) / h); i < count(); ++i) {
            const float y = o.y_ + static_cast<float>(i) * h;
            if (y > bottom) break;
            f(i, y);
        }
    }

    [[nodiscard]] static float textX(const ListRow& row) noexcept { return row.icon == ListRow::Icon::None && row.glyph.empty() ? kSide : kSide + 32.0f; }

    // (Measured once for each width.)
    const Shown& shown(size_t i) const {
        const auto key = std::tuple(list->version(), size_.width_, textScale());
        if (key != shown_for_) { shown_.clear(); shown_for_ = key; }
        auto [it, fresh] = shown_.try_emplace(i);
        if (fresh) {
            const ListRow& row = list->rows()[i];
            Shown& s = it->second;
            const float columns = columnsWidth(), end = size_.width_ - endWidth(row);
            const float room = std::max(20.0f, end - columns - textX(row) - 8.0f);
            float x = end - columns;
            for (size_t k = 0; k < list->columns().size(); ++k) {
                const ListColumn& c = list->columns()[k];
                const float cw = c.width * textScale();
                if (k < row.cells.size() && !row.cells[k].empty()) {
                    std::string cell = fitted(row.cells[k], 12.0f * textScale(), cw - 16.0f);
                    const float w = widthOf(cell, 12.0f * textScale());
                    s.cells.emplace_back(std::move(cell), c.right ? x + cw - 8.0f - w : x + 8.0f);
                }
                x += cw;
            }
            float taken = 0.0f;
            if (!row.detail.empty()) {
                // (Places: a name comes before what's said about it, which is whole or not there.)
                const float left = room - widthOf(row.text, 15.0f * textScale()) - 16.0f;
                if (!list->plain()) s.detail = fitted(row.detail, 12.0f * textScale(), room * 0.45f);
                else if (widthOf(row.detail, 12.0f * textScale()) <= left) s.detail = row.detail;
            }
            if (!s.detail.empty()) {
                const float w = widthOf(s.detail, 12.0f * textScale());
                taken = w + 16.0f;
                s.detail_x = end - columns - 8.0f - w;
            }
            s.text = fitted(row.text, 15.0f * textScale(), room - taken);
        }
        return it->second;
    }

    static void text(fbx::xrender::DisplayList& dl, const std::string& s, float size, float x, float y, float h, float alpha) {
        RenderText t(s, size);
        const size_t from = dl.commandCount();
        t.paintSelf(dl, {x, y + (h - size * textScale()) / 2});
        if (alpha < 1.0f) dl.scaleAlphaFrom(from, alpha);
    }

    // A row's picture: a colour icon of the font (icons/icons.txt, "folder-color" and on),
    // in the theme's colours. (They were rectangles drawn here, in colours of their own.)
    static void icon(fbx::xrender::DisplayList& dl, ListRow::Icon kind, float x, float mid, float alpha) {
        const char* glyph = nullptr;
        switch (kind) {
            case ListRow::Icon::None: return;
            case ListRow::Icon::Folder: glyph = ICON_FOLDER_COLOR; break;
            case ListRow::Icon::File: glyph = ICON_FILE_COLOR; break;
            case ListRow::Icon::Home: glyph = ICON_HOME_COLOR; break;
            case ListRow::Icon::Trash: glyph = ICON_TRASH_COLOR; break;
            case ListRow::Icon::Past: glyph = ICON_SNAPSHOTS_COLOR; break;
            case ListRow::Icon::Drive: glyph = ICON_DRIVE_COLOR; break;
        }
        // 22 wide (an icon's box is 1.2 times its size), its middle on `mid`: the text's
        // baseline is 0.8 of the size down, and an icon's middle 0.365 above that.
        constexpr float kSize = 18.0f;
        const size_t from = dl.commandCount();
        RenderText t(glyph, kSize);
        t.paintSelf(dl, {x, mid - kSize * (0.8f - 0.365f)});
        if (alpha < 1.0f) dl.scaleAlphaFrom(from, alpha);
    }

    mutable std::unordered_map<size_t, Shown> shown_;
    mutable std::tuple<uint64_t, float, float> shown_for_{};
};

class ListViewElement : public Element {
public:
    explicit ListViewElement(std::shared_ptr<ListViewWidget> w) {
        auto node = std::make_shared<RenderListView>();
        node->list = w;
        widget_ = std::move(w);
        renderNode_ = std::move(node);
        props();
    }
    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
    }
    void update(std::shared_ptr<Widget> w) noexcept override {
        widget_ = std::move(w);
        node().list = std::static_pointer_cast<ListViewWidget>(widget_);
        props();
    }
    // What's picked, the current row and a press under way stay (ListViewWidget::goOnFrom).
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto was = std::static_pointer_cast<ListViewWidget>(widget_), w = std::static_pointer_cast<ListViewWidget>(next);
        was->setRowAtHook(nullptr);   // (it asks this element)
        const bool gone = w->goOnFrom(*was);
        update(next);
        if (gone) XApplication::post([w] { w->tellPicked(); });   // (not in the middle of a build)
        return true;
    }
    void unmount() noexcept override {
        list().setRowAtHook(nullptr);
        parent_.reset();
    }

    void syncState() noexcept override {
        if (version_ != list().version()) {          // other rows, or the same ones again (a list that's kept up to date)
            version_ = list().version();
            clicked_ = kNone;                                      // (a first click on another folder's row)
            if (pressed_ != kNone && !samePressed()) pressed_ = kNone;
            if (node().hover != kNone && node().hover >= list().rows().size()) node().hover = kNone;
            anchor_ = kNone;
        }
        Element::syncState();
        if (const size_t row = list().takeReveal(); row != kNone) reveal_ = row;
        else if (reveal_ != kNone) reveal(std::exchange(reveal_, kNone));   // (laid out with its new rows by now)
        if (reveal_ != kNone) XApplication::requestFrame();
    }

    [[nodiscard]] bool takesEnter() const noexcept override { return true; }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        SemanticNode n = Element::getSemanticTree();
        n.role = "ListItem";
        const auto& w = static_cast<const ListViewWidget&>(*widget_);
        const size_t at = w.current() == kNone ? 0 : w.current();
        if (at < w.rows().size()) {
            n.label = w.rows()[at].text;
            n.value = w.picked(at) ? "selected" : "";
        }
        return n;
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& e) noexcept override {
        switch (e.type_) {
            case shared::InputEventType::MouseButton: return e.char_value_ != 0 ? down(e) : up(e);
            case shared::InputEventType::MouseMove:   return move(e);
            case shared::InputEventType::KeyPress:    return e.value_b_ != 0 && key(e);
            default: return false;
        }
    }

private:
    static constexpr size_t kNone = ListViewWidget::kNone;
    ListViewWidget& list() const noexcept { return static_cast<ListViewWidget&>(*widget_); }
    RenderListView& node() const noexcept { return static_cast<RenderListView&>(*renderNode_); }

    // Is what was pressed still there? (By its name and the first of its columns.)
    bool samePressed() const noexcept {
        if (pressed_ >= list().rows().size()) return false;
        const ListRow& now = list().rows()[pressed_];
        return now.text == pressed_row_.text && now.cells.size() == pressed_row_.cells.size() && (now.cells.empty() || now.cells[0] == pressed_row_.cells[0]);
    }

    void props() {
        renderNode_->setCursor(CursorShape::Pointer);
        renderNode_->setFlexGrow(widget_->flexGrow());
        renderNode_->setVisibility(widget_->isVisible());
        renderNode_->setAccessibilityLabel(widget_->accessibilityLabel());
        list().setRowAtHook([this](float x, float y) { return at(x, y); });
    }

    // The row under the pointer.
    size_t under(const shared::InputMessage& e) const noexcept { return at(static_cast<float>(e.value_a_), static_cast<float>(e.value_b_)); }
    size_t at(float wx, float wy) const noexcept {
        const Offset o = renderNode_->getAbsoluteOffset();
        const float x = wx - o.x_, y = wy - o.y_;
        if (x < 0 || x > renderNode_->getSize().width_) return kNone;
        for (auto p = renderNode_->parent(); p; p = p->parent())   // scrolled out of sight isn't there
            if (dynamic_cast<RenderScrollView*>(p.get())) {
                const float top = p->getAbsoluteOffset().y_;
                if (wy < top || wy >= top + p->getSize().height_) return kNone;
            }
        return node().rowAt(y);
    }

    bool down(const shared::InputMessage& e) {
        pressed_ = kNone;
        const size_t row = under(e);
        if (row == kNone) return false;
        const auto x = static_cast<float>(e.value_a_), y = static_cast<float>(e.value_b_);
        const auto button = XApplication::pointerButton(e);
        if (button == XApplication::PointerButton::Middle) return false;
        const auto keep = shared_from_this();                      // (what's called may replace it)
        XApplication::requestFocus(keep);
        XApplication::requestFrame();
        const float more = renderNode_->getAbsoluteOffset().x_ + renderNode_->getSize().width_ - kMore;
        if (!list().rows()[row].button.empty() && button == XApplication::PointerButton::Left && x >= more) {
            list().button(row);
            return true;
        }
        if (list().hasMenu(list().rows()[row]) && (button == XApplication::PointerButton::Right || x >= more)) {
            list().setCurrent(row);
            list().menu(row, x, y);
            return true;
        }
        if (button == XApplication::PointerButton::Right) return false;
        pressed_ = row;                                            // a click when it's let go, if it's no drag
        pressed_row_ = list().rows()[row];
        press_x_ = x;
        press_y_ = y;
        return true;
    }

    bool up(const shared::InputMessage& e) {
        const size_t row = std::exchange(pressed_, kNone);
        if (row == kNone || under(e) != row) return false;
        const auto keep = shared_from_this();
        XApplication::requestFrame();
        const bool shift = e.modifiers_ & 1u, ctrl = e.modifiers_ & 2u;
        auto& l = list();
        if (l.plain()) {
            l.open(row);
        } else if (shift) {
            const size_t from = anchor_ != kNone ? anchor_ : l.current() != kNone ? l.current() : row;
            l.setCurrent(row);
            anchor_ = from;
            l.pickRange(from, row);
        } else {
            l.setCurrent(row);
            anchor_ = row;
            if (ctrl || l.pickedCount()) {
                l.pick(row, !l.picked(row));
            } else if (l.openByDoubleClick() && !XApplication::pointerFromTouch()) {
                const auto now = std::chrono::steady_clock::now();
                const bool second = row == clicked_ && now - clicked_at_ < std::chrono::milliseconds(450);
                clicked_ = second ? kNone : row;
                clicked_at_ = now;
                if (second) l.open(row);
                else l.tellCurrent(row, true);
            } else {
                l.open(row);
            }
        }
        return true;
    }

    bool move(const shared::InputMessage& e) {
        const size_t row = under(e);
        if (row != node().hover) { node().hover = row; XApplication::requestFrame(); }
        if (pressed_ == kNone) return false;
        const float dx = static_cast<float>(e.value_a_) - press_x_, dy = static_cast<float>(e.value_b_) - press_y_;
        if (dx * dx + dy * dy <= 64.0f) return false;
        if (const auto data = list().dragData(std::exchange(pressed_, kNone)); data && !data->empty())
            XApplication::startDrag("text/uri-list", *data);
        return true;
    }

    bool key(const shared::InputMessage& e) {
        // Its own when it has the keyboard, and when nothing has; behind a dialog or a
        // menu, never.
        const auto focused = XApplication::getFocusedElement();
        if (list().plain() ? focused.get() != this : focused && focused.get() != this) return false;
        for (auto p = renderNode_; p; p = p->parent()) if (!p->isVisible()) return false;
        for (const auto& o : OverlayManager::instance().overlays()) if (o.interactive) return false;
        if (e.modifiers_ & (4u | 8u)) return false;
        auto& l = list();
        const size_t n = l.rows().size(), at = l.current();
        if (n == 0) return false;
        const bool shift = e.modifiers_ & 1u, ctrl = e.modifiers_ & 2u;
        if (l.plain() && (e.value_a_ == 57 || e.value_a_ == 30 || e.value_a_ == 1)) return false;   // nothing to pick
        const auto keep = shared_from_this();
        const RenderScrollView* view = scrollViewAround(renderNode_.get());
        const size_t page = view ? std::max<size_t>(1, static_cast<size_t>(view->getSize().height_ / RenderListView::rowHeight()) - 1) : n;
        size_t to = kNone;
        switch (e.value_a_) {
            case 103: to = at == kNone ? n - 1 : at ? at - 1 : 0; break;                           // Up
            case 108: to = at == kNone ? 0 : std::min(at + 1, n - 1); break;                       // Down
            case 102: to = 0; break;                                                               // Home
            case 107: to = n - 1; break;                                                           // End
            case 104: to = at == kNone || at < page ? 0 : at - page; break;                        // Page Up
            case 109: to = at == kNone ? std::min(page, n - 1) : std::min(at + page, n - 1); break;
            case 28: case 96: if (ctrl) return false; l.open(at == kNone ? 0 : at); return true;   // Enter
            case 57: {                                                                             // Space
                const size_t row = at == kNone ? 0 : at;
                l.setCurrent(row);
                anchor_ = row;
                l.pick(row, !l.picked(row));
                break;
            }
            case 30: if (!ctrl) return false; l.pickAll(); break;                                  // Ctrl+A
            case 1: if (!l.pickedCount()) return false; l.pickNone(); break;                       // Esc
            case 127: case 139: {                                                                  // Menu
                const size_t row = at == kNone ? 0 : at;
                if (!l.rows()[row].button.empty()) { l.button(row); return true; }
                if (!l.hasMenu(l.rows()[row])) return true;
                l.setCurrent(row);
                const Offset o = renderNode_->getAbsoluteOffset();
                l.menu(row, o.x_ + 60.0f, o.y_ + (static_cast<float>(row) + 0.5f) * RenderListView::rowHeight());
                return true;
            }
            default: return false;
        }
        if (to != kNone) {
            if (shift && !l.plain()) {
                if (anchor_ == kNone || !l.pickedCount()) anchor_ = at == kNone ? to : at;
                l.pickRange(anchor_, to);
            } else {
                anchor_ = to;
            }
            l.setCurrent(to);
            reveal(to);
            XApplication::announce(l.rows()[to].text);
            if (!l.pickedCount()) l.tellCurrent(to, false);
        }
        if (!focused) XApplication::requestFocus(keep);
        XApplication::requestFrame();
        return true;
    }

    void reveal(size_t at) {
        RenderScrollView* view = scrollViewAround(renderNode_.get());
        if (!view) return;
        const float h = RenderListView::rowHeight(), top = static_cast<float>(at) * h, room = view->getSize().height_;
        if (top < view->getScrollY()) view->setScrollY(top);
        else if (top + h > view->getScrollY() + room) view->setScrollY(top + h - room);
        view->applyScroll();
        XApplication::requestFrame();
    }

    uint64_t version_ = static_cast<uint64_t>(-1);
    size_t pressed_ = kNone, anchor_ = kNone;
    size_t clicked_ = kNone;                                       // the row a first click was on
    std::chrono::steady_clock::time_point clicked_at_{};
    ListRow pressed_row_;
    float press_x_ = 0, press_y_ = 0;
    size_t reveal_ = kNone;
};

}  // namespace

std::shared_ptr<Element> ListViewWidget::createElement() noexcept {
    return std::make_shared<ListViewElement>(std::static_pointer_cast<ListViewWidget>(shared_from_this()));
}

}  // namespace fbx::xkit
