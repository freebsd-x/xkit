// Widgets that open something over the window: overlay host, dropdown, date picker, tooltip.
// (Part of the widgets: see widget_internal.h for what the parts share.)
#include "widget_internal.h"

namespace fbx::xkit {

class OverlayHostElement : public Element {
public:
    explicit OverlayHostElement(std::shared_ptr<Widget> widget) {
        widget_ = std::move(widget);
        renderNode_ = std::make_shared<RenderOverlayHost>();
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto host = std::static_pointer_cast<OverlayHostWidget>(widget_);
        if (host->content()) {
            content_element_ = host->content()->createElement();
            if (content_element_) {
                content_element_->mount(shared_from_this());
                renderNode_->addChild(content_element_->getRenderNode());
            }
        }
    }

    void update(std::shared_ptr<Widget> newWidget) noexcept override { widget_ = std::move(newWidget); }

    void unmount() noexcept override {
        if (content_element_) content_element_->unmount();
        for (auto& e : overlay_elements_) e->unmount();
        overlay_elements_.clear();
        renderNode_->clearChildren();
        parent_.reset();
    }

    void onThemeChanged(const Theme& theme) noexcept override {
        if (content_element_) content_element_->onThemeChanged(theme);
        for (auto& e : overlay_elements_) e->onThemeChanged(theme);
    }

    void syncState() noexcept override {
        auto rn = std::static_pointer_cast<RenderOverlayHost>(renderNode_);
        auto& mgr = OverlayManager::instance();
        takeBounds();
        rn->resolved_.clear();                // (theirs were the overlays before this)

        // Auto-dismiss expired overlays (toasts) before reconciling.
        auto now = std::chrono::steady_clock::now();
        std::vector<uint64_t> expired;
        for (const auto& s : mgr.overlays())
            if (s.expires != std::chrono::steady_clock::time_point{} && now >= s.expires)
                expired.push_back(s.id);
        for (uint64_t id : expired) mgr.dismiss(id);

        auto& specs = mgr.overlays();

        // Reconcile overlay elements by content-widget identity (reuse survivors).
        std::unordered_map<Widget*, std::shared_ptr<Element>> existing;
        for (auto& e : overlay_elements_)
            if (e->sourceWidget()) existing.emplace(e->sourceWidget().get(), e);

        rn->clearChildren();
        rn->placement_.clear();
        if (content_element_) rn->addChild(content_element_->getRenderNode());  // child 0

        // A question has the keyboard while it's up, and where that was gets it back: the
        // window behind went on being typed in, and its button pressed again. (One question
        // after another: back to where it was before the first.)
        std::vector<Question> gone;
        std::erase_if(questions_, [&](const Question& q) {
            if (std::any_of(specs.begin(), specs.end(), [&](const OverlaySpec& s) { return s.id == q.id; })) return false;
            gone.push_back(q);
            return true;
        });
        bool asked = false;
        for (const auto& s : specs) {
            if (!s.interactive || !(s.modal || s.stays) || !s.content ||
                std::any_of(questions_.begin(), questions_.end(), [&](const Question& q) { return q.id == s.id; })) continue;
            questions_.push_back({s.id, !asked && !gone.empty() ? gone.front().back : keyboardPlace()});
            if (!asked) leaveKeyboard();
            asked = true;
        }

        auto self = shared_from_this();
        std::vector<std::shared_ptr<Element>> rebuilt;
        for (auto& s : specs) {
            if (!s.content) continue;
            std::shared_ptr<Element> ce;
            if (auto it = existing.find(s.content.get()); it != existing.end()) {
                ce = it->second; existing.erase(it); ce->syncState();
            } else {
                ce = s.content->createElement();
                if (!ce) continue;
                ce->mount(self);
            }
            rebuilt.push_back(ce);
            rn->addChild(ce->getRenderNode());
            rn->placement_.push_back({s.anchor, s.preferred, s.centered, s.bottom, s.modal});
        }
        for (auto& [ptr, e] : existing) {
            // What has the keyboard in it goes with it: the keys went on to a field
            // that was gone, and to no shortcut.
            if (const auto focused = XApplication::getFocusedElement(); focused && focused->getRenderNode())
                for (auto n = focused->getRenderNode(); n; n = n->parent())
                    if (n == e->getRenderNode()) { XApplication::requestFocus(nullptr); break; }
            e->unmount();
        }
        overlay_elements_ = std::move(rebuilt);
        // (Unless something was given it meanwhile, or that isn't there any more.)
        if (!gone.empty() && !asked && !XApplication::getFocusedElement())
            if (const auto el = gone.front().back.at.lock(); el && isShownIn(*renderNode_, el->getRenderNode())) backToKeyboard(gone.front().back);

        if (content_element_) content_element_->syncState();
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        auto& mgr = OverlayManager::instance();
        auto& specs = mgr.overlays();
        const bool is_mouse = event.type_ == shared::InputEventType::MouseButton ||
                              event.type_ == shared::InputEventType::MouseMove   ||
                              event.type_ == shared::InputEventType::MouseWheel;
        const bool is_key = event.type_ == shared::InputEventType::KeyPress || event.type_ == shared::InputEventType::ImePreedit ||
                            event.type_ == shared::InputEventType::ImeCommit;
        if (const int q = is_key ? OverlayManager::question(specs) : -1; q >= 0) {      // its field's, or nobody's
            for (const auto& e : overlay_elements_)
                if (e->sourceWidget() == specs[static_cast<size_t>(q)].content) return std::shared_ptr<Element>(e)->handleEvent(event);
            return false;
        }
        if (specs.empty() || !is_mouse)
            return content_element_ ? content_element_->handleEvent(event) : false;
        takeBounds();

        overlay::Point pt{static_cast<float>(event.value_a_), static_cast<float>(event.value_b_)};
        int idx = OverlayManager::topmostAt(specs, pt);   // interactive only
        if (idx >= 0)
            for (const auto& e : overlay_elements_)
                if (e->sourceWidget() == specs[static_cast<size_t>(idx)].content) return std::shared_ptr<Element>(e)->handleEvent(event);

        // Pointer is outside every interactive overlay. Tooltips are transparent,
        // so act on the topmost interactive overlay (if any) — never a tooltip.
        int top = OverlayManager::topmostInteractive(specs);
        if (top < 0) return content_element_ ? content_element_->handleEvent(event) : false;
        if (specs[static_cast<size_t>(top)].modal) return true;   // modal swallows background input
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            if (!specs[static_cast<size_t>(top)].stays)
                mgr.dismiss(specs[static_cast<size_t>(top)].id);   // outside click closes the popup
            return true;
        }
        return content_element_ ? content_element_->handleEvent(event) : false;
    }

private:
    // Where each overlay was last laid out, for a press to find the one it's on. By what's
    // in it, not by its number: one before it may have gone since (a message whose time was
    // up; the menu after it had its place, and a press on the menu closed it as one beside).
    void takeBounds() noexcept {
        const auto& at = std::static_pointer_cast<RenderOverlayHost>(renderNode_)->resolved_;
        for (size_t i = 0; i < overlay_elements_.size() && i < at.size(); ++i)
            for (auto& s : OverlayManager::instance().overlays())
                if (s.content == overlay_elements_[i]->sourceWidget()) { s.bounds = at[i]; break; }
    }

    struct Question { uint64_t id; KeyboardPlace back; };
    std::vector<Question> questions_;                    // those up, and where the keyboard was before each
    std::shared_ptr<Element> content_element_;
    std::vector<std::shared_ptr<Element>> overlay_elements_;
};

std::shared_ptr<Element> OverlayHostWidget::createElement() noexcept {
    return std::make_shared<OverlayHostElement>(shared_from_this());
}

// DropdownElement — a rounded-surface trigger showing the current selection; a
// press opens an options popup via OverlayManager, anchored to the trigger's
// on-screen rect. Selecting an option fires onChange and dismisses the popup;
// an outside click dismisses it (handled by the OverlayHost). Toggling closed by
// re-clicking the trigger also falls out of the overlay's outside-click dismiss.
class DropdownElement : public Element {
public:
    explicit DropdownElement(std::shared_ptr<DropdownWidget> w) : given_(w->selected()) {
        widget_ = std::move(w);
        auto box = std::make_shared<RenderBox>(140.0f, 32.0f);
        box->setButtonLayout(true);           // shrink-wrap + rounded surface
        renderNode_ = box;
        renderNode_->setCursor(CursorShape::Pointer);
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        buildTrigger();
    }
    void update(std::shared_ptr<Widget> nw) noexcept override {
        widget_ = std::move(nw);
        buildTrigger();
    }
    // The new widget's choice counts if the app is told of a pick (onChange); if not, what was
    // picked stays, unless it was given another choice than the one before it, or other options. Its list, if it's open, stays open and is the new widget's; with
    // other options it isn't theirs any more, and closes.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto was = std::static_pointer_cast<DropdownWidget>(widget_), w = std::static_pointer_cast<DropdownWidget>(next);
        const int given = w->selected();
        const bool same = was->options() == w->options();
        if (same && !w->onChange() && given == given_) w->setSelected(was->selected());
        if (!same && popup_) OverlayManager::instance().dismiss(std::exchange(popup_, 0));
        given_ = given;
        widget_ = next;
        if (w->selectedLabel() != shown_label_) buildTrigger();
        return true;
    }
    void unmount() noexcept override {
        if (trigger_element_) trigger_element_->unmount();
        renderNode_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme& t) noexcept override {
        style(t);
        if (trigger_element_) trigger_element_->onThemeChanged(t);
    }
    void syncState() noexcept override {
        // Rebuild the trigger label when the selection changed (e.g. the user
        // picked from the popup); otherwise just re-sync the existing child.
        auto w = std::static_pointer_cast<DropdownWidget>(widget_);
        if (w->selectedLabel() != shown_label_) {
            buildTrigger();
        } else {
            style(ThemeManager::getInstance().getCurrentTheme());
            if (trigger_element_) trigger_element_->syncState();
        }
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            openPopup();
            return true;
        }
        return trigger_element_ ? trigger_element_->handleEvent(event) : false;
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        auto w = std::static_pointer_cast<DropdownWidget>(widget_);
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "Dropdown", .label = w->accessibilityLabel().empty() ? w->selectedLabel() : w->accessibilityLabel(), .value = w->selectedLabel(),
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_,
        };
    }

private:
    void style(const Theme& th) noexcept {
        renderNode_->setBackgroundColor(th.surface);
        renderNode_->setBorderRadius(radius::control);
        renderNode_->setPadding(8.0f);
    }
    void buildTrigger() noexcept {
        renderNode_->clearChildren();
        auto w = std::static_pointer_cast<DropdownWidget>(widget_);
        const Theme& th = ThemeManager::getInstance().getCurrentTheme();
        style(th);
        shown_label_ = w->selectedLabel();
        auto text = std::make_shared<TextWidget>(shown_label_ + "   " ICON_SMALL_DOWN, textSize(TextRole::Body));  // ▾
        trigger_element_ = text->createElement();
        trigger_element_->mount(shared_from_this());
        renderNode_->addChild(trigger_element_->getRenderNode());
    }
    void openPopup() noexcept {
        auto w = std::static_pointer_cast<DropdownWidget>(widget_);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        const Theme& th = ThemeManager::getInstance().getCurrentTheme();

        auto id_holder = std::make_shared<uint64_t>(0);
        std::vector<std::shared_ptr<Widget>> rows;
        rows.reserve(w->options().size());
        for (int i = 0; i < static_cast<int>(w->options().size()); ++i) {
            auto opt = std::make_shared<ButtonWidget>(
                w->options()[static_cast<size_t>(i)],
                [w, weak = weak_from_this(), i, id_holder]() {
                    // (The widget there is now: it may have been built again since, take().)
                    const auto self = std::static_pointer_cast<DropdownElement>(weak.lock());
                    const auto now = self ? std::static_pointer_cast<DropdownWidget>(self->widget_) : w;
                    const auto on_change = now->onChange();
                    now->setSelected(i);            // self-manage → trigger reflects it live
                    if (on_change) on_change(i);
                    OverlayManager::instance().dismiss(*id_holder);
                });
            opt->setFontSize(textSize(TextRole::Body));
            // A row of the list, flat on its card; it lights up under the pointer, and the
            // one chosen now is marked.
            if (i == w->selected()) opt->setBackgroundColor(ThemeRole::AccentSubtle);
            else opt->setBackgroundColor(kTransparent);
            opt->setBorderRadius(radius::control);
            opt->setPadding(8.0f);   // (a see-through button gets no side room of its own)
            rows.push_back(std::move(opt));
        }
        const auto chosen = w->selected() >= 0 && w->selected() < static_cast<int>(rows.size()) ? rows[static_cast<size_t>(w->selected())] : nullptr;
        auto col = std::make_shared<FlexColumn>(std::move(rows));
        col->setGap(2.0f);
        col->setPadding(6.0f);
        col->setBackgroundColor(ThemeRole::SurfaceRaised);
        col->setRaised(true);
        col->setBorderRadius(radius::card);
        col->setCrossAxisAlignment(CrossAxisAlignment::Widest);

        OverlaySpec spec;
        spec.content   = col;
        spec.anchor    = overlay::Rect{abs.x_, abs.y_, sz.width_, sz.height_};
        spec.preferred = overlay::Side::Below;
        spec.menu      = true;
        spec.chosen    = chosen;
        popup_ = *id_holder = OverlayManager::instance().show(std::move(spec));
    }

    std::shared_ptr<Element> trigger_element_;
    std::string shown_label_;   // label currently drawn on the trigger
    int given_;                 // the choice its widget came with (take)
    uint64_t popup_ = 0;        // its list, the last one opened
};

std::shared_ptr<Element> DropdownWidget::createElement() noexcept {
    return std::make_shared<DropdownElement>(std::static_pointer_cast<DropdownWidget>(shared_from_this()));
}

// ─── DatePickerElement ──────────────────────────────────────────────────────────
// Mirrors DropdownElement: a self-managing trigger (shows the formatted date)
// that opens a month-grid calendar overlay on press. The overlay card is built
// from public widgets (ButtonWidget day cells, FlexRow weeks) + OverlayManager,
// exactly like Menu/Dropdown popups. ‹/› re-open the calendar on the adjacent
// month; a day cell sets the value, fires onChange, and dismisses. The calendar
// grid comes from xkit/calendar.h (Sunday-first).
std::string DatePickerWidget::formatValue() const {
    if (formatter_) return formatter_(value_);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", value_.year, value_.month, value_.day);
    return buf;
}

class DatePickerElement : public Element {
    static constexpr float kCellW = 34.0f, kCellH = 30.0f, kGap = 2.0f;
public:
    explicit DatePickerElement(std::shared_ptr<DatePickerWidget> w) : given_(w->value()) {
        widget_ = std::move(w);
        auto box = std::make_shared<RenderBox>(140.0f, 32.0f);
        box->setButtonLayout(true);
        renderNode_ = box;
        renderNode_->setCursor(CursorShape::Pointer);
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        buildTrigger();
    }
    void update(std::shared_ptr<Widget> nw) noexcept override {
        widget_ = std::move(nw);
        buildTrigger();
    }
    // As a menu's choice; its calendar stays open, and is the new widget's.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto a = std::static_pointer_cast<DatePickerWidget>(widget_), b = std::static_pointer_cast<DatePickerWidget>(next);
        const Date given = b->value();
        if (!b->onChange() && same(given, given_)) b->setValue(a->value());
        given_ = given;
        widget_ = next;
        if (b->formatValue() != shown_label_) buildTrigger();
        return true;
    }
    void unmount() noexcept override {
        if (trigger_element_) trigger_element_->unmount();
        renderNode_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme& t) noexcept override {
        style(t);
        if (trigger_element_) trigger_element_->onThemeChanged(t);
    }
    void syncState() noexcept override {
        auto w = std::static_pointer_cast<DatePickerWidget>(widget_);
        if (w->formatValue() != shown_label_) {
            buildTrigger();
        } else {
            style(ThemeManager::getInstance().getCurrentTheme());
            if (trigger_element_) trigger_element_->syncState();
        }
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            auto w = std::static_pointer_cast<DatePickerWidget>(widget_);
            openCalendar(w->value().year, w->value().month);
            return true;
        }
        return trigger_element_ ? trigger_element_->handleEvent(event) : false;
    }

    [[nodiscard]] SemanticNode getSemanticTree() const noexcept override {
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        auto w = std::static_pointer_cast<DatePickerWidget>(widget_);
        return SemanticNode{
            .id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFF),
            .role = "DatePicker", .label = w->formatValue(), .value = w->formatValue(),
            .x = abs.x_, .y = abs.y_, .width = sz.width_, .height = sz.height_,
        };
    }

private:
    static bool same(const Date& a, const Date& b) noexcept { return a.year == b.year && a.month == b.month && a.day == b.day; }
    void style(const Theme& th) noexcept {
        renderNode_->setBackgroundColor(th.surface);
        renderNode_->setBorderRadius(radius::control);
        renderNode_->setPadding(8.0f);
    }
    void buildTrigger() noexcept {
        renderNode_->clearChildren();
        auto w = std::static_pointer_cast<DatePickerWidget>(widget_);
        const Theme& th = ThemeManager::getInstance().getCurrentTheme();
        style(th);
        shown_label_ = w->formatValue();
        auto text = std::make_shared<TextWidget>(shown_label_ + "   " ICON_SMALL_DOWN, textSize(TextRole::Body));  // ▾
        trigger_element_ = text->createElement();
        trigger_element_->mount(shared_from_this());
        renderNode_->addChild(trigger_element_->getRenderNode());
    }

    // One fixed-size grid cell: a day button, or an empty spacer for padding.
    std::shared_ptr<Widget> dayCell(int vy, int vm, int d, const Theme& th) noexcept {
        if (d <= 0) return std::make_shared<Spacer>(kCellW, kCellH);
        auto w = std::static_pointer_cast<DatePickerWidget>(widget_);
        auto pid = popup_id_;
        auto btn = std::make_shared<ButtonWidget>(std::to_string(d),
            [w, weak = weak_from_this(), vy, vm, d, pid]() {
                const auto self = std::static_pointer_cast<DatePickerElement>(weak.lock());   // (the widget there is now)
                const auto now = self ? std::static_pointer_cast<DatePickerWidget>(self->widget_) : w;
                const auto on_change = now->onChange();
                now->setValue(Date{vy, vm, d});
                if (on_change) on_change(now->value());
                if (pid) OverlayManager::instance().dismiss(*pid);
            });
        btn->setFixedSize(kCellW, kCellH);
        btn->setFontSize(textSize(TextRole::Body));
        // Highlight the currently-selected day.
        Date cur = w->value();
        if (cur.year == vy && cur.month == vm && cur.day == d) {
            Color a = th.accent; a.a = 0.30f;
            btn->setBackgroundColor(a);
            btn->setBorderRadius(radius::control);
        }
        return btn;
    }

    void openCalendar(int vy, int vm) noexcept {
        if (!popup_id_) popup_id_ = std::make_shared<uint64_t>(0);
        if (*popup_id_) OverlayManager::instance().dismiss(*popup_id_);   // nav re-open

        const Theme& th = ThemeManager::getInstance().getCurrentTheme();
        auto self = std::static_pointer_cast<DatePickerElement>(shared_from_this());

        // Header: ‹  Month YYYY  ›
        auto prev = std::make_shared<ButtonWidget>(std::string("\xE2\x80\xB9"),  // ‹
            [self, vy, vm]() { Date p = calendar::addMonths(Date{vy, vm, 1}, -1);
                               self->openCalendar(p.year, p.month); });
        auto next = std::make_shared<ButtonWidget>(std::string("\xE2\x80\xBA"),  // ›
            [self, vy, vm]() { Date n = calendar::addMonths(Date{vy, vm, 1}, +1);
                               self->openCalendar(n.year, n.month); });
        auto title = std::make_shared<TextWidget>(
            std::string(calendar::monthName(vm)) + " " + std::to_string(vy), 13.0f);
        auto header = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{prev, title, next});
        header->setMainAxisAlignment(MainAxisAlignment::SpaceBetween);
        header->setCrossAxisAlignment(CrossAxisAlignment::Center);
        header->setFixedSize(kCellW * 7 + kGap * 6, kCellH);

        // Weekday header row (Sunday-first, matching calendar::dayOfWeek).
        static const char* kWd[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
        std::vector<std::shared_ptr<Widget>> wd;
        for (int i = 0; i < 7; ++i) {
            auto t = std::make_shared<TextWidget>(kWd[i], textSize(TextRole::Caption));
            t->setColor(ThemeRole::TextSecondary);
            t->setFixedSize(kCellW, 16.0f);
            t->setAlignment(Alignment::Center);
            wd.push_back(std::move(t));
        }
        auto weekdayRow = std::make_shared<FlexRow>(std::move(wd));
        weekdayRow->setGap(kGap);

        // Day grid: leading blanks + days, padded to full weeks of 7.
        const int lead = calendar::firstWeekday(vy, vm);
        const int dim  = calendar::daysInMonth(vy, vm);
        std::vector<std::shared_ptr<Widget>> cols;
        cols.push_back(header);
        cols.push_back(weekdayRow);
        int cell = 0;
        std::vector<std::shared_ptr<Widget>> week;
        auto flushWeek = [&]() {
            auto row = std::make_shared<FlexRow>(std::move(week));
            row->setGap(kGap);
            cols.push_back(std::move(row));
            week.clear();
        };
        for (; cell < lead; ++cell)        week.push_back(dayCell(vy, vm, 0, th));
        for (int d = 1; d <= dim; ++d) {
            week.push_back(dayCell(vy, vm, d, th));
            if (++cell % 7 == 0) flushWeek();
        }
        if (!week.empty()) { while (cell++ % 7 != 0) week.push_back(dayCell(vy, vm, 0, th)); flushWeek(); }

        auto card = std::make_shared<FlexColumn>(std::move(cols));
        card->setGap(kGap);
        card->setPadding(8.0f);
        card->setBackgroundColor(ThemeRole::SurfaceRaised);
        card->setRaised(true);
        card->setBorderRadius(radius::card);

        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        OverlaySpec spec;
        spec.content   = card;
        spec.anchor    = overlay::Rect{abs.x_, abs.y_, sz.width_, sz.height_};
        spec.preferred = overlay::Side::Below;
        *popup_id_ = OverlayManager::instance().show(std::move(spec));
    }

    std::shared_ptr<Element>  trigger_element_;
    std::string               shown_label_;
    std::shared_ptr<uint64_t> popup_id_;
    Date                      given_;   // the day its widget came with (take)
};

std::shared_ptr<Element> DatePickerWidget::createElement() noexcept {
    return std::make_shared<DatePickerElement>(std::static_pointer_cast<DatePickerWidget>(shared_from_this()));
}

// TooltipElement — wraps one child (shrink-wrapping via a RenderFlexColumn) and
// shows a text bubble once the pointer has hovered the child past the delay.
// Hover is polled from the global cursor each frame (works even when the pointer
// stops moving); the tooltip is a pointer-transparent overlay. A click hides it
// and suppresses re-show until the pointer leaves and returns.
class TooltipElement : public Element {
public:
    explicit TooltipElement(std::shared_ptr<TooltipWidget> w) {
        widget_ = std::move(w);
        renderNode_ = std::make_shared<RenderFlexColumn>();
    }

    void mount(std::shared_ptr<Element> parent) noexcept override {
        parent_ = parent;
        renderNode_->setOwnerElement(shared_from_this());
        auto w = std::static_pointer_cast<TooltipWidget>(widget_);
        if (w->child()) {
            child_element_ = w->child()->createElement();
            child_element_->mount(shared_from_this());
            renderNode_->addChild(child_element_->getRenderNode());
        }
    }
    void update(std::shared_ptr<Widget> nw) noexcept override { widget_ = std::move(nw); }
    // What it's about goes on; its words, if they show, stay unless they're others now.
    bool take(const std::shared_ptr<Widget>& next) noexcept override {
        const auto was = std::static_pointer_cast<TooltipWidget>(widget_), w = std::static_pointer_cast<TooltipWidget>(next);
        widget_ = next;
        if (was->text() != w->text()) hide();
        child_element_ = reconcile(std::move(child_element_), w->child(), shared_from_this());
        renderNode_->clearChildren();
        if (child_element_) renderNode_->addChild(child_element_->getRenderNode());
        return true;
    }
    void unmount() noexcept override {
        hide();
        if (child_element_) child_element_->unmount();
        renderNode_->clearChildren();
        parent_.reset();
    }
    void onThemeChanged(const Theme& t) noexcept override {
        if (child_element_) child_element_->onThemeChanged(t);
    }

    void syncState() noexcept override {
        auto w = std::static_pointer_cast<TooltipWidget>(widget_);
        float cx = 0.0f, cy = 0.0f;
        XApplication::cursorPosition(cx, cy);
        auto abs = renderNode_->getAbsoluteOffset();
        auto sz  = renderNode_->getSize();
        bool hovering = sz.width_ > 0 && sz.height_ > 0 &&
                        cx >= abs.x_ && cx < abs.x_ + sz.width_ &&
                        cy >= abs.y_ && cy < abs.y_ + sz.height_;

        if (hovering && !was_hovering_)
            enter_ = std::chrono::steady_clock::now();
        if (!hovering) { suppressed_ = false; hide(); }
        was_hovering_ = hovering;

        long elapsed = hovering
            ? std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - enter_).count()
            : 0;
        if (TooltipWidget::shouldShow(hovering, shown_, suppressed_, elapsed, w->delayMs()))
            show(abs, sz);

        if (child_element_) child_element_->syncState();
    }

    [[nodiscard]] bool handleEvent(const shared::InputMessage& event) noexcept override {
        if (event.type_ == shared::InputEventType::MouseButton && event.char_value_ != 0) {
            hide();
            suppressed_ = true;   // don't re-pop until the pointer leaves and returns
        }
        return child_element_ ? child_element_->handleEvent(event) : false;
    }

private:
    void show(fbx::xkit::Offset abs, Size sz) noexcept {
        const Theme& th = ThemeManager::getInstance().getCurrentTheme();
        auto w = std::static_pointer_cast<TooltipWidget>(widget_);
        std::string says;
        try { says = w->textNow(); } catch (...) {}
        if (says.empty()) return;
        auto label = std::make_shared<TextWidget>(std::move(says), textSize(TextRole::Body));
        auto bubble = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{label});
        bubble->setPadding(6.0f);
        bubble->setBackgroundColor(ThemeRole::SurfaceRaised);
        bubble->setRaised(true);
        bubble->setBorderRadius(radius::control);

        OverlaySpec spec;
        spec.content     = std::move(bubble);
        spec.anchor      = overlay::Rect{abs.x_, abs.y_, sz.width_, sz.height_};
        spec.preferred   = overlay::Side::Below;
        spec.interactive = false;   // pointer-transparent
        id_ = OverlayManager::instance().show(std::move(spec));
        shown_ = true;
    }
    void hide() noexcept {
        if (shown_) { OverlayManager::instance().dismiss(id_); shown_ = false; id_ = 0; }
    }

    std::shared_ptr<Element> child_element_;
    std::chrono::steady_clock::time_point enter_{};
    uint64_t id_ = 0;
    bool shown_ = false, was_hovering_ = false, suppressed_ = false;
};

std::shared_ptr<Element> TooltipWidget::createElement() noexcept {
    return std::make_shared<TooltipElement>(std::static_pointer_cast<TooltipWidget>(shared_from_this()));
}

// SegmentedControlElement — a RenderFlexRow of uniform fixed-width segment
// buttons; the selected one is accent-filled. Self-managed: a tap sets the
// widget's selection + fires onChange, and syncState rebuilds so the highlight
// tracks the choice (same pattern as DropdownElement).

} // namespace fbx::xkit
