#pragma once

#include "xkit/element.h"
#include "xkit/theme.h"
#include "xkit/table.h"
#include "xkit/text_edit.h"
#include "xkit/calendar.h"
#include <memory>
#include <functional>
#include <vector>
#include <string>
#include <string_view>
#include <optional>
#include <utility>
#include <algorithm>

namespace fbx::xkit {

// Base class for the Widget Tree.
class Widget : public std::enable_shared_from_this<Widget> {
public:
    virtual ~Widget() noexcept = default;

    [[nodiscard]] virtual std::shared_ptr<Element> createElement() noexcept = 0;

    // Which of its siblings this is, whatever its place: for the children of a Component's
    // build() that come, go or move (xkit/component.h). And for a row of a list made anew, so the
    // keyboard is still on it when what it says has changed (a mail that's read now).
    void setKey(std::string key) noexcept { key_ = std::move(key); }
    [[nodiscard]] const std::string& key() const noexcept { return key_; }

    // ── Common styling properties ──────────────────────────────────────────
    void setPadding(float p) noexcept { padding_ = p; }
    [[nodiscard]] float padding() const noexcept { return padding_; }

    void setBackgroundColor(Color c) noexcept { backgroundColor_ = c; hasBackground_ = true; bgRole_ = ThemeRole::None; }
    // A fill by its role (docs/DESIGN.md): it follows the theme and accent as they change.
    void setBackgroundColor(ThemeRole role, float alpha = 1.0f) noexcept {
        bgRole_ = role; bgAlpha_ = alpha; hasBackground_ = role != ThemeRole::None;
    }
    [[nodiscard]] Color backgroundColor() const noexcept {
        return bgRole_ == ThemeRole::None ? backgroundColor_
                                          : tinted(ThemeManager::getInstance().colorOf(bgRole_), bgAlpha_);
    }
    [[nodiscard]] ThemeRole backgroundRole() const noexcept { return bgRole_; }
    [[nodiscard]] float backgroundRoleAlpha() const noexcept { return bgAlpha_; }
    [[nodiscard]] bool hasBackground() const noexcept { return hasBackground_; }
    // Keep this widget's (and its children's) colours exactly as set in the
    // light theme — for media surfaces (video, image canvas, camera, map),
    // which xkit would otherwise adapt like any dark-designed panel.
    void setKeepColors(bool keep) noexcept { keepColors_ = keep; }
    [[nodiscard]] bool keepColors() const noexcept { return keepColors_; }

    // Corner rounding for the widget's background rect (0 = square). Lets any
    // container paint a rounded card/pill without a dedicated wrapper.
    void setBorderRadius(float r) noexcept { borderRadius_ = r; }
    [[nodiscard]] float borderRadius() const noexcept { return borderRadius_; }
    // Raised above what it's on (a menu, a drop-down's list, a dialog): a hairline edge in the
    // theme's border and a soft shadow round its background, so it shows on a card of the
    // same colour. (docs/DESIGN.md, Surfaces.)
    void setRaised(bool r) noexcept { raised_ = r; }
    [[nodiscard]] bool raised() const noexcept { return raised_; }

    void setFixedSize(float w, float h) noexcept { fixedWidth_ = w; fixedHeight_ = h; hasFixedSize_ = true; }
    [[nodiscard]] float fixedWidth()  const noexcept { return fixedWidth_; }
    [[nodiscard]] float fixedHeight() const noexcept { return fixedHeight_; }
    [[nodiscard]] bool hasFixedSize() const noexcept { return hasFixedSize_; }

    void setAlignment(Alignment a) noexcept { alignment_ = a; }
    [[nodiscard]] Alignment alignment() const noexcept { return alignment_; }
    // Placement within a parent StackWidget (default Inherit = follow the stack).
    void setStackAnchor(StackAnchor a) noexcept { stack_anchor_ = a; }
    [[nodiscard]] StackAnchor stackAnchor() const noexcept { return stack_anchor_; }
    // Minimum touch target in logical px (both dimensions). A button floors its
    // box to this size (content stays centred) so small icon controls stay
    // comfortably tappable (HIG/Material ~44–48px). 0 = no minimum.
    void setMinTouchSize(float px) noexcept { min_touch_size_ = px; }
    [[nodiscard]] float minTouchSize() const noexcept { return min_touch_size_; }

    // A list of rows to choose from (a column of buttons): Tab comes to it once and goes on past
    // it, and Up, Down, Home and End go through its rows. Tab comes to the row it left, or
    // the one that's chosen, or the first.
    void setArrowKeys(bool on) noexcept { arrow_keys_ = on; }
    [[nodiscard]] bool arrowKeys() const noexcept { return arrow_keys_; }
    void setChosen(bool on) noexcept { chosen_ = on; }        // on a row: what's open now
    [[nodiscard]] bool isChosen() const noexcept { return chosen_; }

    void setVisibility(bool v) noexcept { visible_ = v; }
    [[nodiscard]] bool isVisible() const noexcept { return visible_; }

    // Disabled controls ignore interaction and show a not-allowed cursor on
    // hover. Meaningful on interactive widgets (Button, Checkbox, Switch,
    // Slider); inert elsewhere.
    void setDisabled(bool d) noexcept { disabled_ = d; }
    void setEnabled(bool e)  noexcept { disabled_ = !e; }
    [[nodiscard]] bool isDisabled() const noexcept { return disabled_; }

    // Cursor shown while the pointer hovers this widget. Default (Inherit) lets
    // the widget's element pick, or inherits from an ancestor. Set it to give
    // any surface a shape declaratively — e.g. Text on an editable region.
    void setCursor(CursorShape c) noexcept { cursor_ = c; }
    [[nodiscard]] CursorShape cursor() const noexcept { return cursor_; }

    // ── Flex container properties (meaningful on FlexColumn / FlexRow) ─────
    void setGap(float g) noexcept { gap_ = g; }
    [[nodiscard]] float gap() const noexcept { return gap_; }

    void setMainAxisAlignment(MainAxisAlignment a) noexcept { main_axis_alignment_ = a; }
    [[nodiscard]] MainAxisAlignment mainAxisAlignment() const noexcept { return main_axis_alignment_; }

    void setCrossAxisAlignment(CrossAxisAlignment a) noexcept { cross_axis_alignment_ = a; }
    [[nodiscard]] CrossAxisAlignment crossAxisAlignment() const noexcept { return cross_axis_alignment_; }

    // ── Flex child properties (meaningful when inside a FlexColumn/FlexRow) ─
    void setFlexGrow(float g) noexcept { flex_grow_ = g; }
    [[nodiscard]] float flexGrow() const noexcept { return flex_grow_; }

    void setFlexShrink(float s) noexcept { flex_shrink_ = s; }
    [[nodiscard]] float flexShrink() const noexcept { return flex_shrink_; }

    void setFlexBasis(float b) noexcept { flex_basis_ = b; }
    [[nodiscard]] float flexBasis() const noexcept { return flex_basis_; }

    // ── Accessibility ──────────────────────────────────────────────────────
    // Overrides the default role/label derived from the widget type.
    void setAccessibilityLabel(std::string label) noexcept { accessibility_label_ = std::move(label); }
    void setAccessibilityRole(std::string role)   noexcept { accessibility_role_  = std::move(role);  }
    [[nodiscard]] const std::string& accessibilityLabel() const noexcept { return accessibility_label_; }
    [[nodiscard]] const std::string& accessibilityRole()  const noexcept { return accessibility_role_;  }

    // ── Margin ─────────────────────────────────────────────────────────────
    void setMargin(float top, float right, float bottom, float left) noexcept {
        margin_top_ = top; margin_right_ = right;
        margin_bottom_ = bottom; margin_left_ = left;
    }
    void setMarginAll(float m) noexcept { setMargin(m, m, m, m); }
    void setMarginSymmetric(float vertical, float horizontal) noexcept {
        setMargin(vertical, horizontal, vertical, horizontal);
    }
    [[nodiscard]] float marginTop()    const noexcept { return margin_top_; }
    [[nodiscard]] float marginRight()  const noexcept { return margin_right_; }
    [[nodiscard]] float marginBottom() const noexcept { return margin_bottom_; }
    [[nodiscard]] float marginLeft()   const noexcept { return margin_left_; }

protected:
    float padding_{0};
    Color backgroundColor_{0,0,0,0};
    bool hasBackground_{false};
    ThemeRole bgRole_{ThemeRole::None};
    float bgAlpha_{1.0f};
    bool keepColors_{false};
    float borderRadius_{0};
    bool raised_{false};
    float fixedWidth_{0}, fixedHeight_{0};
    bool hasFixedSize_{false};
    Alignment alignment_{Alignment::Start};
    StackAnchor stack_anchor_{StackAnchor::Inherit};
    float min_touch_size_{0.0f};
    bool  arrow_keys_{false}, chosen_{false};
    bool visible_{true};
    bool disabled_{false};
    CursorShape cursor_{CursorShape::Inherit};

    // Flex container
    float gap_{0.0f};
    MainAxisAlignment  main_axis_alignment_{MainAxisAlignment::Start};
    CrossAxisAlignment cross_axis_alignment_{CrossAxisAlignment::Start};

    // Flex child
    float flex_grow_{0.0f};
    float flex_shrink_{1.0f};
    float flex_basis_{-1.0f};

    // Margin
    float margin_top_{0.0f};
    float margin_right_{0.0f};
    float margin_bottom_{0.0f};
    float margin_left_{0.0f};

    // Accessibility
    std::string accessibility_label_;
    std::string accessibility_role_;

    std::string key_;
};

class Spacer : public Widget {
public:
    Spacer(float w, float h, bool is_flexible = false) noexcept 
        : width_(w), height_(h), flexible_(is_flexible) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    float width() const { return width_; }
    float height() const { return height_; }
    bool flexible() const { return flexible_; }
private:
    float width_, height_;
    bool flexible_;
};

class ContainerWidget : public Widget {
public:
    ContainerWidget(std::shared_ptr<Widget> child = nullptr) noexcept : child_(std::move(child)) {}
    ContainerWidget(float width, float height, std::shared_ptr<Widget> child = nullptr) noexcept 
        : child_(std::move(child)) { setFixedSize(width, height); }

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] std::shared_ptr<Widget> child() const noexcept { return child_; }
private:
    std::shared_ptr<Widget> child_;
};

class FlexColumn : public Widget {
public:
    explicit FlexColumn(std::vector<std::shared_ptr<Widget>> children = {}) noexcept
        : children_(std::move(children)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::vector<std::shared_ptr<Widget>>& children() const noexcept { return children_; }
    void addChild(std::shared_ptr<Widget> child) { children_.push_back(std::move(child)); }
    void clearChildren() {
        // Swap out first so children_ is empty before any child destructor runs.
        // This prevents re-entrancy if a child callback calls addChild/clearChildren.
        std::vector<std::shared_ptr<Widget>> tmp;
        tmp.swap(children_);
    }
    [[nodiscard]] size_t childCount() const noexcept { return children_.size(); }
    [[nodiscard]] std::shared_ptr<Widget> childAt(size_t i) const noexcept {
        return i < children_.size() ? children_[i] : nullptr;
    }
private:
    std::vector<std::shared_ptr<Widget>> children_;
};

class FlexRow : public Widget {
public:
    explicit FlexRow(std::vector<std::shared_ptr<Widget>> children = {}) noexcept
        : children_(std::move(children)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::vector<std::shared_ptr<Widget>>& children() const noexcept { return children_; }
    void addChild(std::shared_ptr<Widget> child) { children_.push_back(std::move(child)); }
    void clearChildren() {
        std::vector<std::shared_ptr<Widget>> tmp;
        tmp.swap(children_);
    }
    [[nodiscard]] size_t childCount() const noexcept { return children_.size(); }
    [[nodiscard]] std::shared_ptr<Widget> childAt(size_t i) const noexcept {
        return i < children_.size() ? children_[i] : nullptr;
    }
private:
    std::vector<std::shared_ptr<Widget>> children_;
};

// Horizontal tab strip: a row of selectable headers, each with an optional close
// button. Presentational only — the app owns the tab state (see TabModel for the
// active-index mutation logic) and passes the titles + active index; taps invoke
// the callbacks with the tab index. Its children are its headers (rows of buttons),
// laid out as a FlexRow's; their colours are the theme's by name.
class TabBarWidget : public Widget {
public:
    using OnSelect = std::function<void(int)>;
    using OnClose  = std::function<void(int)>;

    TabBarWidget(std::vector<std::string> titles, int active,
                 OnSelect on_select = nullptr, OnClose on_close = nullptr) noexcept
        : titles_(std::move(titles)), active_(active),
          on_select_(std::move(on_select)), on_close_(std::move(on_close)) {
        setGap(2.0f);
        setCrossAxisAlignment(CrossAxisAlignment::Center);
    }

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    // The headers: the same ones each time, or they'd be new on the screen each frame.
    [[nodiscard]] const std::vector<std::shared_ptr<Widget>>& children() const noexcept;

    void setClosable(bool c) noexcept {
        if (c != closable_) headers_.clear();
        closable_ = c;
    }

    [[nodiscard]] const std::vector<std::string>& titles() const noexcept { return titles_; }
    [[nodiscard]] int  active()   const noexcept { return active_; }
    [[nodiscard]] bool closable() const noexcept { return closable_; }

private:
    std::vector<std::string> titles_;
    int      active_;
    OnSelect on_select_;
    OnClose  on_close_;
    bool     closable_{true};
    mutable std::vector<std::shared_ptr<Widget>> headers_;   // made when first asked for
};

// A select/dropdown control: a trigger showing the current selection that opens
// a popup list of options (via the overlay layer). Presentational + self-
// contained — the app passes the options + selected index and gets onChange(i)
// when the user picks one; the popup opens anchored to the trigger and dismisses
// on selection or outside click. Requires the OverlayHost (present on every app
// root via XApplication::Run).
class DropdownWidget : public Widget {
public:
    using OnChange = std::function<void(int)>;

    DropdownWidget(std::vector<std::string> options, int selected,
                   OnChange on_change = nullptr,
                   std::string placeholder = "Select…") noexcept
        : options_(std::move(options)), selected_(selected),
          on_change_(std::move(on_change)), placeholder_(std::move(placeholder)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    // Self-managed selection: the dropdown updates its own index when the user
    // picks (so its trigger reflects the choice live in a retained tree), then
    // notifies via onChange. The app reads selected() at use time.
    void setSelected(int i) noexcept { selected_ = i; }

    [[nodiscard]] const std::vector<std::string>& options() const noexcept { return options_; }
    [[nodiscard]] int              selected()   const noexcept { return selected_; }
    [[nodiscard]] const OnChange&  onChange()   const noexcept { return on_change_; }
    [[nodiscard]] std::string      selectedLabel() const noexcept {
        return (selected_ >= 0 && selected_ < static_cast<int>(options_.size()))
                   ? options_[static_cast<size_t>(selected_)] : placeholder_;
    }

private:
    std::vector<std::string> options_;
    int                      selected_;
    OnChange                 on_change_;
    std::string              placeholder_;
};

// A date field: a trigger showing the selected date that opens a month-grid
// calendar popup on the overlay layer (like Dropdown). Picking a day selects it
// and closes; the ‹ › header buttons page months. Self-managed — the trigger
// reflects the current value in a retained tree; read value() at use and
// setValue() to seed. Requires the OverlayHost (every app root has one via
// XApplication::Run). Date math lives in xkit/calendar.h.
class DatePickerWidget : public Widget {
public:
    using OnChangeCallback = std::function<void(Date)>;

    explicit DatePickerWidget(Date value = {}, OnChangeCallback on_change = nullptr) noexcept
        : value_(calendar::clampToMonth(value.year, value.month, value.day)),
          on_change_(std::move(on_change)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    [[nodiscard]] Date value() const noexcept { return value_; }
    void setValue(Date d) noexcept { value_ = calendar::clampToMonth(d.year, d.month, d.day); }

    void setOnChange(OnChangeCallback cb) noexcept { on_change_ = std::move(cb); }
    [[nodiscard]] const OnChangeCallback& onChange() const noexcept { return on_change_; }

    // Trigger label, default ISO "YYYY-MM-DD"; overridable.
    void setFormatter(std::function<std::string(Date)> f) noexcept { formatter_ = std::move(f); }
    [[nodiscard]] std::string formatValue() const;   // defined in widget.cc

private:
    Date value_;
    OnChangeCallback on_change_;
    std::function<std::string(Date)> formatter_;
};

// A data table: fixed-width columns with header cells over string-cell rows.
// Clicking a header sorts by that column (toggling direction) — self-managed,
// numeric-aware (see table::sortedOrder). Optional onRowTap receives the row's
// ORIGINAL index (stable across sorting). In-layout, no overlay.
class TableWidget : public Widget {
public:
    using OnRowTap = std::function<void(int)>;

    TableWidget(std::vector<TableColumn> columns,
                std::vector<std::vector<std::string>> rows,
                OnRowTap on_row_tap = nullptr) noexcept
        : columns_(std::move(columns)), rows_(std::move(rows)),
          on_row_tap_(std::move(on_row_tap)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    void setSortable(bool s) noexcept { sortable_ = s; }
    // Sort by column i, toggling direction if it's already the sort column.
    void toggleSort(int i) noexcept {
        if (sort_col_ == i) ascending_ = !ascending_;
        else { sort_col_ = i; ascending_ = true; }
    }

    // Sorted by column i (-1: as the rows come).
    void setSort(int i, bool ascending) noexcept { sort_col_ = i; ascending_ = ascending; }

    // Highlight a row by its ORIGINAL index (-1 = none). A row tap sets this
    // itself (live highlight); apps can also seed/persist it across rebuilds.
    void setSelectedRow(int orig) noexcept { selected_ = orig; }
    [[nodiscard]] int selectedRow() const noexcept { return selected_; }

    [[nodiscard]] const std::vector<TableColumn>&              columns() const noexcept { return columns_; }
    [[nodiscard]] const std::vector<std::vector<std::string>>& rows()    const noexcept { return rows_; }
    [[nodiscard]] const OnRowTap& onRowTap()  const noexcept { return on_row_tap_; }
    // A right-click on a row, which is selected by it first.
    void setOnRowMenu(OnRowTap cb) noexcept { on_row_menu_ = std::move(cb); }
    [[nodiscard]] const OnRowTap& onRowMenu() const noexcept { return on_row_menu_; }
    [[nodiscard]] bool sortable()  const noexcept { return sortable_; }
    [[nodiscard]] int  sortCol()   const noexcept { return sort_col_; }
    [[nodiscard]] bool ascending() const noexcept { return ascending_; }

private:
    std::vector<TableColumn>              columns_;
    std::vector<std::vector<std::string>> rows_;
    OnRowTap                              on_row_tap_, on_row_menu_;
    bool                                  sortable_  = true;
    int                                   sort_col_  = -1;   // -1 = unsorted
    bool                                  ascending_ = true;
    int                                   selected_  = -1;   // highlighted row (original index)
};

// A connected row of mutually-exclusive segments (iOS-style). Self-managed like
// DropdownWidget: tapping a segment selects it and fires onChange; the highlight
// moves live. Segments are uniform fixed width. A compact in-layout alternative
// to a radio group for 2–5 short options.
class SegmentedControlWidget : public Widget {
public:
    using OnChange = std::function<void(int)>;

    SegmentedControlWidget(std::vector<std::string> segments, int selected,
                           OnChange on_change = nullptr, float segment_width = 90.0f) noexcept
        : segments_(std::move(segments)), selected_(selected),
          on_change_(std::move(on_change)), segment_width_(segment_width) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    void setSelected(int i) noexcept { selected_ = i; }

    [[nodiscard]] const std::vector<std::string>& segments() const noexcept { return segments_; }
    [[nodiscard]] int             selected()     const noexcept { return selected_; }
    [[nodiscard]] const OnChange& onChange()     const noexcept { return on_change_; }
    [[nodiscard]] float           segmentWidth() const noexcept { return segment_width_; }
    [[nodiscard]] std::string     selectedLabel() const noexcept {
        return (selected_ >= 0 && selected_ < static_cast<int>(segments_.size()))
                   ? segments_[static_cast<size_t>(selected_)] : std::string{};
    }

private:
    std::vector<std::string> segments_;
    int                      selected_;
    OnChange                 on_change_;
    float                    segment_width_;
};

// Wraps a child and shows a small text tooltip after the pointer hovers it for
// a delay; hides on leave or click. The tooltip is a pointer-transparent overlay
// (never intercepts input). Requires the OverlayHost (every app root has one).
class TooltipWidget : public Widget {
public:
    TooltipWidget(std::shared_ptr<Widget> child, std::string text,
                  int delay_ms = 500) noexcept
        : child_(std::move(child)), text_(std::move(text)), delay_ms_(delay_ms) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] std::shared_ptr<Widget> child() const noexcept { return child_; }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    [[nodiscard]] int delayMs() const noexcept { return delay_ms_; }
    // Words worked out when it shows (a battery's charge, today's date), in
    // place of the fixed text; nothing is shown when they come back empty.
    void setTextFrom(std::function<std::string()> from) noexcept { text_from_ = std::move(from); }
    [[nodiscard]] std::string textNow() const { return text_from_ ? text_from_() : text_; }

    // Pure show decision, exposed for testing: show once the pointer has hovered
    // continuously past the delay, and only while not already shown or suppressed
    // (suppression clears on leave; set by a click).
    [[nodiscard]] static bool shouldShow(bool hovering, bool shown, bool suppressed,
                                         long elapsed_ms, long delay_ms) noexcept {
        return hovering && !shown && !suppressed && elapsed_ms >= delay_ms;
    }

private:
    std::shared_ptr<Widget> child_;
    std::string             text_;
    int                     delay_ms_;
    std::function<std::string()> text_from_;
};

class TextWidget : public Widget {
public:
    TextWidget(std::string text, float font_size) noexcept : text_(std::move(text)), font_size_(font_size) {}
    // By its style's name (docs/DESIGN.md "Text"): its size and weight.
    TextWidget(std::string text, TextRole style) noexcept : text_(std::move(text)) { setTextRole(style); }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    void setText(std::string text) noexcept { text_ = std::move(text); }
    // Alias matching getText() convention used in some call sites
    [[nodiscard]] const std::string& getText() const noexcept { return text_; }
    void setColor(Color c) noexcept { color_ = c; hasColor_ = true; colorRole_ = ThemeRole::None; }
    void setColor(float r, float g, float b, float a) noexcept { setColor(Color{r,g,b,a}); }
    // A colour by its role (docs/DESIGN.md): it follows the theme and accent as they change.
    void setColor(ThemeRole role) noexcept { colorRole_ = role; hasColor_ = role != ThemeRole::None; }
    [[nodiscard]] ThemeRole colorRole() const noexcept { return colorRole_; }
    void setFontSize(float sz) noexcept { font_size_ = sz; }
    void setTextRole(TextRole style) noexcept { font_size_ = textSize(style); font_weight_ = textWeight(style); }
    // Font selection — propagated to TextData.font_family_/font_weight_/font_style_
    void setFontFamily(std::string family) noexcept { font_family_ = std::move(family); }
    void setFontWeight(uint16_t weight) noexcept { font_weight_ = weight; } // CSS weight: 400=Regular, 700=Bold
    void setFontStyle(uint8_t style) noexcept { font_style_ = style; }     // 0=Normal, 1=Italic
    // Lines broken to fit the width it's given (a hint, an explanation), not one line
    // running on past its place. Off by default: a label stays one line.
    void setWrap(bool b) noexcept { wrap_ = b; }
    [[nodiscard]] bool wraps() const noexcept { return wrap_; }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    [[nodiscard]] constexpr float font_size() const noexcept { return font_size_; }
    [[nodiscard]] Color color() const noexcept {
        return colorRole_ == ThemeRole::None ? color_ : ThemeManager::getInstance().colorOf(colorRole_);
    }
    [[nodiscard]] bool hasColor() const noexcept { return hasColor_; }
    [[nodiscard]] const std::string& fontFamily() const noexcept { return font_family_; }
    [[nodiscard]] uint16_t fontWeight() const noexcept { return font_weight_; }
    [[nodiscard]] uint8_t  fontStyle()  const noexcept { return font_style_; }
private:
    std::string text_;
    float font_size_;
    Color color_{1,1,1,1};
    bool hasColor_{false};
    ThemeRole colorRole_{ThemeRole::None};
    std::string font_family_;   // empty = default UI font
    uint16_t    font_weight_{0}; // 0 = inherit default (400)
    uint8_t     font_style_{0};  // 0 = Normal
    bool        wrap_{false};
};

class ButtonWidget : public Widget {
public:
    using OnPressedCallback = std::function<void()>;

    // Full constructor: child widget + optional callback
    ButtonWidget(std::shared_ptr<Widget> child, OnPressedCallback onPressed = nullptr) noexcept
        : child_(std::move(child)), onPressed_(std::move(onPressed)) {}

    // Convenience: string label shorthand — creates an internal TextWidget
    explicit ButtonWidget(std::string label, OnPressedCallback onPressed = nullptr) noexcept
        : child_(std::make_shared<TextWidget>(std::move(label), textSize(TextRole::Body))),
          onPressed_(std::move(onPressed)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] std::shared_ptr<Widget> child()      const noexcept { return child_; }
    // Alias used by call sites that expect getContent()
    [[nodiscard]] std::shared_ptr<Widget> getContent() const noexcept { return child_; }
    [[nodiscard]] const OnPressedCallback& onPressed() const noexcept { return onPressed_; }
    void setOnPressed(OnPressedCallback cb) noexcept { onPressed_ = std::move(cb); }

    // Fired on a right-click (secondary press) instead of onPressed — e.g. to
    // open a context menu. Left/middle/touch still fire onPressed.
    [[nodiscard]] const OnPressedCallback& onSecondaryPressed() const noexcept { return onSecondaryPressed_; }
    void setOnSecondaryPressed(OnPressedCallback cb) noexcept { onSecondaryPressed_ = std::move(cb); }

    // Convenience setters that forward to the internal TextWidget if present
    void setText(std::string text) noexcept {
        if (auto* tw = dynamic_cast<TextWidget*>(child_.get())) tw->setText(std::move(text));
    }
    [[nodiscard]] std::string getText() const noexcept {
        if (auto* tw = dynamic_cast<TextWidget*>(child_.get())) return tw->getText();
        return {};
    }
    void setFontSize(float sz) noexcept {
        if (auto* tw = dynamic_cast<TextWidget*>(child_.get())) tw->setFontSize(sz);
    }
    void setColor(float r, float g, float b, float a) noexcept {
        if (auto* tw = dynamic_cast<TextWidget*>(child_.get())) tw->setColor(r, g, b, a);
    }
    void setColor(Color c) noexcept {
        if (auto* tw = dynamic_cast<TextWidget*>(child_.get())) tw->setColor(c);
    }
    void setColor(ThemeRole role) noexcept {
        if (auto* tw = dynamic_cast<TextWidget*>(child_.get())) tw->setColor(role);
    }
    void onClick(OnPressedCallback cb) noexcept { onPressed_ = std::move(cb); }
    void click() { if (onPressed_) onPressed_(); }   // what a press does, from code
    // Disabled state is inherited from Widget (setDisabled/isDisabled).

private:
    std::shared_ptr<Widget> child_;
    OnPressedCallback onPressed_;
    OnPressedCallback onSecondaryPressed_;
};

class ScrollViewWidget : public Widget {
public:
    explicit ScrollViewWidget(std::shared_ptr<Widget> child) noexcept
        : child_(std::move(child)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] std::shared_ptr<Widget> child() const noexcept { return child_; }
    // What's inside is at least as tall as the view (an editor: a click below the last
    // line is in the text too). Before it's on screen.
    void setFills(bool b) noexcept { fills_ = b; }
    [[nodiscard]] bool fills() const noexcept { return fills_; }
    // How much of it is still below what shows, in pixels: to bring more when that gets
    // little. Nothing is (0) until it's on screen.
    [[nodiscard]] float below() const { return below_hook_ ? below_hook_() : 0.0f; }
    // How far it's scrolled: what comes in above or below doesn't change that, a person does.
    [[nodiscard]] float above() const { return above_hook_ ? above_hook_() : 0.0f; }
    [[nodiscard]] bool onScreen() const noexcept { return below_hook_ != nullptr; }
    void scrollToTop() const { if (top_hook_) top_hook_(); }
    // For its element.
    void setScrollHooks(std::function<float()> below, std::function<float()> above, std::function<void()> top) noexcept {
        below_hook_ = std::move(below);
        above_hook_ = std::move(above);
        top_hook_ = std::move(top);
    }
    // What's inside sees every turn of the wheel first, and what it takes doesn't scroll (a
    // web page's scripts: a map in it zooms). Without it, it sees those with Shift or Ctrl.
    void setWheelInside(bool b) noexcept { wheel_inside_ = b; }
    [[nodiscard]] bool wheelInside() const noexcept { return wheel_inside_; }
private:
    std::shared_ptr<Widget> child_;
    bool fills_{false};
    std::function<float()> below_hook_, above_hook_;
    std::function<void()>  top_hook_;
    bool wheel_inside_{false};
};

class TextInputWidget : public Widget {
public:
    using OnChangedCallback = std::function<void(const std::string&)>;
    // Fired when the user presses Enter/Return, with the final text — for URL
    // bars, search fields and forms that act on commit rather than each keystroke.
    using OnSubmitCallback  = std::function<void(const std::string&)>;

    explicit TextInputWidget(std::string initial_text = "") noexcept
        : text_(std::move(initial_text)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::string& text()    const noexcept { return text_; }
    [[nodiscard]] const std::string& getText() const noexcept { return text_; }

    void setOnChanged(OnChangedCallback cb) noexcept { onChange_ = std::move(cb); }
    [[nodiscard]] const OnChangedCallback& onChange() const noexcept { return onChange_; }
    void setOnSubmit(OnSubmitCallback cb) noexcept { onSubmit_ = std::move(cb); }
    [[nodiscard]] const OnSubmitCallback& onSubmit() const noexcept { return onSubmit_; }

    void setText(std::string text) noexcept { text_ = std::move(text); }
    void setPlaceholder(std::string hint) noexcept { placeholder_ = std::move(hint); }
    [[nodiscard]] const std::string& placeholder() const noexcept { return placeholder_; }

    // Select everything in the field, so typing replaces it (an address bar's Ctrl+L).
    void selectAll() noexcept { if (select_all_hook_) select_all_hook_(); }
    void setSelectAllHook(std::function<void()> f) noexcept { select_all_hook_ = std::move(f); }

    // Password mode: the field stores the real text (text() returns it for auth)
    // but renders each character as '*' so it isn't shown on screen.
    void setPasswordMode(bool b) noexcept { password_ = b; }
    [[nodiscard]] bool passwordMode() const noexcept { return password_; }

    // Glyph size for the field's text/caret. Defaults to 16; raise it so the
    // text isn't dwarfed by a tall input box.
    void setFontSize(float f) noexcept { font_size_ = f; }
    [[nodiscard]] float fontSize() const noexcept { return font_size_; }

    // locale: 0=passthrough, 1=Japanese romaji→hiragana
    void setLocale(uint32_t locale) noexcept { locale_ = locale; }
    [[nodiscard]] uint32_t locale() const noexcept { return locale_; }

    // Autofocus: grab keyboard focus as soon as the element mounts, so a form's
    // first field is typeable without a click. Set before Run().
    void setAutofocus(bool b) noexcept { autofocus_ = b; }
    [[nodiscard]] bool autofocus() const noexcept { return autofocus_; }

    // Programmatic focus. The element installs a hook on mount; focus() then
    // routes keyboard input to this field — e.g. Enter on a username field can
    // advance focus to the password field.
    void setFocusHook(std::function<void()> f) noexcept { focus_hook_ = std::move(f); }
    void focus() const { if (focus_hook_) focus_hook_(); }

private:
    std::function<void()> select_all_hook_;
    std::string text_;
    std::string placeholder_;
    OnChangedCallback onChange_;
    OnSubmitCallback  onSubmit_;
    uint32_t locale_{0};
    bool autofocus_{false};
    bool password_{false};
    float font_size_{16.0f};
    std::function<void()> focus_hook_;
};

// Multi-line text field: a caret and selection (keys, clicks, drags, double and
// triple clicks), soft word-wrap, undo/redo and the clipboard. Return inserts a
// newline; Ctrl+Return fires onSubmit for forms that want an explicit "send".
// Wrap it in a ScrollViewWidget for long content: only the lines in the window
// are drawn, and the view follows the caret as keys move it.
class MultilineTextInputWidget : public Widget {
public:
    using OnChangedCallback = std::function<void(const std::string&)>;
    using OnSubmitCallback  = std::function<void(const std::string&)>;

    explicit MultilineTextInputWidget(std::string initial_text = "") noexcept
        : text_(std::move(initial_text)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::string& text()    const noexcept { return text_; }
    [[nodiscard]] const std::string& getText() const noexcept { return text_; }

    void setOnChanged(OnChangedCallback cb) noexcept { onChange_ = std::move(cb); }
    [[nodiscard]] const OnChangedCallback& onChange() const noexcept { return onChange_; }
    // Fired on Ctrl+Return with the final text (Return alone inserts a newline).
    void setOnSubmit(OnSubmitCallback cb) noexcept { onSubmit_ = std::move(cb); }
    [[nodiscard]] const OnSubmitCallback& onSubmit() const noexcept { return onSubmit_; }

    void setText(std::string text) noexcept { text_ = std::move(text); }
    void setPlaceholder(std::string hint) noexcept { placeholder_ = std::move(hint); }
    [[nodiscard]] const std::string& placeholder() const noexcept { return placeholder_; }

    void setFontSize(float f) noexcept { font_size_ = f; }
    [[nodiscard]] float fontSize() const noexcept { return font_size_; }

    void setAutofocus(bool b) noexcept { autofocus_ = b; }
    [[nodiscard]] bool autofocus() const noexcept { return autofocus_; }

    void setFocusHook(std::function<void()> f) noexcept { focus_hook_ = std::move(f); }
    void focus() const { if (focus_hook_) focus_hook_(); }

    // The caret and the selection, as byte offsets into text(): the caret is at
    // cursor, the selection runs from anchor to it (anchor == cursor: none).
    struct Caret { std::size_t cursor = 0, anchor = 0; };
    using OnCaretCallback = std::function<void(Caret)>;
    // Where they were after the last thing the user or the app did in the field.
    [[nodiscard]] Caret caret() const noexcept { return caret_; }
    // Called when either moves (typing, clicks, keys, select(), replaceRange()).
    void setOnCaret(OnCaretCallback cb) noexcept { onCaret_ = std::move(cb); }
    [[nodiscard]] const OnCaretCallback& onCaret() const noexcept { return onCaret_; }
    // Select anchor..cursor (clamped to the text) and scroll the caret into view.
    void select(std::size_t anchor, std::size_t cursor) const { if (select_hook_) select_hook_(anchor, cursor); }
    // Replace [begin, end) with s as one undoable edit; the caret goes after it.
    // Calls onChanged, as typing would.
    void replaceRange(std::size_t begin, std::size_t end, const std::string& s) const {
        if (replace_hook_) replace_hook_(begin, end, s);
    }

    // What Tab inserts: "\t", or four spaces, say, for an editor. Unset (""), Tab
    // moves the focus on, as in any other field.
    void setTabText(std::string t) noexcept { tab_text_ = std::move(t); }
    [[nodiscard]] const std::string& tabText() const noexcept { return tab_text_; }
    // Return starts the new line with the current line's leading spaces and tabs.
    void setAutoIndent(bool b) noexcept { auto_indent_ = b; }
    [[nodiscard]] bool autoIndent() const noexcept { return auto_indent_; }

    // For an editor, all off unless asked for:
    // Numbers of the lines, left of the text, the caret's line marked.
    void setLineNumbers(bool b) noexcept { line_numbers_ = b; }
    [[nodiscard]] bool lineNumbers() const noexcept { return line_numbers_; }
    // With numbers: a block (the lines further in below one) can be folded away, by the arrow
    // beside its first line or Ctrl+Shift+[ and Ctrl+Shift+]. It opens where the caret goes.
    void setFolding(bool b) noexcept { folding_ = b; }
    [[nodiscard]] bool folding() const noexcept { return folding_; }
    // Off, a line stays one line and the field scrolls sideways (Shift+wheel, or after
    // the caret). A line over 10,000 bytes is wrapped all the same.
    void setWrap(bool b) noexcept { wrap_ = b; }
    [[nodiscard]] bool wrap() const noexcept { return wrap_; }
    // Read-only: the user can select and copy (mouse, Shift+arrows, Ctrl+A, Ctrl+C)
    // but not change the text. No caret, Tab moves on, the input method stays off,
    // and other keys go on to the app's shortcuts. The app still changes it
    // (setText, appendText, replaceRange). For a log or a chat transcript: text
    // the app adds at the end keeps the user's selection, and a field scrolled to
    // its bottom stays at the bottom.
    void setReadOnly(bool b) noexcept { read_only_ = b; }
    [[nodiscard]] bool readOnly() const noexcept { return read_only_; }
    // Add to the end (a log line, a reply as it streams in).
    void appendText(std::string_view s) { text_.append(s); }
    // Colours. Called for lines as they are needed, in order: what it returned for
    // the line before (0 for the first), the line without its newline, and where its
    // pieces go (in order, not overlapping). It returns what the next line starts in (inside a comment,
    // say). Must depend on nothing else. Null: none.
    using Highlighter = std::function<uint32_t(uint32_t state, std::string_view line, std::vector<TextSpan>& out)>;
    void setHighlighter(Highlighter h) { highlighter_ = std::move(h); ++highlighter_version_; }
    [[nodiscard]] const Highlighter& highlighter() const noexcept { return highlighter_; }
    [[nodiscard]] uint32_t highlighterVersion() const noexcept { return highlighter_version_; }

    // Pieces of the text with a light box behind them (a bracket and its partner, what's
    // searched for): bytes from and to, in the text as it is; set them again when it changes.
    // One with nothing in it is a caret's line: where else what's typed goes.
    using Marks = std::vector<std::pair<std::size_t, std::size_t>>;
    void setMarks(Marks m) noexcept { marks_ = std::move(m); }
    [[nodiscard]] const Marks& marks() const noexcept { return marks_; }
    // A bar beside the numbers of some lines, from 0 and in order: what's new since the last
    // version, say. Removed: something was there, above that line. Shown with setLineNumbers().
    enum class LineMark : uint8_t { Added, Changed, Removed };
    struct MarkedLines {
        uint32_t line = 0, lines = 1;
        LineMark mark = LineMark::Added;
        bool operator==(const MarkedLines&) const = default;
    };
    void setLineMarks(std::vector<MarkedLines> m) noexcept { line_marks_ = std::move(m); }
    [[nodiscard]] const std::vector<MarkedLines>& lineMarks() const noexcept { return line_marks_; }
    // Asked before a letter is typed ('\n' for Return, '\b' for Backspace), with text() and
    // caret() as they are then. True: the app did it its own way, with replaceRange() and
    // select() (a closing bracket added, a line's indent). Not asked for what an input method
    // composes, what's pasted, or keys held with Ctrl.
    using OnTypingCallback = std::function<bool(char32_t)>;
    void setOnTyping(OnTypingCallback cb) noexcept { onTyping_ = std::move(cb); }
    [[nodiscard]] const OnTypingCallback& onTyping() const noexcept { return onTyping_; }

    // All of one text being edited, to change between several in one field (tabs):
    // the text, the caret, what can be undone and where it's scrolled.
    struct Session {
        TextEditState edit;
        UndoHistory   history;
        float scroll_x = 0.0f, scroll_y = 0.0f;
        std::vector<std::size_t> folds;          // where the folded lines start
    };
    // Show `next`; gives back what was there. Not an edit: onChanged isn't called
    // (except for a syllable still being composed, which goes into the old text first).
    [[nodiscard]] Session swapSession(Session next) {
        if (swap_hook_) return swap_hook_(std::move(next));
        Session old;
        if (waiting_) old = std::move(*waiting_);
        old.edit.text = text_;
        old.edit.clamp();
        waiting_ = std::move(next);
        text_ = waiting_->edit.text;
        caret_ = {waiting_->edit.cursor, waiting_->edit.anchor};
        return old;
    }
    // For the field's element, like the hooks below.
    void setSwapHook(std::function<Session(Session)> f) { swap_hook_ = std::move(f); }
    [[nodiscard]] std::optional<Session> takeWaiting() noexcept { return std::exchange(waiting_, std::nullopt); }

    // For the field's element: what select() and replaceRange() reach, and where
    // it reports the caret.
    void setEditHooks(std::function<void(std::size_t, std::size_t)> select,
                      std::function<void(std::size_t, std::size_t, const std::string&)> replace) noexcept {
        select_hook_ = std::move(select);
        replace_hook_ = std::move(replace);
    }
    void noteCaret(Caret c) noexcept { caret_ = c; }

private:
    std::string text_;
    std::string placeholder_;
    OnChangedCallback onChange_;
    OnSubmitCallback  onSubmit_;
    OnCaretCallback   onCaret_;
    bool autofocus_{false};
    bool auto_indent_{false};
    bool line_numbers_{false};
    bool folding_{false};
    bool wrap_{true};
    bool read_only_{false};
    Highlighter highlighter_;
    uint32_t highlighter_version_{0};
    std::function<Session(Session)> swap_hook_;
    std::optional<Session> waiting_;   // shown before the field was on screen
    Marks marks_;
    std::vector<MarkedLines> line_marks_;
    OnTypingCallback onTyping_;
    float font_size_{16.0f};
    std::string tab_text_;
    Caret caret_{};
    std::function<void()> focus_hook_;
    std::function<void(std::size_t, std::size_t)> select_hook_;
    std::function<void(std::size_t, std::size_t, const std::string&)> replace_hook_;
};

class ImageWidget : public Widget {
public:
    // Load from a file path (PNG, JPEG, etc.)
    explicit ImageWidget(std::string path) noexcept
        : path_(std::move(path)) {}

    // Raw RGBA pixel buffer (4 bytes per pixel, row-major).
    // Used by PDF viewer and other runtime-rendered surfaces.
    ImageWidget(std::vector<uint8_t> pixels, uint32_t w, uint32_t h) noexcept
        : pixels_(std::move(pixels)), pxw_(w), pxh_(h) {}

    // A picture the app draws itself, `w` × `h` logical pixels large (a PDF's page).
    // `source` draws it at `scale` of its pixels to a logical one: now, and again when
    // the display's scale changes, so it's sharp at any. False: it couldn't.
    using PixelSource = std::function<bool(float scale, std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h)>;
    ImageWidget(float w, float h, PixelSource source) noexcept
        : source_(std::move(source)) { setFixedSize(w, h); }

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const PixelSource& source() const noexcept { return source_; }
    [[nodiscard]] const std::string& path()       const noexcept { return path_; }
    [[nodiscard]] bool               hasPixels()  const noexcept { return !pixels_.empty(); }
    [[nodiscard]] const std::vector<uint8_t>& pixels() const noexcept { return pixels_; }
    [[nodiscard]] uint32_t pixelWidth()  const noexcept { return pxw_; }
    [[nodiscard]] uint32_t pixelHeight() const noexcept { return pxh_; }
    void setFitMode(ImageFitMode m) noexcept { fitMode_ = m; }
    [[nodiscard]] ImageFitMode fitMode() const noexcept { return fitMode_; }
private:
    std::string          path_;
    std::vector<uint8_t> pixels_;
    uint32_t             pxw_{0};
    uint32_t             pxh_{0};
    PixelSource          source_;
    ImageFitMode         fitMode_{ImageFitMode::Stretch};
};

class WrapRowWidget : public Widget {
public:
    explicit WrapRowWidget(std::vector<std::shared_ptr<Widget>> children) noexcept
        : children_(std::move(children)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::vector<std::shared_ptr<Widget>>& children() const noexcept { return children_; }
    // Each row in the middle (as it comes), or from the left. Before it's on screen.
    void setCentred(bool b) noexcept { centred_ = b; }
    [[nodiscard]] bool centred() const noexcept { return centred_; }
private:
    std::vector<std::shared_ptr<Widget>> children_;
    bool centred_{true};
};

class StackWidget : public Widget {
public:
    explicit StackWidget(std::vector<std::shared_ptr<Widget>> children) noexcept
        : children_(std::move(children)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::vector<std::shared_ptr<Widget>>& children() const noexcept { return children_; }
private:
    std::vector<std::shared_ptr<Widget>> children_;
};

// AdaptiveWidget — responsive layout. Holds several alternatives, each with a
// minimum width; at layout time it shows the one with the largest min-width that
// still fits the available width (the first entry, conventionally min-width 0, is
// the compact fallback below every breakpoint). Lets a surface reflow for a narrow
// tablet/portrait screen vs a wide desktop. Only the chosen child is laid out,
// painted, hit-tested, and sent events.
//
//   auto layout = std::make_shared<AdaptiveWidget>(std::vector<AdaptiveWidget::Breakpoint>{
//       {0.0f,   compactColumn},   // narrow / tablet-portrait
//       {900.0f, wideTwoPane},     // desktop
//   });
class AdaptiveWidget : public Widget {
public:
    struct Breakpoint { float min_width; std::shared_ptr<Widget> child; };
    explicit AdaptiveWidget(std::vector<Breakpoint> breakpoints) noexcept {
        for (auto& b : breakpoints) { min_widths_.push_back(b.min_width); children_.push_back(std::move(b.child)); }
    }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::vector<std::shared_ptr<Widget>>& children() const noexcept { return children_; }
    [[nodiscard]] const std::vector<float>& minWidths() const noexcept { return min_widths_; }
private:
    std::vector<std::shared_ptr<Widget>> children_;
    std::vector<float> min_widths_;
};

class CheckboxWidget : public Widget {
public:
    CheckboxWidget(bool checked, std::function<void(bool)> on_changed = nullptr)
        : checked_(checked), on_changed_(std::move(on_changed)) {}
    bool checked() const { return checked_; }
    void setChecked(bool c) { checked_ = c; }
    const std::function<void(bool)>& onChanged() const { return on_changed_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    bool checked_;
    std::function<void(bool)> on_changed_;
};

class SwitchWidget : public Widget {
public:
    SwitchWidget(bool value, std::function<void(bool)> on_changed = nullptr)
        : value_(value), on_changed_(std::move(on_changed)) {}
    bool value() const { return value_; }
    void setValue(bool v) { value_ = v; }
    void setOnChanged(std::function<void(bool)> cb) noexcept { on_changed_ = std::move(cb); }
    const std::function<void(bool)>& onChanged() const { return on_changed_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    bool value_;
    std::function<void(bool)> on_changed_;
};

class SliderWidget : public Widget {
public:
    SliderWidget(float value, float min_val, float max_val,
                 std::function<void(float)> on_changed = nullptr)
        : min_val_(min_val),
          max_val_(max_val > min_val ? max_val : min_val), // guard inverted range
          on_changed_(std::move(on_changed))
    {
        value_ = std::clamp(value, min_val_, max_val_); // clamp initial value
    }
    float value() const { return value_; }
    float minVal() const { return min_val_; }
    float maxVal() const { return max_val_; }
    void setValue(float v) {
        // Guard: if range is degenerate (min==max), just pin to min.
        if (max_val_ <= min_val_) { value_ = min_val_; return; }
        value_ = std::clamp(v, min_val_, max_val_);
    }
    void setOnChanged(std::function<void(float)> cb) noexcept { on_changed_ = std::move(cb); }
    const std::function<void(float)>& onChanged() const { return on_changed_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    float value_, min_val_, max_val_;
    std::function<void(float)> on_changed_;
};

// A compact numeric stepper: [−] value [+]. Clicking the minus/plus zones
// decrements/increments by step, clamped to [min,max]. Self-managed like
// Slider/Dropdown — the displayed value tracks state; read value() at use and
// setValue() to seed from a server. onChanged fires only when the value
// actually moves (a press at a bound that would overflow fires nothing).
//
// The control has a fixed overall width (default 140) so the ± hit-zones are
// deterministic: minus = [0, buttonWidth), plus = [width - buttonWidth, width).
class StepperWidget : public Widget {
public:
    StepperWidget(float value, float min_val, float max_val, float step = 1.0f,
                  std::function<void(float)> on_changed = nullptr)
        : min_val_(min_val),
          max_val_(max_val > min_val ? max_val : min_val),   // guard inverted range
          step_(step > 0.0f ? step : 1.0f),
          on_changed_(std::move(on_changed)) {
        value_ = std::clamp(value, min_val_, max_val_);
    }

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    [[nodiscard]] float value()  const noexcept { return value_; }
    [[nodiscard]] float minVal() const noexcept { return min_val_; }
    [[nodiscard]] float maxVal() const noexcept { return max_val_; }
    [[nodiscard]] float step()   const noexcept { return step_; }

    void setValue(float v) noexcept {
        value_ = (max_val_ <= min_val_) ? min_val_ : std::clamp(v, min_val_, max_val_);
    }
    void setStep(float s) noexcept { if (s > 0.0f) step_ = s; }

    // Pure state transitions (no callback) — return true if the value moved.
    bool stepUp()   noexcept { float o = value_; setValue(value_ + step_); return value_ != o; }
    bool stepDown() noexcept { float o = value_; setValue(value_ - step_); return value_ != o; }

    [[nodiscard]] bool atMin() const noexcept { return value_ <= min_val_; }
    [[nodiscard]] bool atMax() const noexcept { return value_ >= max_val_; }

    void setOnChanged(std::function<void(float)> cb) noexcept { on_changed_ = std::move(cb); }
    [[nodiscard]] const std::function<void(float)>& onChanged() const noexcept { return on_changed_; }

    // Overall control width + the width of each ± button hit-zone.
    void  setWidth(float w)        noexcept { width_ = w; }
    [[nodiscard]] float width()       const noexcept { return width_; }
    void  setButtonWidth(float w)  noexcept { button_width_ = w; }
    [[nodiscard]] float buttonWidth() const noexcept { return button_width_; }

    // Custom value→string; the default trims to an integer when integral, else %g.
    void setFormatter(std::function<std::string(float)> f) noexcept { formatter_ = std::move(f); }
    [[nodiscard]] std::string formatValue() const;   // defined in widget.cc

private:
    float value_, min_val_, max_val_, step_;
    float width_{140.0f};
    float button_width_{36.0f};
    std::function<void(float)> on_changed_;
    std::function<std::string(float)> formatter_;
};

class ProgressBarWidget : public Widget {
public:
    explicit ProgressBarWidget(float value) : value_(std::clamp(value, 0.0f, 1.0f)) {}
    float value() const { return value_; }
    void setValue(float v) { value_ = std::clamp(v, 0.0f, 1.0f); }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    float value_;
};

// An indeterminate activity spinner (a ring of fading dots) that animates on its
// own from wall-clock time — drop it in while something loads. diameter in px,
// dot count, and seconds per full revolution; colour defaults to the theme
// accent. Unlike ProgressBar (determinate 0..1) this shows unknown-duration work.
class SpinnerWidget : public Widget {
public:
    explicit SpinnerWidget(float diameter = 32.0f, int dot_count = 8,
                           float period_seconds = 0.9f) noexcept
        : diameter_(diameter),
          dot_count_(dot_count < 1 ? 1 : dot_count),
          period_(period_seconds > 0.0f ? period_seconds : 0.9f) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    [[nodiscard]] float diameter() const noexcept { return diameter_; }
    [[nodiscard]] int   dotCount() const noexcept { return dot_count_; }
    [[nodiscard]] float period()   const noexcept { return period_; }

    void setColor(Color c) noexcept { color_ = c; hasColor_ = true; }
    [[nodiscard]] bool  hasColor() const noexcept { return hasColor_; }
    [[nodiscard]] Color color()    const noexcept { return color_; }

private:
    float diameter_;
    int   dot_count_;
    float period_;
    Color color_{0, 0, 0, 1};
    bool  hasColor_{false};
};

class RadioGroupController {
public:
    static std::shared_ptr<RadioGroupController> create() {
        return std::make_shared<RadioGroupController>();
    }
    int selectedIndex() const { return selected_; }
    void select(int idx) {
        if (selected_ == idx) return;
        selected_ = idx;
        for (auto& cb : subscribers_) cb(idx);
    }
    void subscribe(std::function<void(int)> cb) { subscribers_.push_back(std::move(cb)); }
private:
    int selected_{-1};
    std::vector<std::function<void(int)>> subscribers_;
};

class RadioButtonWidget : public Widget {
public:
    RadioButtonWidget(std::shared_ptr<RadioGroupController> group, int index)
        : group_(std::move(group)), index_(index) {}
    const std::shared_ptr<RadioGroupController>& group() const { return group_; }
    int index() const { return index_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    std::shared_ptr<RadioGroupController> group_;
    int index_;
};

class CardWidget : public Widget {
public:
    explicit CardWidget(std::shared_ptr<Widget> child) : child_(std::move(child)) {}
    const std::shared_ptr<Widget>& child() const { return child_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    std::shared_ptr<Widget> child_;
};

// A collapsible disclosure section: a clickable header row (with a ▸/▾ caret)
// that shows or hides its content below. The staple of settings panels and
// sidebars. Collapsed by default; clicking anywhere on the header toggles.
//
// When collapsed the content is removed from the layout entirely — the section
// shrinks to the header's height and surrounding widgets reflow — rather than
// merely being hidden in place. onToggle fires with the new state on each click.
//
// Example:
//   auto ex = make_shared<ExpanderWidget>("Advanced", make_shared<FlexColumn>(...));
//   ex->setOnToggle([](bool open){ /* persist the pref */ });
class ExpanderWidget : public Widget {
public:
    using OnToggleCallback = std::function<void(bool expanded)>;

    ExpanderWidget(std::shared_ptr<Widget> header,
                   std::shared_ptr<Widget> content,
                   bool expanded = false) noexcept
        : header_(std::move(header)), content_(std::move(content)), expanded_(expanded) {}

    // Convenience: a plain title string becomes a 14pt TextWidget header.
    ExpanderWidget(std::string title,
                   std::shared_ptr<Widget> content,
                   bool expanded = false) noexcept
        : header_(std::make_shared<TextWidget>(std::move(title), textSize(TextRole::Subtitle))),
          content_(std::move(content)), expanded_(expanded) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;

    [[nodiscard]] const std::shared_ptr<Widget>& header()  const noexcept { return header_; }
    [[nodiscard]] const std::shared_ptr<Widget>& content() const noexcept { return content_; }

    [[nodiscard]] bool expanded() const noexcept { return expanded_; }
    void setExpanded(bool e) noexcept { expanded_ = e; }
    void toggle() noexcept { expanded_ = !expanded_; }

    void setOnToggle(OnToggleCallback cb) noexcept { onToggle_ = std::move(cb); }
    [[nodiscard]] const OnToggleCallback& onToggle() const noexcept { return onToggle_; }

    // Vertical gap between the header row and the content (when expanded).
    void setContentGap(float g) noexcept { contentGap_ = g; }
    [[nodiscard]] float contentGap() const noexcept { return contentGap_; }

private:
    std::shared_ptr<Widget> header_;
    std::shared_ptr<Widget> content_;
    bool  expanded_{false};
    float contentGap_{6.0f};
    OnToggleCallback onToggle_;
};

class DividerWidget : public Widget {
public:
    explicit DividerWidget(float thickness = 1.0f) : thickness_(thickness) {}
    float thickness() const { return thickness_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    float thickness_;
};

// A splitter handle placed between two flex panes. It renders a thin bar and
// shows a resize cursor on hover — col-resize for a Vertical bar (between
// left/right panes), row-resize for a Horizontal bar (between top/bottom panes).
class SplitterWidget : public Widget {
public:
    enum class Orientation { Vertical, Horizontal };
    // Called during a drag with the split position as a fraction (0..1) of the
    // container along the split axis. The host adjusts its layout (e.g. sets the
    // two panes' flex-grow to ratio : 1-ratio).
    using OnDragCallback = std::function<void(float ratio)>;
    explicit SplitterWidget(Orientation o, float thickness = 6.0f) noexcept
        : orientation_(o), thickness_(thickness) {}
    [[nodiscard]] Orientation orientation() const noexcept { return orientation_; }
    [[nodiscard]] float thickness() const noexcept { return thickness_; }
    void onDrag(OnDragCallback cb) noexcept { on_drag_ = std::move(cb); }
    [[nodiscard]] const OnDragCallback& onDragCallback() const noexcept { return on_drag_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    Orientation orientation_;
    float thickness_;
    OnDragCallback on_drag_;
};

class ListTileWidget : public Widget {
public:
    ListTileWidget() = default;
    ListTileWidget& setTitle(std::shared_ptr<Widget> w) { title_ = w; return *this; }
    ListTileWidget& setSubtitle(std::shared_ptr<Widget> w) { subtitle_ = w; return *this; }
    ListTileWidget& setLeading(std::shared_ptr<Widget> w) { leading_ = w; return *this; }
    ListTileWidget& setTrailing(std::shared_ptr<Widget> w) { trailing_ = w; return *this; }
    ListTileWidget& setOnTap(std::function<void()> cb) { on_tap_ = cb; return *this; }
    const std::shared_ptr<Widget>& title() const { return title_; }
    const std::shared_ptr<Widget>& subtitle() const { return subtitle_; }
    const std::shared_ptr<Widget>& leading() const { return leading_; }
    const std::shared_ptr<Widget>& trailing() const { return trailing_; }
    const std::function<void()>& onTap() const { return on_tap_; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    std::shared_ptr<Widget> title_, subtitle_, leading_, trailing_;
    std::function<void()> on_tap_;
};

// DragSourceWidget ─────────────────────────────────────────────────────────────
// Wraps any child widget and adds drag-and-drop source behaviour.
// When the user presses and moves the pointer more than kDragThreshold logical
// pixels, the data_provider callback is invoked to obtain the payload, and
// XApplication::startDrag() is called with the given MIME type.
// Short taps (< threshold) fall through to the child widget as normal.
class DragSourceWidget : public Widget {
public:
    DragSourceWidget(std::shared_ptr<Widget> child,
                     std::string mime_type,
                     std::function<std::string()> data_provider) noexcept
        : child_(std::move(child)),
          mime_type_(std::move(mime_type)),
          data_provider_(std::move(data_provider)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::shared_ptr<Widget>& child() const noexcept { return child_; }
    [[nodiscard]] const std::string& mimeType() const noexcept { return mime_type_; }
    [[nodiscard]] const std::function<std::string()>& dataProvider() const noexcept {
        return data_provider_;
    }
private:
    std::shared_ptr<Widget> child_;
    std::string mime_type_;
    std::function<std::string()> data_provider_;
};

// GestureDetectorWidget ────────────────────────────────────────────────────────
// Wraps any child and recognises touch gestures:
//   onTap(x, y)           — finger pressed and released within kTapRadius
//   onPan(dx, dy)         — slot-0 finger dragged beyond the tap threshold
//   onPinch(scale, dx, dy)— two-finger pinch/spread (scale: 1.0 = unchanged)
class GestureDetectorWidget : public Widget {
public:
    using TapCallback   = std::function<void(float x, float y)>;
    using PanCallback   = std::function<void(float dx, float dy)>;
    using PinchCallback = std::function<void(float scale, float dx, float dy)>;
    using WheelCallback = std::function<void(float amount, float x, float y)>;

    // A tap's and a wheel's x, y are from the widget's top left corner; a pinch's scale
    // and a pan's dx, dy since the last one. A wheel's amount is positive downwards. The
    // mouse's left button taps and pans as a finger does.
    GestureDetectorWidget(std::shared_ptr<Widget> child,
                          TapCallback   on_tap   = nullptr,
                          PanCallback   on_pan   = nullptr,
                          PinchCallback on_pinch = nullptr,
                          WheelCallback on_wheel = nullptr) noexcept
        : child_(std::move(child)),
          on_tap_(std::move(on_tap)),
          on_pan_(std::move(on_pan)),
          on_pinch_(std::move(on_pinch)),
          on_wheel_(std::move(on_wheel)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::shared_ptr<Widget>& child()   const noexcept { return child_; }
    [[nodiscard]] const TapCallback&   onTap()   const noexcept { return on_tap_; }
    [[nodiscard]] const PanCallback&   onPan()   const noexcept { return on_pan_; }
    [[nodiscard]] const PinchCallback& onPinch() const noexcept { return on_pinch_; }
    [[nodiscard]] const WheelCallback& onWheel() const noexcept { return on_wheel_; }
private:
    std::shared_ptr<Widget> child_;
    TapCallback   on_tap_;
    PanCallback   on_pan_;
    PinchCallback on_pinch_;
    WheelCallback on_wheel_;
};

// DrawingSurfaceWidget ─────────────────────────────────────────────────────────
// Transparent overlay that receives stylus and finger-drawing input.
//   onStroke(x, y, pressure, tilt_x, tilt_y)
//       pressure: 0.0–1.0 (finger touches report 0.5)
//       tilt_x/y: degrees from vertical (stylus only; 0 for finger)
//   onLift() — stylus tip left surface / finger lifted
class DrawingSurfaceWidget : public Widget {
public:
    using StrokeCallback = std::function<void(float x, float y,
                                              float pressure,
                                              float tilt_x, float tilt_y)>;
    using LiftCallback   = std::function<void()>;

    DrawingSurfaceWidget(StrokeCallback on_stroke,
                         LiftCallback   on_lift = nullptr) noexcept
        : on_stroke_(std::move(on_stroke)), on_lift_(std::move(on_lift)) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const StrokeCallback& onStroke() const noexcept { return on_stroke_; }
    [[nodiscard]] const LiftCallback&   onLift()   const noexcept { return on_lift_; }
private:
    StrokeCallback on_stroke_;
    LiftCallback   on_lift_;
};

class BadgeWidget : public Widget {
public:
    BadgeWidget(std::shared_ptr<Widget> child, int count)
        : child_(std::move(child)), count_(count) {}
    const std::shared_ptr<Widget>& child() const { return child_; }
    int count() const { return count_; }
    void setCount(int c) { count_ = c; }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
private:
    std::shared_ptr<Widget> child_;
    int count_;
};

// FlexibleWidget ───────────────────────────────────────────────────────────────
// Wraps any child widget and marks it as a flex child with a given grow factor.
// Inside a FlexColumn or FlexRow, Flexible children share the remaining space
// proportional to their grow values (CSS flex-grow semantics).
//
// Example — fill the remaining vertical space:
//   FlexColumn({
//       make_shared<TextWidget>("Header", 16),
//       make_shared<Flexible>(make_shared<ScrollViewWidget>(...)),  // grow=1
//   })
class FlexibleWidget : public Widget {
public:
    explicit FlexibleWidget(std::shared_ptr<Widget> child,
                            float grow   = 1.0f,
                            float shrink = 1.0f,
                            float basis  = -1.0f) noexcept
        : child_(std::move(child)), grow_(grow), shrink_(shrink), basis_(basis) {}

    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] const std::shared_ptr<Widget>& child() const noexcept { return child_; }
    [[nodiscard]] float grow()   const noexcept { return grow_; }
    [[nodiscard]] float shrink() const noexcept { return shrink_; }
    [[nodiscard]] float basis()  const noexcept { return basis_; }

private:
    std::shared_ptr<Widget> child_;
    float grow_{1.0f};
    float shrink_{1.0f};
    float basis_{-1.0f};
};

// Convenience alias (matches Flutter / common naming)
using Flexible = FlexibleWidget;
using Expanded  = FlexibleWidget; // grow=1, fills all available space

// Root layer that renders its content full-viewport and draws the process's
// active overlays (see OverlayManager) above it, positioned relative to their
// anchors. XApplication::Run wraps every app's root in one, so any widget can
// pop a dropdown / menu / dialog via OverlayManager without the app plumbing a
// layer itself. Transparent when no overlays are active: input passes straight
// through to the content.
class OverlayHostWidget : public Widget {
public:
    explicit OverlayHostWidget(std::shared_ptr<Widget> content) noexcept
        : content_(std::move(content)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] std::shared_ptr<Widget> content() const noexcept { return content_; }
private:
    std::shared_ptr<Widget> content_;
};

} // namespace fbx::xkit
