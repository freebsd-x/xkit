#pragma once

#include "xkit/widget.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fbx::xkit {

struct ListRow {
    enum class Icon : uint8_t { None, File, Folder, Drive, Home, Trash, Past };
    std::string text;
    Icon        icon = Icon::None;
    std::string detail;        // at the right, dimmer
    bool        dim = false;   // (what's been cut)
    std::vector<std::string> cells{};   // one for each column there is (setColumns)
    std::string glyph{};       // a sign of the font for an icon, in the same place: "⚡"
    std::string button{};      // at its very end, pressed by itself (setOnButton): "⏏"
    bool        menu = true;   // with setOnMenu: false, this one has none (and no "⋯")
    bool operator==(const ListRow&) const = default;
};

// A column at the right of the rows: a size, a date. Its width is at text size 100%.
struct ListColumn {
    float width = 100.0f;
    bool  right = false;       // ranged right, as numbers are
    bool operator==(const ListColumn&) const = default;
};

// A long list of one-line rows: a folder's files. Only the rows in the window are
// drawn, so ten thousand are as quick as ten. In a ScrollViewWidget.
//
// A click (or Enter) opens a row; with setOpenByDoubleClick, a mouse's double click.
// Ctrl+click and Space pick one, Shift+click and
// Shift+arrows all between; while any is picked a click picks too, which is how it
// goes with a finger. Esc lets go of them. The right button, the "⋯" at the end of a
// row and the Menu key are its menu.
//
// setPlain(true): a short list to choose from (places at the side of a window). Nothing
// is picked, the app says which row is the current one, and it takes keys only when it
// has been given them.
class ListViewWidget : public Widget {
public:
    static constexpr size_t kNone = static_cast<size_t>(-1);

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    // New rows: nothing's picked, and no row is the current one.
    void setRows(std::vector<ListRow> rows) noexcept;
    [[nodiscard]] const std::vector<ListRow>& rows() const noexcept { return rows_; }
    // Between the name and the menu; the same ones again change nothing.
    void setColumns(std::vector<ListColumn> columns) noexcept { if (columns != columns_) { columns_ = std::move(columns); ++version_; } }
    [[nodiscard]] const std::vector<ListColumn>& columns() const noexcept { return columns_; }
    void setPlain(bool b) noexcept { plain_ = b; }
    // A mouse's click only makes a row the current one, and a second click on it soon
    // after opens it, as file managers have it. A finger's tap still opens at once.
    void setOpenByDoubleClick(bool b) noexcept { double_click_ = b; }
    [[nodiscard]] bool openByDoubleClick() const noexcept { return double_click_; }
    [[nodiscard]] bool plain() const noexcept { return plain_; }
    // The row at x, y in the window (where something was dropped), or kNone.
    [[nodiscard]] size_t rowAt(float x, float y) const { return row_at_ ? row_at_(x, y) : kNone; }
    void setRowAtHook(std::function<size_t(float, float)> f) noexcept { row_at_ = std::move(f); }
    void setDim(size_t row, bool dim) noexcept { if (row < rows_.size()) rows_[row].dim = dim; }
    [[nodiscard]] uint64_t version() const noexcept { return version_; }

    void setOnOpen(std::function<void(size_t)> f) noexcept { on_open_ = std::move(f); }
    // Its menu is wanted, at x, y in the window.
    void setOnMenu(std::function<void(size_t, float x, float y)> f) noexcept { on_menu_ = std::move(f); }
    // The button at a row's end was pressed.
    void setOnButton(std::function<void(size_t)> f) noexcept { on_button_ = std::move(f); }
    void button(size_t row) const { if (on_button_ && row < rows_.size() && !rows_[row].button.empty()) on_button_(row); }
    void setOnPicked(std::function<void()> f) noexcept { on_picked_ = std::move(f); }
    // A row was made the current one, by a click (not the second of a double one) or the arrows.
    void setOnCurrent(std::function<void(size_t, bool clicked)> f) noexcept { on_current_ = std::move(f); }
    void tellCurrent(size_t row, bool clicked) const { if (on_current_ && row < rows_.size()) on_current_(row, clicked); }
    // A sign for its icon from now on; the row stays the one it was.
    void setGlyph(size_t row, std::string glyph) noexcept { if (row < rows_.size()) rows_[row].glyph = std::move(glyph); }
    // What a row is when it's dragged off (text/uri-list); nothing: it can't be.
    void setDragData(std::function<std::optional<std::string>(size_t)> f) noexcept { drag_data_ = std::move(f); }

    [[nodiscard]] bool picked(size_t row) const noexcept { return row < picked_.size() && picked_[row]; }
    [[nodiscard]] size_t pickedCount() const noexcept { return count_; }
    [[nodiscard]] std::vector<size_t> pickedRows() const;
    void pick(size_t row, bool on) noexcept;
    void pickAll() noexcept;
    void pickNone() noexcept;
    // Just the rows from one to the other.
    void pickRange(size_t from, size_t to) noexcept;

    // The row the keys are on, or kNone.
    [[nodiscard]] size_t current() const noexcept { return current_; }
    void setCurrent(size_t row) noexcept { current_ = row < rows_.size() ? row : kNone; }
    // Makes it the current one, in view at the next frame; or just the top in view.
    void show(size_t row) noexcept { setCurrent(row); reveal_ = row; }
    void showTop() noexcept { reveal_ = 0; }
    [[nodiscard]] size_t takeReveal() noexcept { return std::exchange(reveal_, kNone); }

    // For its element: this list goes on from `was`, the one on the screen till now. The rows
    // picked and the current one stay so, wherever they are now, if this one has none of its
    // own (by a row's name and the first of its columns; of two alike, the first is the first).
    // Returns whether some that were picked are gone: tellPicked, once it's on the screen.
    [[nodiscard]] bool goOnFrom(const ListViewWidget& was);
    void tellPicked() { told(); }

    void open(size_t row) const { if (on_open_ && row < rows_.size()) on_open_(row); }
    void menu(size_t row, float x, float y) const { if (on_menu_ && row < rows_.size()) on_menu_(row, x, y); }
    [[nodiscard]] bool hasMenu() const noexcept { return on_menu_ != nullptr; }
    [[nodiscard]] bool hasMenu(const ListRow& row) const noexcept { return on_menu_ && row.menu; }
    [[nodiscard]] std::optional<std::string> dragData(size_t row) const { return drag_data_ ? drag_data_(row) : std::nullopt; }

private:
    void told() { if (on_picked_) on_picked_(); }

    std::vector<ListRow> rows_;
    std::vector<bool>    picked_;
    size_t count_ = 0, current_ = kNone;
    uint64_t version_ = 0;
    std::vector<ListColumn> columns_;
    bool plain_ = false;
    bool double_click_ = false;
    std::function<void(size_t, bool)> on_current_;
    std::function<size_t(float, float)> row_at_;
    size_t reveal_ = kNone;
    std::function<void(size_t)> on_open_;
    std::function<void(size_t)> on_button_;
    std::function<void(size_t, float, float)> on_menu_;
    std::function<void()> on_picked_;
    std::function<std::optional<std::string>(size_t)> drag_data_;
};

}  // namespace fbx::xkit
