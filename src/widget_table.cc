// The table.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

namespace fbx::xkit {

class TableElement : public Element {
public:
    explicit TableElement(std::shared_ptr<TableWidget> w) : given_(chosen(*w)) {
        widget_ = std::move(w);
        // Root is a horizontal scroller wrapping the column of header + rows, so
        // a table wider than its pane can be scrolled sideways (Shift+wheel).
        auto hscroll = std::make_shared<RenderHScroll>();
        content_ = std::make_shared<RenderFlexColumn>();
        hscroll->addChild(content_);
        renderNode_ = hscroll;
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        rebuild();
    }
    void update(std::shared_ptr<Widget> nw) noexcept override { widget_ = std::move(nw); rebuild(); }
    // How it's sorted, the row chosen and how far it's scrolled sideways stay, unless the new
    // widget was given another order or row than the one before it.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto was = std::static_pointer_cast<TableWidget>(widget_), w = std::static_pointer_cast<TableWidget>(next);
        const Chosen given = chosen(*w);
        if (given.col == given_.col && given.ascending == given_.ascending) w->setSort(was->sortCol(), was->ascending());
        if (given.row == given_.row) w->setSelectedRow(was->selectedRow());
        given_ = given;
        widget_ = next;
        rebuild(/*keep=*/true);
        return true;
    }
    void unmount() noexcept override {
        for (auto& e : row_elements_) e->unmount();
        row_elements_.clear();
        content_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme&) noexcept override { rebuild(); }

    void syncState() noexcept override {
        auto w = std::static_pointer_cast<TableWidget>(widget_);
        if (w->sortCol() != shown_sort_col_ || w->ascending() != shown_ascending_ ||
            w->selectedRow() != shown_selected_) {
            rebuild();
        } else {
            for (auto& e : row_elements_) e->syncState();
        }
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        // Shift + wheel scrolls the table horizontally, as a touchpad does by itself.
        if (const auto across = turnedAcross(event)) {
            auto hs = std::static_pointer_cast<RenderHScroll>(renderNode_);
            hs->setScrollX(hs->getScrollX() + static_cast<float>(across) / shared::kWheelNotch * 40.0f);
            return true;
        }
        if (event.type_ == shared::InputEventType::MouseMove ||
            event.type_ == shared::InputEventType::MouseButton) {
            float mx = static_cast<float>(event.value_a_);
            float my = static_cast<float>(event.value_b_);
            for (auto& e : row_elements_) {
                auto n = e->getRenderNode();
                auto o = n->getAbsoluteOffset();
                auto s = n->getSize();
                if (mx >= o.x_ && mx < o.x_ + s.width_ && my >= o.y_ && my < o.y_ + s.height_)
                    return e->handleEvent(event);
            }
            return false;
        }
        for (auto& e : row_elements_) if (e->handleEvent(event)) return true;
        return false;
    }

private:
    static MainAxisAlignment mainAxisFor(CellAlign a) noexcept {
        switch (a) {
            case CellAlign::Center: return MainAxisAlignment::Center;
            case CellAlign::Right:  return MainAxisAlignment::End;
            default:                return MainAxisAlignment::Start;
        }
    }

    // A fixed-width cell holding text aligned per the column.
    static std::shared_ptr<Widget> cell(const std::string& text, const TableColumn& col,
                                        float height, Color color) {
        const CellAlign align = col.align;
        auto t = std::make_shared<TextWidget>(text, textSize(TextRole::Body));
        t->setColor(color);
        auto box = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{t});
        box->setFixedSize(col.grow > 0.0f ? 0.0f : col.width, height);
        growCell(*box, col);
        box->setPadding(6.0f);
        box->setCrossAxisAlignment(CrossAxisAlignment::Center);
        box->setMainAxisAlignment(mainAxisFor(align));
        return box;
    }

    static void growCell(Widget& w, const TableColumn& col) {
        if (col.grow <= 0.0f) return;
        w.setFlexGrow(col.grow);
        w.setFlexBasis(col.width);
    }

    struct Chosen { int col; bool ascending; int row; };
    static Chosen chosen(const TableWidget& w) noexcept { return {w.sortCol(), w.ascending(), w.selectedRow()}; }

    // `keep`: the rows on the screen go on as the new ones at their places (take).
    void rebuild(bool keep = false) noexcept {
        std::vector<std::shared_ptr<Element>> had;
        had.swap(row_elements_);
        if (!keep) {
            for (auto& e : had) e->unmount();
            had.clear();
        }
        content_->clearChildren();

        auto w = std::static_pointer_cast<TableWidget>(widget_);
        float least = 0.0f;
        bool  grows = false;
        for (const auto& c : w->columns()) { least += c.width; grows |= c.grow > 0.0f; }
        std::static_pointer_cast<RenderHScroll>(renderNode_)->setFillFrom(grows ? least : 0.0f);
        const Theme& th = ThemeManager::getInstance().getCurrentTheme();
        auto self = shared_from_this();
        const auto& cols = w->columns();

        auto addRow = [&](const std::shared_ptr<Widget>& row_widget) {
            const size_t i = row_elements_.size();
            auto el = reconcile(i < had.size() ? std::exchange(had[i], nullptr) : nullptr, row_widget, self);
            content_->addChild(el->getRenderNode());
            row_elements_.push_back(std::move(el));
        };

        // Header: one cell per column; tapping sorts (with a direction arrow).
        std::vector<std::shared_ptr<Widget>> header_cells;
        header_cells.reserve(cols.size());
        for (int c = 0; c < static_cast<int>(cols.size()); ++c) {
            std::string title = cols[static_cast<size_t>(c)].title;
            if (w->sortable() && w->sortCol() == c) title += w->ascending() ? "  ^" : "  v";
            auto label = std::make_shared<TextWidget>(title, textSize(TextRole::Body));
            label->setColor(th.accent);
            auto box = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{label});
            const TableColumn& col = cols[static_cast<size_t>(c)];
            box->setFixedSize(col.grow > 0.0f ? 0.0f : col.width, 30.0f);
            box->setPadding(6.0f);
            box->setCrossAxisAlignment(CrossAxisAlignment::Center);
            box->setMainAxisAlignment(mainAxisFor(cols[static_cast<size_t>(c)].align));
            if (w->sortable()) {
                auto sort = std::make_shared<ButtonWidget>(box, [w, c]() { w->toggleSort(c); });
                growCell(*sort, col);
                header_cells.push_back(sort);
            } else {
                growCell(*box, col);
                header_cells.push_back(box);
            }
        }
        addRow(std::make_shared<FlexRow>(std::move(header_cells)));
        addRow(std::make_shared<DividerWidget>(1.0f));

        // Data rows in sorted order; a row tap reports its original index.
        std::vector<size_t> order =
            table::sortedOrder(w->rows(), w->sortable() ? w->sortCol() : -1, w->ascending());
        for (size_t disp = 0; disp < order.size(); ++disp) {
            size_t orig = order[disp];
            const auto& r = w->rows()[orig];
            std::vector<std::shared_ptr<Widget>> cells;
            cells.reserve(cols.size());
            for (size_t c = 0; c < cols.size(); ++c) {
                std::string txt = (c < r.size()) ? r[c] : std::string{};
                cells.push_back(cell(txt, cols[c], 28.0f, th.text));
            }
            auto row = std::make_shared<FlexRow>(std::move(cells));
            const bool sel = (static_cast<int>(orig) == w->selectedRow());
            if (w->onRowTap() || sel) {
                auto cb = w->onRowTap();
                int oi = static_cast<int>(orig);
                auto row_btn = std::make_shared<ButtonWidget>(row, [w, cb, oi]() {
                    w->setSelectedRow(oi);        // live highlight (self-managed)
                    if (cb) cb(oi);
                });
                if (w->onRowMenu())
                    row_btn->setOnSecondaryPressed([w, cb, oi] {
                        w->setSelectedRow(oi);
                        if (cb) cb(oi);
                        w->onRowMenu()(oi);
                    });
                if (sel) {
                    Color hl = th.accent; hl.a = 0.30f;   // subtle selection tint
                    row_btn->setBackgroundColor(hl);
                }
                addRow(row_btn);
            } else {
                addRow(row);
            }
        }
        for (const auto& e : had) dropElement(e);
        shown_sort_col_  = w->sortCol();
        shown_ascending_ = w->ascending();
        shown_selected_  = w->selectedRow();
    }

    std::shared_ptr<RenderNode> content_;   // the FlexColumn inside the h-scroller
    std::vector<std::shared_ptr<Element>> row_elements_;
    int  shown_sort_col_  = -2;
    bool shown_ascending_ = true;
    int  shown_selected_  = -2;
    Chosen given_;                          // what its widget came with (take)
};

std::shared_ptr<Element> TableWidget::createElement() noexcept {
    return std::make_shared<TableElement>(std::static_pointer_cast<TableWidget>(shared_from_this()));
}

// FlexibleElement — mounts a RenderFlexible that wraps the child's render node.

} // namespace fbx::xkit
