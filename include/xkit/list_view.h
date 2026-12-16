#pragma once

#include "xkit/widget.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fbx::xkit {

struct ListRow {
    enum class Icon : uint8_t { None, File, Folder, Drive };
    std::string text;
    Icon        icon = Icon::None;
    std::string detail;        // at the right, dimmer
    bool        dim = false;   // (what's been cut)
};

// A long list of one-line rows: a folder's files. Only the rows in the window are
// drawn, so ten thousand are as quick as ten. In a ScrollViewWidget.
//
// A click (or Enter) opens a row. Ctrl+click and Space pick one, Shift+click and
// Shift+arrows all between; while any is picked a click picks too, which is how it
// goes with a finger. Esc lets go of them. The right button, the "⋯" at the end of a
// row and the Menu key are its menu.
class ListViewWidget : public Widget {
public:
    static constexpr size_t kNone = static_cast<size_t>(-1);

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    // New rows: nothing's picked, and no row is the current one.
    void setRows(std::vector<ListRow> rows) noexcept;
    [[nodiscard]] const std::vector<ListRow>& rows() const noexcept { return rows_; }
    void setDim(size_t row, bool dim) noexcept { if (row < rows_.size()) rows_[row].dim = dim; }
    [[nodiscard]] uint64_t version() const noexcept { return version_; }

    void setOnOpen(std::function<void(size_t)> f) noexcept { on_open_ = std::move(f); }
    // Its menu is wanted, at x, y in the window.
    void setOnMenu(std::function<void(size_t, float x, float y)> f) noexcept { on_menu_ = std::move(f); }
    void setOnPicked(std::function<void()> f) noexcept { on_picked_ = std::move(f); }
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

    void open(size_t row) const { if (on_open_ && row < rows_.size()) on_open_(row); }
    void menu(size_t row, float x, float y) const { if (on_menu_ && row < rows_.size()) on_menu_(row, x, y); }
    [[nodiscard]] bool hasMenu() const noexcept { return on_menu_ != nullptr; }
    [[nodiscard]] std::optional<std::string> dragData(size_t row) const { return drag_data_ ? drag_data_(row) : std::nullopt; }

private:
    void told() { if (on_picked_) on_picked_(); }

    std::vector<ListRow> rows_;
    std::vector<bool>    picked_;
    size_t count_ = 0, current_ = kNone;
    uint64_t version_ = 0;
    size_t reveal_ = kNone;
    std::function<void(size_t)> on_open_;
    std::function<void(size_t, float, float)> on_menu_;
    std::function<void()> on_picked_;
    std::function<std::optional<std::string>(size_t)> drag_data_;
};

}  // namespace fbx::xkit
