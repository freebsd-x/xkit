#include <cstdio>
#include "xrender/font_manager.h"
#include "widget_internal.h"
#include "xkit/dialog.h"
#include "xkit/app_settings.h"
#include "xkit/application.h"
#include "xkit/canvas.h"
#include "xkit/focus_place.h"
#include "xkit/overlay.h"
#include "xkit/fetch.h"
#include <sys/socket.h>
#include <cmath>
#include "xkit/element.h"
#include "xkit/animation.h"
#include "xkit/render_node.h"
#include "xkit/theme.h"
#include "xkit/translator.h"
#include "xkit/a11y_phrasing.h"
#include "xkit/engine.h"
#include "xkit/lent_buffers.h"
#include "xkit/title_bar.h"
#include "xkit/widget.h"
#include "shared/ime_text.h"
#include "xkit/touch_router.h"
#include "xserver/crash_handler.h"
#include "xserver/ipc_socket.h"
#include "shared/icons.h"
#include "shared/personal_data.h"
#include "shared/protocol.h"
#include "shared/logger.h"
#include <iostream>
#include <thread>
#include <atomic>
#include <csignal>
#include <set>
#include <chrono>
#include <optional>
#include <algorithm>
#include <cctype>
#include <map>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <utility>
#include <mutex>
#include <filesystem>
#include <dlfcn.h>
#include <string>
#include <vector>
#if defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
#    define FBX_SANITIZED 1
#  endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#  define FBX_SANITIZED 1
#endif
#ifdef FBX_SANITIZED
#include <sanitizer/common_interface_defs.h>
#endif
#ifdef __FreeBSD__
#include <sys/capsicum.h>
#endif

namespace fbx::xkit {

static std::shared_ptr<Element> g_focused_element = nullptr;
static std::weak_ptr<RenderNode>  g_pressed_node;     // what was pressed last, in case Tab comes next
static std::weak_ptr<RenderNode>  g_root_node;        // the window's render tree (for focus moves)
// Where the keyboard is, kept for when a list is made anew and the control that had it goes:
// what's of the same name takes it, or else Tab goes on from what's in its place.
struct Place {
    std::weak_ptr<Element> el;
    bool pressed = false;                            // by mouse or finger: only where Tab goes on from
    std::vector<focus_place::Stop> stops;            // all there were, and which of them it is
    size_t at = 0;
    std::optional<std::chrono::steady_clock::time_point> gone;
    std::weak_ptr<RenderNode> list;                  // of rows (Widget::setArrowKeys), if it's in one
};
static Place g_place;
static bool g_returning = false;                     // (what had the keyboard has it again: not said twice)
// Enter or Space is held and the control it pressed is another now: what it repeats isn't for that one.
static bool g_pressing = false, g_moved_in_press = false;
static std::string g_pressed_name;                   // what that control was called then

static std::function<void()>      g_frame_cb;         // XApplication::setOnFrame
// XApplication::post's queue. Made once and never destroyed: a thread of the app's own (a
// once-a-second tick, detached) can post while the program ends, after exit() has run the
// destructors of what's static; a destroyed mutex then threw in this noexcept function, and
// that was an abort (the second screen's taskbar, twice in each full test run, 2026-12-29).
// Posted then, it's never run, and that's all.
static std::mutex& g_post_mu = *new std::mutex;
static std::vector<std::function<void()>>& g_posted = *new std::vector<std::function<void()>>;
static std::shared_ptr<XBusClient> g_xbus = nullptr;
static uint32_t g_surface_id = 0;

static void sanitizerPrepareForSandbox() {
#ifdef FBX_SANITIZED
    __sanitizer_sandbox_arguments args{};
    args.coverage_sandboxed = 0;
    args.coverage_fd = -1;
    __sanitizer_sandbox_on_notify(&args);
#endif
}

// ── DnD state ─────────────────────────────────────────────────────────────────
static std::string g_drop_mime;   // (none: any)
static std::function<void(float, float, const std::string&)> g_drop_cb;
static bool g_dnd_source_active = false;  // true while we are the drag source
static std::function<void(const XApplication::GamepadEvent&)> g_gamepad_cb;
static std::function<bool(const shared::InputMessage&)> g_shortcut_cb;
static std::function<bool(int, bool, uint32_t)> g_key_cb;
static std::function<bool()> g_escape_cb;
static bool g_fullscreen = false;
static std::function<void(bool)> g_fullscreen_cb;
static bool g_pointer_held = false;
static std::function<void(bool)> g_pointer_held_cb;
static std::function<void(float, float)> g_pointer_moved_cb;
static std::function<void(const std::string&)> g_open_cb;
static std::string g_to_open;   // asked for before there was one to call

// The time zone the user chose: the library reads a zone from its file, which a sandboxed
// app can't open, so it's given the zone's rules. (Every thread asks by localtime_r.)
static std::atomic<bool> g_hour12{true};
static void followClock(const shared::XBusMessage& m) {
    shared::TimezoneState st{};
    std::memcpy(&st, m.payload_, sizeof(st));
    g_hour12 = st.hour12_ != 0;
    st.rules_[sizeof(st.rules_) - 1] = '\0';
    const char* now = std::getenv("TZ");
    if (!st.rules_[0] || (now && std::strcmp(now, st.rules_) == 0)) return;
    ::setenv("TZ", st.rules_, 1);
    ::tzset();
}
bool XApplication::hour12() noexcept { return g_hour12; }
static std::function<void()> g_ending_cb;          // set: told once as Run() ends (setOnEnding)
static std::atomic<bool> g_asked_to_end{false};    // SIGTERM or SIGHUP came
static std::function<void()> g_close_request_cb;   // set: we ask before closing (kAsksToClose)
static std::function<void(bool)> g_tab_close_cb;   // (setOnTabClose)
static std::weak_ptr<xserver::IpcSocket> g_window_socket;   // the window's connection, while Run() has it
static std::function<void(bool)> g_shown_cb;
static bool g_unseen = false;   // no one can see it, in an app that hasn't asked to be told: looked at less often
static bool g_in_front = false;        // the person is at this window (RenderMessageStatus::InFront)
bool XApplication::inFront() noexcept { return g_in_front; }
static bool g_window_hidden = false;   // no one can see it (minimized, behind another tab): nothing drawn
static std::vector<XApplication::BarTab> g_bar_tabs;   // setTitleBarTabs
static float g_title_bar = 0.0f;                   // setTitleBar: how tall, 0 if it has none
static float g_title_buttons = 0.0f;               // what the window's buttons take of it
static bool g_close_window = false;                // closeWindow(): Run() ends
static float g_cursor_x = 0.0f, g_cursor_y = 0.0f;  // last known pointer position
static bool g_pointer_from_touch = false;            // a tap's click is being handed to the widgets
bool XApplication::pointerFromTouch() noexcept { return g_pointer_from_touch; }

void XApplication::cursorPosition(float& x, float& y) noexcept {
    x = g_cursor_x;
    y = g_cursor_y;
}

XApplication::PointerButton
XApplication::pointerButton(const shared::InputMessage& event) noexcept {
    switch (event.modifiers_ >> 16) {   // button code packed in the high bits
        case 272: return PointerButton::Left;
        case 273: return PointerButton::Right;
        case 274: return PointerButton::Middle;
        default:  return PointerButton::Unknown;
    }
}

static xserver::UniqueFd* g_dropped_fd = nullptr;   // valid only while a drop is told of

xserver::UniqueFd XApplication::takeDroppedFile() noexcept {
    return g_dropped_fd ? std::move(*g_dropped_fd) : xserver::UniqueFd{};
}

// Text dropped on a field goes in where it was dropped, as if clicked there and typed. (Only
// the toolkit's own fields: what else shows text may do something with it, as a terminal does,
// and a web page chooses what its drags are.)
static void dropText(Offset at, const std::string& text) noexcept {
    const auto root = g_root_node.lock();
    std::shared_ptr<Element> field;
    for (auto n = root ? root->hitTest(at) : nullptr; n && !field; n = n->parent()) {
        const auto el = n->getOwnerElement();
        if (!el) continue;
        const auto w = el->sourceWidget();
        const auto lines = std::dynamic_pointer_cast<MultilineTextInputWidget>(w);
        if (lines ? !lines->readOnly() : std::dynamic_pointer_cast<TextInputWidget>(w) != nullptr) field = el;
    }
    if (!field || field->sourceWidget()->isDisabled()) return;
    shared::InputMessage m{};
    m.type_       = shared::InputEventType::MouseButton;
    m.value_a_    = static_cast<int32_t>(at.x_);
    m.value_b_    = static_cast<int32_t>(at.y_);
    m.modifiers_  = 272u << 16;
    m.char_value_ = 1;
    (void)field->handleEvent(m);
    m.char_value_ = 0;
    (void)field->handleEvent(m);
    XApplication::releasePointer();
    if (XApplication::getFocusedElement() != field) return;
    for (const auto& part : shared::imeMessages(shared::InputEventType::ImeCommit, text)) (void)field->handleEvent(part);
    XApplication::requestFrame();
}

static void handleDnDMessage(const shared::XBusMessage& msg, xserver::UniqueFd fd) noexcept {
    shared::DnDEvent ev{};
    std::memcpy(&ev, msg.payload_, sizeof(ev));
    static std::string parts;   // (of something long, before its Drop)
    switch (static_cast<shared::DnDOpcode>(msg.opcode_)) {
    case shared::DnDOpcode::Part: {
        shared::DnDPart part{};
        std::memcpy(&part, msg.payload_, sizeof(part));
        shared::joinPart(parts, part);
        break;
    }
    case shared::DnDOpcode::Drop: {
        std::string data(ev.data_, strnlen(ev.data_, sizeof(ev.data_)));
        if (data.empty()) data = std::exchange(parts, {});
        if (g_drop_cb &&
            (g_drop_mime.empty() ||
             std::strcmp(ev.mime_type_, g_drop_mime.c_str()) == 0)) {
            g_dropped_fd = &fd;
            g_drop_cb(ev.x_, ev.y_, data);
            g_dropped_fd = nullptr;
        } else if (std::strncmp(ev.mime_type_, "text/plain", sizeof(ev.mime_type_)) == 0) {
            dropText({ev.x_, ev.y_}, data);
        }
        break;
    }
    case shared::DnDOpcode::DragEnd:
        g_dnd_source_active = false;
        break;
    default:
        break;
    }
}

static std::shared_ptr<Element> g_pointer_capture = nullptr;

static bool g_capture_beyond = false;

void XApplication::capturePointer(std::shared_ptr<Element> element) noexcept {
    g_pointer_capture = std::move(element);
    g_capture_beyond = false;
}
void XApplication::capturePointerBeyond(std::shared_ptr<Element> element) noexcept {
    g_pointer_capture = std::move(element);
    g_capture_beyond = g_pointer_capture != nullptr;
}
void XApplication::releasePointer() noexcept {
    g_pointer_capture = nullptr;
    g_capture_beyond = false;
}
std::shared_ptr<Element> XApplication::getPointerCapture() noexcept {
    return g_pointer_capture;
}

// Does `text` contain a letter or digit — not only symbols like "▾", "✕" or
// emoji? Looks at UTF-8 lead bytes: ASCII alphanumerics, Latin/Greek/Cyrillic…
// (C2–DF) and CJK/Hangul (E3–EF) count; the punctuation, arrow and symbol
// block (E2) and emoji (F0+) don't.
static bool saysSomething(const std::string& text) {
    for (unsigned char c : text)
        if (std::isalnum(c) || (c >= 0xC2 && c <= 0xDF) || (c >= 0xE3 && c <= 0xEF)) return true;
    return false;
}

// A control of its own (a focus stop: something clicked or typed into).
static bool isControl(const RenderNode& n) {
    return (n.cursor() == CursorShape::Pointer || n.cursor() == CursorShape::Text) && n.getOwnerElement();
}

// The first visible text in `n`'s subtree that says something, skipping the
// subtree `skip` and, below `n`, other controls: a button's caption names the
// button, not the field beside it ("Back" isn't the address field's name).
static std::string firstMeaningfulText(const RenderNode& n, const RenderNode* skip, bool top = true) {
    if (&n == skip || !n.isVisible()) return {};
    if (!top && isControl(n)) return {};
    if (auto* t = dynamic_cast<const RenderText*>(&n))
        return saysSomething(t->text()) ? t->text() : std::string{};
    for (const auto& c : n.children())
        if (auto s = firstMeaningfulText(*c, skip, false); !s.empty()) return s;
    return {};
}

// A name for a control that has none of its own, the way screen readers find
// one: its own text ("APPEARANCE"), else the nearest text around it — a list
// row's title for the switch at its end ("Dark Mode").
static std::string nearestLabel(const RenderNode& node) {
    if (auto own = firstMeaningfulText(node, nullptr); !own.empty()) return own;
    auto p = node.parent();
    for (int up = 0; p && up < 3; ++up, p = p->parent())
        if (auto t = firstMeaningfulText(*p, &node); !t.empty()) return t;
    return {};
}

static void moveFocusFrom(const RenderNode& root, bool forward);   // keyboard focus traversal, below
static void focusElement(const std::shared_ptr<Element>& el);
static void setFocusRing(const std::shared_ptr<Element>& el);

void XApplication::setOnFrame(std::function<void()> cb) noexcept { g_frame_cb = std::move(cb); }

static std::function<void(int, int)> g_resize_cb;
void XApplication::setOnResize(std::function<void(int, int)> cb) noexcept { g_resize_cb = std::move(cb); }

static std::function<bool()> g_draw_needed;
static std::optional<std::chrono::steady_clock::time_point> g_wake_at;
void XApplication::setDrawNeeded(std::function<bool()> cb) noexcept { g_draw_needed = std::move(cb); }
static bool g_may_rest = false;
void XApplication::setMayRest() noexcept { g_may_rest = true; }
void XApplication::setOnShown(std::function<void(bool)> cb) noexcept { g_shown_cb = std::move(cb); }
static bool g_frame_wanted = false;           // the next pass draws, whatever it came of
static std::optional<std::chrono::steady_clock::time_point> g_frame_at;   // ... and comes by then (requestFrame's own, beside g_wake_at)
static std::function<void(bool handles)> g_breathe;   // see breathe, and showNext (handles nothing)
static bool g_breathing = false;
static std::function<bool()> g_on_breathe;
static std::function<bool(const shared::InputMessage&)> g_wheel_waits;
static std::vector<std::function<bool()>> g_scrollers;

// The button under the pointer, lit with the theme's hover (RenderBox::setHovered); none
// once the pointer has left the window, or is over something that isn't a button.
static std::weak_ptr<RenderNode> g_lit;
static void light(const std::shared_ptr<RenderNode>& under) noexcept {
    const auto was = g_lit.lock();
    if (was == under) return;
    if (was) static_cast<RenderBox*>(was.get())->setHovered(false);
    if (under) static_cast<RenderBox*>(under.get())->setHovered(true);
    g_lit = under;
    XApplication::requestFrame();
}
// ... and what has the scroll bar under it, which grows wide.
static std::weak_ptr<RenderNode> g_bar;
static void hoverAt(const std::shared_ptr<RenderNode>& root, bool gone, Offset at) noexcept {
    const auto bar = root && !gone ? scrollBarAt(*root, at) : nullptr;
    if (const auto was = g_bar.lock(); was && was != bar) was->pointAtBar(nullptr);
    if (bar) {
        const Offset o = bar->getAbsoluteOffset(), in{at.x_ - o.x_, at.y_ - o.y_};
        bar->pointAtBar(&in);
    }
    g_bar = bar;
    std::shared_ptr<RenderNode> under;
    if (root && !gone && !bar)                                   // (a press there is the bar's, not a button's beside it)
        for (auto n = root->hitTest(at); n; n = n->parent())
            if (auto* box = dynamic_cast<RenderBox*>(n.get()); box && box->isButton()) {
                if (box->hoverable()) under = n;
                break;
            }
    light(under);
}

void XApplication::requestFrame() noexcept {
    g_frame_wanted = true;
    if (!g_frame_at) g_frame_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(16);
}

void XApplication::breathe() noexcept {
    if (!g_breathe || g_breathing) return;
    g_breathing = true;
    g_breathe(true);
    g_breathing = false;
}

void XApplication::showNext() noexcept {
    if (!g_breathe || g_breathing) return;
    g_breathing = true;
    g_breathe(false);
    g_breathing = false;
}

void XApplication::setOnBreathe(std::function<bool()> cb) noexcept { g_on_breathe = std::move(cb); }
void XApplication::setWheelWaits(std::function<bool(const shared::InputMessage&)> cb) noexcept { g_wheel_waits = std::move(cb); }
bool XApplication::breathing() noexcept { return g_breathing; }

void XApplication::addScroller(std::function<bool()> step) noexcept { g_scrollers.push_back(std::move(step)); }

bool XApplication::stepScrollers() noexcept {
    std::vector<std::function<bool()>> moving;
    moving.swap(g_scrollers);
    for (auto& step : moving)
        if (step()) g_scrollers.push_back(std::move(step));
    return !moving.empty();
}

void XApplication::wakeIn(double ms) noexcept {
    const auto at = std::chrono::steady_clock::now() + std::chrono::microseconds(static_cast<int64_t>(std::clamp(ms, 0.0, 60000.0) * 1000));
    if (!g_wake_at || at < *g_wake_at) g_wake_at = at;
}

static std::atomic<std::thread::id> g_ui_thread{};
static std::atomic<int> g_window_w{0}, g_window_h{0};
// The transparent shell paints over the (blue) desktop wallpaper; an app over
// its theme's window background. What the contrast audit starts from.
static bool g_transparent_window = false;
static Color behindWindow() {
    return g_transparent_window ? Color{0.06f, 0.16f, 0.38f, 1.0f}
                                : ThemeManager::getInstance().windowBackground();
}

void XApplication::windowSize(int& w, int& h) noexcept {
    w = g_window_w.load();
    h = g_window_h.load();
}

bool XApplication::onUiThread() noexcept {
    return g_ui_thread.load() == std::this_thread::get_id();
}

// Self-pipe that wakes the frame loop's poll() when work is posted — it idles
// up to 100 ms otherwise, and a worker's result (say, each fetched map tile)
// waited that long, twice per round trip.
static int g_wake_pipe[2] = {-1, -1};

void XApplication::post(std::function<void()> fn) noexcept {
    {
        std::lock_guard<std::mutex> lk(g_post_mu);
        g_posted.push_back(std::move(fn));
    }
    if (g_wake_pipe[1] >= 0) {
        const char b = 1;
        (void)::write(g_wake_pipe[1], &b, 1);   // non-blocking: a full pipe already wakes it
    }
}

void XApplication::moveFocus(bool forward) noexcept {
    if (auto root = g_root_node.lock()) moveFocusFrom(*root, forward);
}

// The element on screen that a widget made.
static std::shared_ptr<Element> elementOf(const std::shared_ptr<Widget>& widget) {
    auto root = g_root_node.lock();
    if (!root || !widget) return nullptr;
    std::shared_ptr<Element> found;
    std::function<void(const RenderNode&)> walk = [&](const RenderNode& n) {
        if (found) return;
        if (auto el = n.getOwnerElement(); el && el->sourceWidget() == widget) { found = el; return; }
        for (const auto& c : n.children()) walk(*c);
    };
    walk(*root);
    return found;
}

std::shared_ptr<RenderNode> nodeOf(const std::shared_ptr<Widget>& widget) noexcept {
    const auto el = widget ? elementOf(widget) : nullptr;
    return el ? el->getRenderNode() : nullptr;
}

bool XApplication::focusWidget(const std::shared_ptr<Widget>& widget) noexcept {
    const auto found = elementOf(widget);
    if (!found) return false;
    focusElement(found);
    return true;
}

bool XApplication::moveFocusWithin(const std::shared_ptr<Widget>& widget, bool forward) noexcept {
    const auto found = elementOf(widget);
    const auto node = found ? found->getRenderNode() : nullptr;
    if (!node) return false;
    moveFocusFrom(*node, forward);
    requestFrame();
    return true;
}

bool XApplication::reveal(const std::shared_ptr<Widget>& widget) noexcept {
    const auto found = elementOf(widget);
    const auto node = found ? found->getRenderNode() : nullptr;
    if (!node || !revealInScrollViews(*node)) return false;
    requestFrame();
    return true;
}

bool XApplication::scrollTo(const std::shared_ptr<Widget>& widget) noexcept {
    const auto found = elementOf(widget);
    const auto node = found ? found->getRenderNode() : nullptr;
    if (!node) return false;
    for (auto p = node->parent(); p; p = p->parent()) {
        auto* view = dynamic_cast<RenderScrollView*>(p.get());
        if (!view) continue;
        view->setScrollY(view->getScrollY() + node->getAbsoluteOffset().y_ - view->getAbsoluteOffset().y_);
        view->applyScroll();
        requestFrame();
        return true;
    }
    return false;
}

void XApplication::requestFocus(std::shared_ptr<Element> element) noexcept {
    // Focused again (Tab clicks a field, which focuses it, then focuses it):
    // said once, or the screen reader starts it over.
    const bool again = element && element == g_focused_element;
    g_focused_element = element;
    if (!element) setFocusRing(nullptr);          // (the ring stayed round what had it)
    if (element) { g_pressed_node.reset(); g_place.pressed = false; }   // (the later of the two is where Tab goes on from)
    if (element && !again) element->onFocused();
    // Auto-announce the focused element for screen readers, phrased the way a
    // screen reader speaks ("Save, button" / "Wi-Fi, switch, on").
    if (element && !again && !g_returning) {
        auto tree = element->getSemanticTree();
        // No name of its own (or only a generic one — "Switch", "Text field"):
        // use the text around it.
        auto lower = [](std::string v) { for (char& c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return v; };
        const std::string l = lower(tree.label);
        // (Not a text area's: the text around it would be the text in it.)
        if (tree.role != "TextArea" &&
            (!saysSomething(l) || l == lower(tree.role) || l == "text field" || l == "container")) {
            if (auto node = element->getRenderNode())
                if (auto near = nearestLabel(*node); !near.empty()) tree.label = near;
        }
        a11y::NodeDesc desc{.role = tree.role, .label = tree.label, .value = tree.value};
        // For toggle roles the value string carries the state; map it to the
        // tri-state so describe() says "checked"/"on"/"selected" rather than
        // echoing the raw word after the role.
        if (tree.role == "Checkbox" || tree.role == "Switch" || tree.role == "Radio") {
            desc.value.clear();
            if (tree.value == "checked" || tree.value == "on" ||
                tree.value == "selected" || tree.value == "true" || tree.value == "1")
                desc.checked = 1;
            else if (tree.value == "unchecked" || tree.value == "off" ||
                     tree.value == "not selected" || tree.value == "false" ||
                     tree.value == "0")
                desc.checked = 0;
        }
        announce(a11y::describe(desc));
    }
}

void XApplication::onGamepadEvent(
    std::function<void(const GamepadEvent&)> cb) noexcept {
    g_gamepad_cb = std::move(cb);
}

void XApplication::announce(const std::string& text) noexcept {
    auto* bus = getBus();
    if (!bus || text.empty()) return;
    shared::AccessibilityAnnounce ann{};
    ann.surface_id_ = g_surface_id;
    std::size_t len = std::min(text.size(), sizeof(ann.text_) - 1);
    std::memcpy(ann.text_, text.data(), len);
    ann.text_[len] = '\0';
    bus->Call("com.freebsdx.Accessibility",
              static_cast<uint32_t>(shared::AccessibilityOpcode::Announce),
              {reinterpret_cast<const uint8_t*>(&ann), sizeof(ann)},
              [](const shared::XBusMessage&) {});
}

// Flatten a SemanticNode tree (pre-order BFS) into a flat node list.
static void flattenSemantic(const SemanticNode& node,
                            uint32_t parent_id,
                            std::vector<shared::AccessibilityTreeNode>& out) {
    shared::AccessibilityTreeNode n{};
    n.id_        = node.id;
    n.parent_id_ = parent_id;
    std::size_t rl = std::min(node.role.size(),  std::size_t(15));
    std::size_t ll = std::min(node.label.size(), std::size_t(23));
    std::memcpy(n.role_,  node.role.data(),  rl);  n.role_[rl]  = '\0';
    std::memcpy(n.label_, node.label.data(), ll);  n.label_[ll] = '\0';
    n.x_ = node.x; n.y_ = node.y; n.w_ = node.width; n.h_ = node.height;
    out.push_back(n);
    for (const auto& child : node.children) {
        flattenSemantic(child, node.id, out);
    }
}

void XApplication::updateAccessibilityTree(const std::shared_ptr<Element>& root) noexcept {
    auto* bus = getBus();
    if (!bus || !root) return;

    std::vector<shared::AccessibilityTreeNode> flat;
    flattenSemantic(root->getSemanticTree(), 0, flat);

    uint32_t total = static_cast<uint32_t>(flat.size());
    uint32_t pages = (total + 2) / 3;
    for (uint32_t p = 0; p < pages; ++p) {
        shared::AccessibilityTreePage page{};
        page.surface_id_  = g_surface_id;
        page.total_nodes_ = total;
        page.page_index_  = p;
        uint32_t base  = p * 3;
        uint32_t count = std::min(3u, total - base);
        page.node_count_ = count;
        for (uint32_t i = 0; i < count; ++i) {
            page.nodes_[i] = flat[base + i];
        }
        bus->Call("com.freebsdx.Accessibility",
                  static_cast<uint32_t>(shared::AccessibilityOpcode::UpdateTree),
                  {reinterpret_cast<const uint8_t*>(&page), sizeof(page)},
                  [](const shared::XBusMessage&) {});
    }
}

std::shared_ptr<Element> XApplication::getFocusedElement() noexcept {
    return g_focused_element;
}

XBusClient* XApplication::getBus() noexcept {
    return g_xbus.get();
}

// FBX_LAYOUT_AUDIT=1: report nodes that laid out absurdly large (more than 4x
// the window) — the mark of a child that took a container's unbounded 100000 px
// cross axis (a FlexRow with a flexible Spacer in a column without Stretch,
// whose right-aligned buttons end up off-screen). Layout runs on hidden nodes
// too, so one pass covers every panel built at startup. Only the outermost
// offender of each subtree is reported, named by the first texts inside it.
// It also reports visible content squeezed into a zero-size box (see below).
// ── Keyboard focus traversal ─────────────────────────────────────────────────
// Tab / Shift+Tab move focus through the window's controls in layout order and
// Enter / Space activate the focused one — for keyboard and screen-reader
// users (focus could only be moved with the mouse). A control is a visible
// node showing a pointer (buttons, switches, sliders…) or text (fields) cursor.
static std::weak_ptr<RenderNode> g_ring_node;

static void collectFocusable(const RenderNode& n, std::vector<std::shared_ptr<Element>>& out) {
    if (!n.isVisible()) return;
    const Size sz = n.getSize();
    if ((n.cursor() == CursorShape::Pointer || n.cursor() == CursorShape::Text || n.holdsStops()) &&
        sz.width_ > 0 && sz.height_ > 0) {
        if (auto el = n.getOwnerElement()) { out.push_back(el); return; }   // its label isn't a separate stop
    }
    for (const auto& c : n.children()) collectFocusable(*c, out);
}

static focus_place::Stop stopOf(const std::shared_ptr<Element>& el) {
    const auto node = el->getRenderNode();
    const SemanticNode what = el->getSemanticTree();
    const Offset o = node->getAbsoluteOffset();
    const Size sz = node->getSize();
    const auto widget = el->sourceWidget();
    return {what.role, widget && !widget->key().empty() ? "#" + widget->key() : what.label, o.x_, o.y_, sz.width_, sz.height_};
}
static std::vector<focus_place::Stop> stopsOf(const std::vector<std::shared_ptr<Element>>& els) {
    std::vector<focus_place::Stop> out;
    for (const auto& el : els) out.push_back(stopOf(el));
    return out;
}

// The list of rows that `el` is one of (Widget::setArrowKeys), or null.
static std::shared_ptr<RenderNode> listOf(const std::shared_ptr<Element>& el) {
    for (auto n = el ? el->getRenderNode() : nullptr; n; n = n->parent()) if (n->arrowKeys()) return n;
    return nullptr;
}

// `el` is where it is. (Not in a menu or a question over the window: they go, and it's behind them.)
static void keepPlace(const RenderNode& root, const std::shared_ptr<Element>& el, bool pressed) {
    if (!el || root.children().empty() || !isShownIn(*root.children()[0], el->getRenderNode())) return;
    std::vector<std::shared_ptr<Element>> els;
    collectFocusable(*root.children()[0], els);
    const auto it = std::find(els.begin(), els.end(), el);
    if (it == els.end()) return;
    g_place = {el, pressed, stopsOf(els), static_cast<size_t>(it - els.begin()), std::nullopt, listOf(el)};
}

// Where Tab goes on from when what had the place is gone, if the page is the same still.
static std::optional<size_t> placeAmong(const RenderNode& root, const std::vector<std::shared_ptr<Element>>& stops) {
    if (g_place.stops.empty()) return std::nullopt;
    if (const auto el = g_place.el.lock(); el && isShownIn(root, el->getRenderNode())) return std::nullopt;
    const auto now = stopsOf(stops);
    if (!focus_place::samePage(g_place.stops, g_place.at, now)) return std::nullopt;
    return focus_place::nearest(g_place.stops[g_place.at], now);
}

static void setFocusRing(const std::shared_ptr<Element>& el) {
    if (auto old = g_ring_node.lock()) old->setFocusRing(false);
    g_ring_node.reset();
    if (!el) return;
    if (auto node = el->getRenderNode()) { node->setFocusRing(true); g_ring_node = node; }
}

KeyboardPlace keyboardPlace() noexcept {
    const auto el = g_focused_element;
    return {el, el && el->getRenderNode() && g_ring_node.lock() == el->getRenderNode()};
}
void leaveKeyboard() noexcept {
    XApplication::requestFocus(nullptr);
    setFocusRing(nullptr);
}
void backToKeyboard(const KeyboardPlace& place) noexcept {
    const auto el = place.at.lock();
    if (!el) return;
    XApplication::requestFocus(el);
    setFocusRing(place.ring ? el : nullptr);
}
bool isShownIn(const RenderNode& root, std::shared_ptr<RenderNode> node) noexcept {
    for (; node; node = node->parent()) {
        if (!node->isVisible()) return false;
        if (node.get() == &root) return true;
        const auto in = node->parent();
        if (!in || std::find(in->children().begin(), in->children().end(), node) == in->children().end()) return false;
    }
    return false;
}

// What's asked over the window, if anything is: what's in it, null until it's drawn.
struct Asked { bool any = false; std::shared_ptr<RenderNode> node; };
static Asked asked() {
    const auto& over = OverlayManager::instance().overlays();
    const int top = OverlayManager::question(over);
    if (top < 0) return {};
    const auto el = elementOf(over[static_cast<size_t>(top)].content);
    return {true, el ? el->getRenderNode() : nullptr};
}

// After each layout: where the keyboard is is kept, and if what had it is gone, what's now of
// that name has it. (A field isn't given it back: its text and caret are the app's to put back.)
static bool isIn(const RenderNode& root, std::shared_ptr<RenderNode> node) {      // (hidden or not)
    for (; node && node.get() != &root; node = node->parent()) {
        const auto in = node->parent();
        if (!in || std::find(in->children().begin(), in->children().end(), node) == in->children().end()) return false;
    }
    return node != nullptr;
}
static void followPlace(const RenderNode& root) {
    const auto el = g_focused_element;
    if (!el) return;
    if (isShownIn(root, el->getRenderNode())) {
        if (!g_place.pressed && g_place.el.lock() != el) keepPlace(root, el, false);
        g_place.gone.reset();
        return;
    }
    const auto node = el->getRenderNode();
    // A field that has gone with its form hears no more keys: an Enter would send it again.
    if (node && node->cursor() == CursorShape::Text && !isIn(root, node)) return XApplication::requestFocus(nullptr);
    if (g_place.pressed || g_place.stops.empty() || g_place.el.lock() != el || !node ||
        node->cursor() != CursorShape::Pointer || g_ring_node.lock() != node || asked().any) return;
    // (The new list may come a little later, from a service. Not much later: the user's elsewhere.)
    const auto now = std::chrono::steady_clock::now();
    if (!g_place.gone) g_place.gone = now;
    if (now - *g_place.gone > std::chrono::seconds(2)) return;
    std::vector<std::shared_ptr<Element>> els;
    collectFocusable(root, els);
    const auto stops = stopsOf(els);
    if (!focus_place::samePage(g_place.stops, g_place.at, stops)) return;
    auto it = focus_place::same(g_place.stops[g_place.at], stops);
    // (A row that was deleted: the arrows go on from the one in its place.)
    if (const auto list = g_place.list.lock(); !it && list && isShownIn(root, list)) {
        std::vector<focus_place::Stop> rows;
        std::vector<size_t> which;
        for (size_t i = 0; i < els.size(); ++i) if (listOf(els[i]) == list) { rows.push_back(stops[i]); which.push_back(i); }
        if (const auto near = focus_place::nearest(g_place.stops[g_place.at], rows)) it = which[*near];
    }
    if (!it) return;
    g_returning = true;
    XApplication::requestFocus(els[*it]);
    g_returning = false;
    setFocusRing(els[*it]);
    if (const auto list = listOf(els[*it])) list->setLastRow(els[*it]->getRenderNode());
    keepPlace(root, els[*it], false);
    g_moved_in_press = g_pressing;
}

// Whether it's a number's − or + (a StepperWidget's): what a held key goes on pressing.
static bool inStepper(const std::shared_ptr<RenderNode>& node) {
    for (auto n = node; n; n = n->parent())
        if (const auto owner = n->getOwnerElement(); owner && std::dynamic_pointer_cast<StepperWidget>(owner->sourceWidget())) return true;
    return false;
}

// A click at the centre of `el` (press + release, left button).
static void clickElement(const std::shared_ptr<Element>& el) {
    auto node = el->getRenderNode();
    if (!node) return;
    const Offset o = node->getAbsoluteOffset();
    const Size sz = node->getSize();
    shared::InputMessage m{};
    m.type_      = shared::InputEventType::MouseButton;
    m.value_a_   = static_cast<int32_t>(o.x_ + sz.width_ / 2);
    m.value_b_   = static_cast<int32_t>(o.y_ + sz.height_ / 2);
    m.modifiers_ = 272u << 16;   // BTN_LEFT, as the input loop packs it
    m.char_value_ = 1;
    // What does nothing by itself is for what it's in, as a real click there is: a number's −
    // and +, the taskbar's icons. (Not beyond a scrolled view: there it may be out of sight.)
    auto to = el;
    const auto button = std::dynamic_pointer_cast<ButtonWidget>(el->sourceWidget());
    // (A section's header row is such a thing too: no button, the section opens.)
    const bool others = !button || (!button->onPressed() && !button->isDisabled());
    if (!to->handleEvent(m) && others)
        for (auto n = node->parent(); n && !dynamic_cast<RenderScrollView*>(n.get()); n = n->parent())
            if (const auto owner = n->getOwnerElement(); owner && owner != el && owner->handleEvent(m)) { to = owner; break; }
    m.char_value_ = 0;
    (void)to->handleEvent(m);
    // (The input loop lets go of the pointer after a real release; kept, the next real
    // click would go to this field instead of what's under the pointer.)
    XApplication::releasePointer();
}

// Focus the element (a field also starts editing), announce it, ring it.
static void focusElement(const std::shared_ptr<Element>& el) {
    auto node = el->getRenderNode();
    if (node && node->cursor() == CursorShape::Text) clickElement(el);   // a field starts editing
    XApplication::requestFocus(el);   // also announces it for the screen reader
    setFocusRing(el);
    // Scrolled into view: focus below the fold was focus nobody could see.
    if (node && revealInScrollViews(*node)) XApplication::requestFrame();
}

// A press, by mouse or finger: the ring is for the keyboard, and Tab goes on from what was pressed.
// (Pressing a button doesn't give it the keyboard: a field being typed in keeps it.)
static void pressedAt(const std::shared_ptr<RenderNode>& root, Offset at) {
    setFocusRing(nullptr);
    g_pressed_node = root ? root->hitTest(at) : nullptr;
    for (auto n = g_pressed_node.lock(); n; n = n->parent())
        if (isControl(*n)) { keepPlace(*root, n->getOwnerElement(), true); break; }
}

// Move keyboard focus to the next / previous control under `root`.
static std::weak_ptr<Widget> g_tab_first;
void XApplication::setTabFirst(const std::shared_ptr<Widget>& widget) noexcept { g_tab_first = widget; }
static std::weak_ptr<Widget> g_tab_next;
void XApplication::setTabNext(const std::shared_ptr<Widget>& widget) noexcept { g_tab_next = widget; }

// The row of `list` that Tab comes to: the one it left, or what's chosen, or the first.
static std::shared_ptr<Element> rowForTab(const RenderNode& list) {
    std::vector<std::shared_ptr<Element>> rows;
    collectFocusable(list, rows);
    if (const auto last = list.lastRow())
        for (const auto& el : rows) if (el->getRenderNode() == last) return el;
    for (const auto& el : rows) if (el->getRenderNode()->isChosen()) return el;
    return rows.empty() ? nullptr : rows.front();
}

static void focusRow(const std::shared_ptr<RenderNode>& list, const std::shared_ptr<Element>& row) {
    list->setLastRow(row->getRenderNode());
    focusElement(row);
}

// Up, Down, Home and End in a list of rows: from the one that has the keyboard, or the one
// pressed last (Up and Down only: the others scroll what's under the pointer).
static bool moveInList(const RenderNode& root, int key) {
    constexpr int kUp = 103, kDown = 108, kHome = 102, kEnd = 107;
    if (key != kUp && key != kDown && key != kHome && key != kEnd) return false;
    auto from = XApplication::getFocusedElement();
    if (!from || g_ring_node.lock() != from->getRenderNode() || !isShownIn(root, from->getRenderNode()) || !listOf(from)) {
        from.reset();
        if (g_place.pressed && (key == kUp || key == kDown)) {
            from = g_place.el.lock();
            if (!from || !isShownIn(root, from->getRenderNode())) {      // (its list was made anew)
                std::vector<std::shared_ptr<Element>> stops;
                collectFocusable(root, stops);
                const auto now = stopsOf(stops);
                const auto it = focus_place::same(g_place.stops[g_place.at], now);
                from = it ? stops[*it] : nullptr;
            }
        }
    }
    const auto list = listOf(from);
    if (!list) return false;
    std::vector<std::shared_ptr<Element>> rows;
    collectFocusable(*list, rows);
    const auto it = std::find(rows.begin(), rows.end(), from);
    if (it == rows.end()) return false;
    const size_t at = static_cast<size_t>(it - rows.begin()), last = rows.size() - 1;
    focusRow(list, rows[key == kHome ? 0 : key == kEnd ? last : key == kUp ? (at ? at - 1 : 0) : std::min(at + 1, last)]);
    return true;
}

static void moveFocusFrom(const RenderNode& root, bool forward) {
    std::vector<std::shared_ptr<Element>> stops;
    collectFocusable(root, stops);
    if (const auto bar = elementOf(g_tab_first.lock()); bar && bar->getRenderNode())
        std::stable_partition(stops.begin(), stops.end(), [&](const auto& el) {
            for (auto n = el->getRenderNode(); n; n = n->parent()) if (n == bar->getRenderNode()) return true;
            return false;
        });
    if (stops.empty()) return;
    if (const auto up = nodeOf(std::exchange(g_tab_next, {}).lock()); up && isShownIn(root, up)) {
        const auto first = std::find_if(stops.begin(), stops.end(), [&](const auto& el) { return isShownIn(*up, el->getRenderNode()); });
        if (first != stops.end()) return focusElement(*first);
    }
    auto it = stops.end();
    for (auto n = g_pressed_node.lock(); n && it == stops.end(); n = n->parent())
        it = std::find_if(stops.begin(), stops.end(), [&](const auto& el) { return el->getRenderNode() == n; });
    if (it != stops.end() && *it != XApplication::getFocusedElement() && (*it)->getRenderNode()->holdsStops() &&
        (*it)->tabInto(forward, true)) return;       // (a page pressed on: on from there, in it)
    std::optional<size_t> place;                     // what's now where the one that's gone was
    if (it == stops.end() && g_place.pressed) place = placeAmong(root, stops);
    if (it == stops.end() && !place) it = std::find(stops.begin(), stops.end(), XApplication::getFocusedElement());
    if (it == stops.end() && !place) place = placeAmong(root, stops);
    // (A list of rows is one stop: from a row, on past the others.)
    const auto step = [&](size_t at) {
        const auto list = listOf(stops[at]);
        size_t to = at;
        do to = forward ? (to + 1) % stops.size() : (to + stops.size() - 1) % stops.size();
        while (list && to != at && listOf(stops[to]) == list);
        return to;
    };
    size_t i;
    if (place) i = forward ? *place : step(*place);
    else if (it == stops.end()) i = forward ? 0 : stops.size() - 1;
    else {
        i = step(static_cast<size_t>(it - stops.begin()));
    }
    // What has stops of its own: to one of them; past it, when it has none.
    for (size_t n = 0; n < stops.size() && stops[i]->getRenderNode()->holdsStops(); ++n) {
        if (stops[i]->tabInto(forward, false)) return setFocusRing(nullptr);
        i = step(i);
    }
    if (stops[i]->getRenderNode()->holdsStops()) return;
    if (const auto list = listOf(stops[i])) return focusRow(list, place && forward ? stops[i] : rowForTab(*list));
    focusElement(stops[i]);
}

bool menuKey(const shared::InputMessage& in, const RenderNode& root) noexcept {
    if (in.type_ != shared::InputEventType::KeyPress || in.value_b_ == 0 || (in.modifiers_ & (2u | 4u | 8u))) return false;
    auto& mgr = OverlayManager::instance();
    const int top = OverlayManager::topmostInteractive(mgr.overlays());
    if (top < 0 || !mgr.overlays()[static_cast<size_t>(top)].menu) return false;
    const auto& menu = mgr.overlays()[static_cast<size_t>(top)];
    const int k = in.value_a_;
    if (k == 1) {                                                          // Esc
        mgr.dismiss(menu.id);
        XApplication::requestFrame();
        return true;
    }
    const bool shift = (in.modifiers_ & 1u) != 0;
    const bool on = k == 108 || (k == 15 && !shift), back = k == 103 || (k == 15 && shift);
    const bool first = k == 102, last = k == 107, choose = k == 28 || k == 96 || k == 57;
    if (!on && !back && !first && !last && !choose) return k == 105 || k == 106;   // (Left, Right: nobody's)

    std::shared_ptr<RenderNode> card, chosen;                              // (none until it's drawn)
    const std::function<void(const std::shared_ptr<RenderNode>&)> find = [&](const std::shared_ptr<RenderNode>& n) {
        if (const auto el = n->getOwnerElement()) {
            if (el->sourceWidget() == menu.content) card = n;
            if (menu.chosen && el->sourceWidget() == menu.chosen) chosen = n;
        }
        for (const auto& c : n->children()) find(c);
    };
    for (const auto& c : root.children()) find(c);
    if (!card) return true;
    std::vector<std::shared_ptr<Element>> rows;                            // (those that can be chosen)
    collectFocusable(*card, rows);
    std::erase_if(rows, [](const auto& r) { return r->sourceWidget() && r->sourceWidget()->isDisabled(); });
    if (rows.empty()) return true;
    const auto at = [&](const std::shared_ptr<RenderNode>& n) {
        return n ? std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r->getRenderNode() == n; }) : rows.end();
    };
    auto now = at(g_lit.lock());
    if (choose) {
        if (now != rows.end()) clickElement(*now);
        XApplication::requestFrame();
        return true;
    }
    if (now == rows.end()) now = at(chosen);
    const size_t n = rows.size();
    size_t i = 0;
    if (last || (back && now == rows.end())) i = n - 1;
    else if (!first && now != rows.end()) i = (static_cast<size_t>(now - rows.begin()) + (on ? 1 : n - 1)) % n;
    if (dynamic_cast<RenderBox*>(rows[i]->getRenderNode().get())) light(rows[i]->getRenderNode());
    const auto said = rows[i]->getSemanticTree();
    XApplication::announce(a11y::describe({.role = said.role, .label = said.label, .value = said.value}));
    XApplication::requestFrame();
    return true;
}

// Page Up / Page Down / Home / End that nothing else used: scroll the view
// around the focused control, else the one under the pointer, else the
// window's biggest. True if something scrolled.
static bool handleScrollKeys(const shared::InputMessage& in, RenderNode& root,
                             const std::shared_ptr<Element>& focused) {
    if (in.type_ != shared::InputEventType::KeyPress || in.value_b_ == 0) return false;
    if (in.modifiers_ & (4u | 8u)) return false;   // Alt / Super: someone's shortcut
    const int k = in.value_a_;
    if (k != 102 && k != 104 && k != 107 && k != 109) return false;
    auto focus_node = focused ? focused->getRenderNode() : nullptr;
    RenderScrollView* view = focus_node ? scrollViewAround(focus_node.get()) : nullptr;
    if (!view) view = scrollViewAt(root, {g_cursor_x, g_cursor_y});
    if (!view) view = mainScrollView(root);
    if (!view || !scrollByKey(*view, k)) return false;
    XApplication::requestFrame();
    return true;
}

// Handle Tab / Shift+Tab / Enter / Space / Esc. True if consumed.
static bool handleFocusKeys(const shared::InputMessage& in, const RenderNode& root) {
    constexpr int kTab = 15, kEnter = 28, kSpace = 57, kKpEnter = 96;
    if (in.type_ == shared::InputEventType::KeyPress && in.value_b_ != 2) g_pressing = g_moved_in_press = false;   // (not a repeat)
    if (in.type_ != shared::InputEventType::KeyPress || in.value_b_ == 0) return false;
    const bool shift = (in.modifiers_ & 1u) != 0;
    if (in.value_a_ == 1) {                       // Esc closes a menu or the like; a dialog wants an answer
        auto& over = OverlayManager::instance();
        for (auto it = over.overlays().rbegin(); it != over.overlays().rend(); ++it) {
            if (!it->interactive) continue;
            if ((it->modal || it->stays) && !it->escapes) {
                if (!it->on_escape || (in.modifiers_ & (1u | 2u | 4u | 8u)) || in.value_b_ == 2) return false;
                const auto cancel = it->on_escape;      // (it closes the question: `it` is gone then)
                cancel();
                XApplication::requestFrame();
                return true;
            }
            over.dismiss(it->id);
            XApplication::requestFrame();
            return true;
        }
        return false;
    }
    if (in.value_a_ == kTab && !(in.modifiers_ & (2u | 4u | 8u))) {   // not Ctrl/Alt/Super+Tab
        if (auto cur = XApplication::getFocusedElement(); cur && cur->wantsTabKey() && (!shift || cur->wantsShiftTab()))
            return false;   // the focused element's own (a terminal's completion)
        // A question over the window: among its answers, not in what's behind it.
        const auto question = asked();
        if (!question.any) moveFocusFrom(root, !shift);
        else if (question.node) moveFocusFrom(*question.node, !shift);
        return true;
    }
    if (!(in.modifiers_ & (1u | 2u | 4u | 8u)) && !asked().any && moveInList(root, in.value_a_)) return true;
    // (Plain: Ctrl+Enter and the like are the app's or the field's, not a press of what has the ring.)
    if ((in.value_a_ == kEnter || in.value_a_ == kKpEnter || in.value_a_ == kSpace) && !(in.modifiers_ & (1u | 2u | 4u | 8u))) {
        auto cur = XApplication::getFocusedElement();
        auto node = cur && !cur->takesEnter() ? cur->getRenderNode() : nullptr;
        // Text fields take Enter/Space themselves; activate buttons, switches…
        // (Only what's there to be seen: not a panel's that has closed, nor what a question is over.)
        const auto question = asked();
        if (node && node->cursor() == CursorShape::Pointer && g_ring_node.lock() == node &&
            isShownIn(root, node) && (!question.any || (question.node && isShownIn(*question.node, node)))) {
            if (g_moved_in_press) return true;
            // Held, it goes on pressing (a number's +), but only the control that it pressed, as it was
            // then: the "Next" of one page can be the "Erase and install" of the one after.
            const bool repeat = in.value_b_ == 2;
            const std::string name = cur->getSemanticTree().label;
            if (repeat && (!g_pressing || name != g_pressed_name)) return g_moved_in_press = true;
            // Held, a switch isn't flipped again and again, nor a button pressed: one press, one
            // answer. Only a number's − and + go on.
            if (repeat && !inStepper(node)) return true;
            g_pressed_name = name;
            g_pressing = true;
            keepPlace(root, cur, false);             // (what it does may make this list anew)
            clickElement(cur);
            return true;
        }
        // (Held since it pressed something: not typed into a field that has the keyboard by now.)
        if (g_pressing && in.value_b_ == 2) return true;
    }
    return false;
}

// FBX_UI_DUMP=1: on SIGUSR1, print every visible text on screen (labels and
// fields — a password field's masked display) with its position, between
// "[ui-dump] begin" and "[ui-dump] end". For functional tests: inject input,
// signal, read back what the app shows. Off unless the variable is set, so
// SIGUSR1 keeps its default meaning everywhere else.
// Also every control Tab would reach: "control x,y,wxh in|out role|value|label", `out`
// when it's scrolled out of sight. And, as they're made, "[ui-call] service opcode".
// With FBX_UI_HOLD=1 as well, SIGUSR2 holds the calls back from then on: they're only
// printed, so a test can press the buttons that would change the computer.
static std::atomic<bool> g_ui_dump_requested{false};

static void dumpControls(const RenderNode& root) {
    std::vector<std::shared_ptr<Element>> stops;
    collectFocusable(root, stops);
    for (const auto& el : stops) {
        const auto node = el->getRenderNode();
        if (!node || node->holdsStops()) continue;
        const Offset o = node->getAbsoluteOffset();
        const Size sz = node->getSize();
        const float cx = o.x_ + sz.width_ / 2, cy = o.y_ + sz.height_ / 2;
        auto inside = [&](const RenderNode& n) {
            const Offset a = n.getAbsoluteOffset();
            const Size s = n.getSize();
            return cx >= a.x_ && cy >= a.y_ && cx < a.x_ + s.width_ && cy < a.y_ + s.height_;
        };
        const RenderNode* view = scrollViewAround(node.get());
        const SemanticNode what = el->getSemanticTree();
        std::string label = what.label;
        for (char& c : label) if (c == '\n' || c == '|') c = ' ';
        std::fprintf(stderr, "[ui-dump] control %.0f,%.0f,%.0fx%.0f %s %s|%s|%s\n", o.x_, o.y_, sz.width_, sz.height_,
                     inside(root) && (!view || inside(*view)) ? "in" : "out",
                     what.role.c_str(), what.value.c_str(), fbx::shared::withSigns(label).c_str());
        // Where typing goes: pressing a field shows little else.
        if (el == g_focused_element && what.role.starts_with("Text"))
            std::fprintf(stderr, "[ui-dump] typing at %.0f,%.0f\n", o.x_, o.y_);
        if (el == g_focused_element) std::fprintf(stderr, "[ui-dump] keyboard on %s\n", fbx::shared::withSigns(label).c_str());
    }
}

static void dumpUiText(const RenderNode& root) {
    std::fprintf(stderr, "[ui-dump] begin\n");
    // The window's size, so a test can tell what is out of sight.
    std::fprintf(stderr, "[ui-dump] window %.0fx%.0f\n", root.getSize().width_, root.getSize().height_);
    // Where the pointer last was, in the window: with where it was put on the
    // screen, a test learns where the window is.
    std::fprintf(stderr, "[ui-dump] pointer %.0f,%.0f\n", g_cursor_x, g_cursor_y);
    std::function<void(const RenderNode&)> walk = [&](const RenderNode& n) {
        if (!n.isVisible()) return;
        if (std::string t = n.visibleText(); !t.empty()) {
            Offset o = n.getAbsoluteOffset();
            for (char& c : t) if (c == '\n') c = ' ';
            std::fprintf(stderr, "[ui-dump] %.0f,%.0f %s\n", o.x_, o.y_, fbx::shared::withSigns(t).c_str());
        }
        if (auto lines = n.visibleLines(); !lines.empty()) {
            const Offset o = n.getAbsoluteOffset();
            for (const auto& l : lines)
                if (!l.text.empty())
                    std::fprintf(stderr, "[ui-dump] %.0f,%.0f %s\n", o.x_ + l.at.x_, o.y_ + l.at.y_, fbx::shared::withSigns(l.text).c_str());
        }
        for (const auto& c : n.children()) walk(*c);
    };
    walk(root);
    dumpControls(root);
    std::fprintf(stderr, "[ui-dump] end\n");
}

static void auditLayout(const RenderNode& root, float window_w, float window_h) {
    auto texts = [](const RenderNode& n) {
        std::string out;
        std::vector<const RenderNode*> stack{&n};
        int found = 0;
        while (!stack.empty() && found < 3) {
            const RenderNode* cur = stack.back();
            stack.pop_back();
            if (auto* t = dynamic_cast<const RenderText*>(cur); t && !t->text().empty()) {
                out += (found++ ? " | " : "") + t->text().substr(0, 40);
            }
            const auto& kids = cur->children();
            for (auto it = kids.rbegin(); it != kids.rend(); ++it) stack.push_back(it->get());
        }
        return out.empty() ? std::string("(no text)") : out;
    };
    int reported = 0;
    // A page in a scroll view can be as long as its rows make it: there, only a box
    // much longer than what's in it counts.
    auto filled = [](const RenderNode& n) {
        float end = 0;
        const float top = n.getAbsoluteOffset().y_;
        for (const auto& c : n.children())
            end = std::max(end, c->getAbsoluteOffset().y_ + c->getSize().height_ - top);
        return end >= n.getSize().height_ / 2;
    };
    std::function<void(const RenderNode&, bool, bool)> walk = [&](const RenderNode& n, bool parent_bad, bool scrolls) {
        Size sz = n.getSize();
        bool bad = sz.width_ > 4 * window_w || (sz.height_ > 4 * window_h && !(scrolls && filled(n)));
        scrolls = scrolls || dynamic_cast<const RenderScrollView*>(&n) != nullptr;
        if (bad && !parent_bad) {
            ++reported;
            std::fprintf(stderr, "[layout-audit] %.0fx%.0f%s: %s\n", sz.width_, sz.height_,
                         n.isVisible() ? "" : " (hidden)", texts(n).c_str());
        }
        for (const auto& c : n.children()) walk(*c, bad || parent_bad, scrolls);
    };
    walk(root, false, false);
    std::fprintf(stderr, "[layout-audit] %d oversized subtree(s)\n", reported);

    // The opposite failure: content laid out into a zero-width or zero-height
    // box, so it never shows (Maps' map area came out 0 px wide). Only visible
    // nodes count, and only real content — non-empty text or an image — so
    // empty labels and spacers aren't reported. Outermost offender only.
    auto content = [](const RenderNode& n) -> std::string {
        std::vector<const RenderNode*> stack{&n};
        while (!stack.empty()) {
            const RenderNode* cur = stack.back();
            stack.pop_back();
            if (!cur->isVisible()) continue;
            if (auto* t = dynamic_cast<const RenderText*>(cur); t && !t->text().empty())
                return "\"" + t->text().substr(0, 40) + "\"";
            if (auto* im = dynamic_cast<const RenderImage*>(cur); im && !im->getPixels().empty())
                return "image " + std::to_string(im->getPixelWidth()) + "x" + std::to_string(im->getPixelHeight());
            for (const auto& c : cur->children()) stack.push_back(c.get());
        }
        return {};
    };
    int collapsed = 0;
    std::function<void(const RenderNode&)> walk0 = [&](const RenderNode& n) {
        if (!n.isVisible()) return;
        Size sz = n.getSize();
        if (sz.width_ < 0.5f || sz.height_ < 0.5f) {
            if (std::string what = content(n); !what.empty()) {
                ++collapsed;
                std::fprintf(stderr, "[layout-audit] collapsed %.0fx%.0f: %s\n", sz.width_, sz.height_, what.c_str());
            }
            return;   // its subtree is part of the same problem
        }
        for (const auto& c : n.children()) walk0(*c);
    };
    walk0(root);
    std::fprintf(stderr, "[layout-audit] %d collapsed subtree(s)\n", collapsed);

    // Contrast: each visible text against what is actually painted behind it
    // (the fills of its ancestors, composited over the window's clear colour),
    // by the WCAG contrast ratio. Below 3:1 is hard to read at any size — the
    // mark of a colour hard-coded for one theme (white text in the light
    // theme, black on a dark panel). Siblings stacked underneath and images
    // aren't considered: a lower bound on what is checked, not a renderer.
    const Theme theme = ThemeManager::getInstance().getCurrentTheme();
    int low = 0;
    std::set<std::string> seen;
    adapt::active() = !ThemeManager::getInstance().isDarkMode();   // as the paint pass does
    std::function<void(const RenderNode&, Color)> walkC = [&](const RenderNode& n, Color bg) {
        if (!n.isVisible()) return;
        RenderNode::AdaptScope adapting(n);
        Size sz = n.getSize();
        if (sz.width_ < 0.5f || sz.height_ < 0.5f) return;   // collapsed: reported above
        Color fill;
        if (n.fillColor(theme, fill)) bg = composite(fill, bg);
        if (auto* t = dynamic_cast<const RenderText*>(&n); t && !t->text().empty()) {
            Color fg = composite(t->effectiveColor(theme, bg), bg);   // exactly what paint chooses
            float ratio = contrastRatio(fg, bg);
            // Symbols (▾ ✕ •) and placeholder dashes are decoration, not reading.
            if (ratio < 3.0f && saysSomething(t->text()) && seen.insert(t->text()).second) {
                ++low;
                if (low <= 25)
                    std::fprintf(stderr, "[layout-audit] low-contrast %.1f:1 \"%s\" (text %.2f,%.2f,%.2f on %.2f,%.2f,%.2f)\n",
                                 ratio, t->text().substr(0, 40).c_str(), fg.r, fg.g, fg.b, bg.r, bg.g, bg.b);
            }
        }
        for (const auto& c : n.children()) walkC(*c, bg);
    };
    walkC(root, behindWindow());
    std::fprintf(stderr, "[layout-audit] %d low-contrast text(s)\n", low);

    // Text with no room around it: up against the window's side, or against or over the
    // edge of a button that shows its box. What scrolls sideways is meant to be cut off.
    int tight = 0;
    std::function<void(const RenderNode&, const RenderNode*)> walkT = [&](const RenderNode& n, const RenderNode* button) {
        if (!n.isVisible() || dynamic_cast<const RenderHScroll*>(&n)) return;
        Color fill;
        if (auto* b = dynamic_cast<const RenderBox*>(&n); b && b->isButton())
            button = b->fillColor(theme, fill) ? b : nullptr;
        if (auto* t = dynamic_cast<const RenderText*>(&n); t && saysSomething(t->text())) {
            const float left = n.getAbsoluteOffset().x_ + t->padding(), right = left + t->drawnWidth();
            const char* what = nullptr;
            if (button) {
                const float from = button->getAbsoluteOffset().x_, to = from + button->getSize().width_;
                if (left < from - 0.5f || right > to + 0.5f) what = "spills out of its button";
                else if (left < from + 2.0f || right > to - 2.0f) what = "touches its button's edge";
            }
            if (!what && left < 2.0f) what = "touches the window's left side";
            if (!what && right > window_w - 2.0f) what = "runs off the window's right side";
            if (what && ++tight <= 25)
                std::fprintf(stderr, "[layout-audit] %s: \"%s\"\n", what, t->text().substr(0, 40).c_str());
        }
        for (const auto& c : n.children()) walkT(*c, button);
    };
    walkT(root, nullptr);
    std::fprintf(stderr, "[layout-audit] %d text(s) without margin\n", tight);

    // FBX_LAYOUT_AUDIT=2: also dump the tree's first levels — position, size,
    // flags and first text — to see how a window is actually laid out.
    const char* level = std::getenv("FBX_LAYOUT_AUDIT");
    if (!level || std::string_view(level) != "2") return;
    std::function<void(const RenderNode&, int, float, float)> dump =
        [&](const RenderNode& n, int depth, float ox, float oy) {
            Offset o = n.getOffset();
            Size sz = n.getSize();
            float x = ox + o.x_, y = oy + o.y_;
            std::string t;
            if (auto* rt = dynamic_cast<const RenderText*>(&n)) t = " \"" + rt->text().substr(0, 30) + "\"";
            std::fprintf(stderr, "[layout-dump] %*s%.0f,%.0f %.0fx%.0f%s%s\n", depth * 2, "", x, y,
                         sz.width_, sz.height_, n.isVisible() ? "" : " hidden", t.c_str());
            if (depth < 9)
                for (const auto& c : n.children()) dump(*c, depth + 1, x, y);
        };
    dump(root, 0, 0, 0);
}

namespace { bool g_sandbox_shell = false; }
namespace detail { void keepTextReplacementsFolder(int dir_fd) noexcept; }   // widget.cc

void XApplication::sandboxShell() noexcept { g_sandbox_shell = true; }

// Tell the compositor which of our title bar is controls, when that has changed.
static void tellTitleBar(xserver::IpcSocket& socket, RenderNode& root, float width) {
    static std::vector<titlebar::Span> told;
    static int told_light = -1;
    if (root.children().empty()) return;
    RenderNode& content = *root.children()[0];
    auto spans = titlebar::spans(content, OverlayManager::instance().overlays(), width - g_title_buttons, g_title_bar, shared::kMaxBarSpans);
    const bool light = titlebar::lightAt(content, {width - g_title_buttons / 2, g_title_bar / 2},
                                         ThemeManager::getInstance().getCurrentTheme(),
                                         ThemeManager::getInstance().windowBackground());
    if (told_light == static_cast<int>(light) && spans == told) return;
    size_t i = 0;
    do {
        const auto at = [&](size_t k) { return k < spans.size() ? spans[k] : titlebar::Span{0, 0}; };
        shared::RenderMessage m{};
        m.surface_id_ = g_surface_id;
        m.status_ = shared::RenderMessageStatus::BarSpans;
        m.stride_ = static_cast<uint32_t>(i);
        m.width_ = static_cast<uint32_t>(std::min<size_t>(4, spans.size() - i));
        m.height_ = light;
        m.damage_x_ = at(i).from;
        m.damage_y_ = at(i).to;
        m.damage_width_ = at(i + 1).from;
        m.damage_height_ = at(i + 1).to;
        m.geom_x_ = static_cast<int32_t>(std::floor(at(i + 2).from));
        m.geom_y_ = static_cast<int32_t>(std::ceil(at(i + 2).to));
        m.geom_w_ = static_cast<int32_t>(std::floor(at(i + 3).from));
        m.geom_h_ = static_cast<int32_t>(std::ceil(at(i + 3).to));
        i += 4;
        m.buffer_index_ = i >= spans.size();
        if (!socket.sendMessage({reinterpret_cast<const uint8_t*>(&m), sizeof(m)})) return;   // (again next frame)
    } while (i < spans.size());
    told = std::move(spans);
    told_light = light;
}

// And where its tabs are. None while a menu or a dialog is open: clicks are for that.
static void tellBarTabs(xserver::IpcSocket& socket) {
    static std::vector<XApplication::BarTab> told;
    std::vector<XApplication::BarTab> tabs;
    if (OverlayManager::topmostInteractive(OverlayManager::instance().overlays()) < 0) tabs = g_bar_tabs;
    if (tabs.size() > shared::kMaxBarTabs) tabs.resize(shared::kMaxBarTabs);
    if (tabs == told) return;
    for (size_t i = 0; i < std::max<size_t>(tabs.size(), 1); ++i) {
        const XApplication::BarTab t = i < tabs.size() ? tabs[i] : XApplication::BarTab{};
        shared::RenderMessage m{};
        m.surface_id_ = g_surface_id;
        m.status_ = shared::RenderMessageStatus::BarTab;
        m.width_ = t.id;
        m.stride_ = static_cast<uint32_t>(i);
        m.buffer_index_ = i + 1 >= tabs.size();
        m.damage_x_ = t.from;
        m.damage_y_ = t.to;
        m.damage_width_ = t.cross_from;
        m.damage_height_ = t.cross_to;
        if (!socket.sendMessage({reinterpret_cast<const uint8_t*>(&m), sizeof(m)})) return;   // (again next frame)
    }
    told = std::move(tabs);
}

// A key, as the loop gives it: to an open menu, the app's own hooks, focus (Tab, Enter and
// Space on what has the ring), then the control that has the keyboard, then scrolling.
static void routeKey(const shared::InputMessage& input_msg, const std::shared_ptr<Element>& root_element) {
    // Global shortcuts (e.g. Ctrl+S) get first refusal on
    // key presses, before the focused element — so a text
    // field doesn't swallow them. A true return consumes it.
    // (An open menu's keys are its before that.)
    if (menuKey(input_msg, *root_element->getRenderNode())) {
        // the menu's
    } else if (g_key_cb && input_msg.type_ == shared::InputEventType::KeyPress &&
               g_key_cb(input_msg.value_a_, input_msg.value_b_ != 0, input_msg.modifiers_)) {
        // the app's own (a game's: every key, down and up)
    } else if (g_shortcut_cb &&
        input_msg.type_ == shared::InputEventType::KeyPress &&
        input_msg.value_b_ != 0 && g_shortcut_cb(input_msg)) {
        // consumed by a global accelerator
    } else if (handleFocusKeys(input_msg, *root_element->getRenderNode())) {
        // Tab moved focus / Enter or Space activated the focused control
    } else {
        // Keyboard and other events go to the focused element;
        // Page Up/Down, Home and End it doesn't use scroll.
        auto focused = XApplication::getFocusedElement();
        // (A question's up: what has the keyboard behind it hears nothing.)
        if (const auto question = asked(); question.any && focused &&
            !(question.node && isShownIn(*question.node, focused->getRenderNode()))) focused = nullptr;
        const bool used = focused ? focused->handleEvent(input_msg)
                                  : root_element->handleEvent(input_msg);
        const bool esc = input_msg.type_ == shared::InputEventType::KeyPress && input_msg.value_a_ == 1 &&
                         input_msg.value_b_ == 1 && !(input_msg.modifiers_ & (1u | 2u | 4u | 8u));
        if (!used && esc && g_escape_cb && !asked().any && g_escape_cb()) XApplication::requestFrame();
        else if (!used) (void)handleScrollKeys(input_msg, *root_element->getRenderNode(), focused);
    }
}

void XApplication::keyForTests(const shared::InputMessage& key, const std::shared_ptr<Element>& root) { routeKey(key, root); }

int XApplication::Run(std::shared_ptr<Widget> root, const std::string& socket_path_arg, bool allow_background, bool is_shell, InitCallback on_init, bool transparent_bg, uint32_t shell_surface_id) noexcept {
    // $XBUS_SOCKET, set by the compositor that started us, wins over what the app was
    // built to ask for (every app names the desktop's usual socket): a headless run's
    // apps reach its compositor, not the live one.
    // The canvas's own graphics device (CanvasWidget::prepareCard) is closed when Run ends,
    // whichever way it ends, after everything below that draws with it. It was closed from
    // an exit handler: the graphics driver was unloaded while the program was running its
    // exit handlers, one of the driver's own was called afterwards, and every app with a
    // canvas on the card ended with a crash (seen first when the shaders weren't found).
    struct CardClosed {
        ~CardClosed() { CanvasWidget::closeCard(); }
    } card_closed;
    const char* env_socket = std::getenv("XBUS_SOCKET");
    const std::string socket_path = env_socket && *env_socket ? std::string(env_socket) : socket_path_arg;
    g_ui_thread = std::this_thread::get_id();
    g_transparent_window = transparent_bg;
    if (std::getenv("FBX_UI_DUMP"))
    {
        std::signal(SIGUSR1, [](int) { g_ui_dump_requested.store(true); });   // async-signal-safe
        XBusClient::traceCalls(true);
        if (std::getenv("FBX_UI_HOLD")) std::signal(SIGUSR2, [](int) { XBusClient::holdCalls(); });
    }
    if (g_wake_pipe[0] < 0) (void)::pipe2(g_wake_pipe, O_NONBLOCK | O_CLOEXEC);
    (void)allow_background;
    // (The desktop's icons are Files', on a shell surface of their own: #39.)
    const char* who = !is_shell ? "xapp" : shell_surface_id == shared::kDesktopSurfaceId ? "desktop" : "xshell";
    fbx::shared::Logger::init(who);
    // Backtrace on fatal faults, before anything can crash. Installed pre-sandbox;
    // once cap_enter() runs, the crash-time spool open() is denied and the handler
    // falls back to a stderr-only trace (still captured in the app's log).
    fbx::xserver::installCrashHandler(who);
    LOG_INFO("Starting SDK Framework...");

    auto shared_socket = std::make_shared<xserver::IpcSocket>(socket_path);
    bool connected = false;
    for (int i = 0; i < 50; ++i) {
        if (shared_socket->connect()) {
            connected = true;
            break;
        }
        if (i % 10 == 0) {
            std::cout << "[xkit] Waiting for display server at " << socket_path << "... (Attempt " << i << ")\n" << std::flush;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!connected) {
        LOG_ERROR("Failed to connect to Display Server at {} after 5 seconds.", socket_path);
        return 1;
    }

    g_xbus = std::make_shared<XBusClient>(shared_socket);

    // App id is pid-derived; keep it nonzero (0 is reserved/invalid — the
    // compositor drops surface 0, since a zero id also results from a misframed
    // message) and clear of the desktop's, the lock screen's and the shell's, 997 to 999, which it
    // refuses anyone else: an app that happened to get that pid crashed on starting.
    // The whole pid: cut to 16 bits, pids above 65535 met others' ids.
    uint32_t app_id = static_cast<uint32_t>(getpid());
    if (app_id >= 997 && app_id <= 999) app_id += 0x100000;   // (above any pid)
    uint32_t my_surface_id = is_shell ? shell_surface_id : app_id;
    g_surface_id = my_surface_id;
    int window_w = 800, window_h = 600;

    shared::RenderMessage handshake{
        .surface_id_ = my_surface_id,
        .status_ = is_shell ? shared::RenderMessageStatus::ShellSurfaceCreated : shared::RenderMessageStatus::SurfaceCreated,
        .width_ = static_cast<uint32_t>(window_w),
        .height_ = static_cast<uint32_t>(window_h),
        .stride_ = is_shell ? 0 : shared::kResizes,
        .geom_x_ = static_cast<int32_t>(shared::kScales),   // we draw at the display's scale
        .geom_y_ = g_close_request_cb && !is_shell ? static_cast<int32_t>(shared::kAsksToClose) : 0,
        .geom_w_ = g_title_bar > 0.0f && !is_shell ? static_cast<int32_t>(shared::kDrawsBar) : 0,
        .geom_h_ = g_title_bar > 0.0f && !is_shell ? static_cast<int32_t>(g_title_bar) : 0,
        .buffer_index_ = shared::kReleases   // we wait for BufferReleased
    };

    std::span<const uint8_t> payload(reinterpret_cast<const uint8_t*>(&handshake), sizeof(handshake));
    if (!shared_socket->sendMessage(payload)) {
        LOG_ERROR("Failed to send handshake to Display Server.");
        return 1;
    }
    g_window_socket = shared_socket;

    LOG_INFO("Waiting for SurfaceReady acknowledgment from Master Server...");
    bool ready = false;
    bool resizes = false;   // the compositor's windows resize as ours does (protocol.h's kResizes)
    bool scaled = false;    // it tells us the display's scale (kScales)
    float scale = 1.0f;     // device pixels to a logical one
    while (!ready) {
        auto msg_res = shared_socket->receiveMessage();
        if (msg_res) {
            // A single stream read can coalesce an XBus broadcast (the compositor
            // sends the Shell window-list update immediately before SurfaceReady
            // whenever another window exists) with the RenderMessage ack. Walk
            // every frame rather than only the first, skipping XBus frames (keyed
            // by the magic) so we don't misread one as a RenderMessage and drop
            // the trailing SurfaceReady — which would hang the handshake forever.
            const auto& buf = msg_res.value().first;
            size_t off = 0;
            while (off + sizeof(shared::RenderMessage) <= buf.size()) {
                if (off + sizeof(shared::XBusMessage) <= buf.size()) {
                    uint32_t magic;
                    std::memcpy(&magic, buf.data() + off, sizeof(magic));
                    if (magic == shared::XBUS_MAGIC) { off += sizeof(shared::XBusMessage); continue; }
                }
                const auto* res = reinterpret_cast<const shared::RenderMessage*>(buf.data() + off);
                if (res->status_ == shared::RenderMessageStatus::SurfaceReady) {
                    window_w = static_cast<int>(res->width_);
                    window_h = static_cast<int>(res->height_);
                    resizes = !is_shell && res->buffer_index_ == shared::kResizes;
                    scaled = static_cast<uint32_t>(res->geom_x_) == shared::kScales;
                    if (scaled && std::isfinite(res->damage_x_) && res->damage_x_ >= 0.5f && res->damage_x_ <= 4.0f)
                        scale = res->damage_x_;
                    if (g_title_bar > 0.0f && static_cast<uint32_t>(res->geom_w_) == shared::kDrawsBar)
                        g_title_buttons = static_cast<float>(std::clamp(res->geom_h_, 0, 400));
                    g_window_w = window_w;
                    g_window_h = window_h;
                    // No size: refused (a reserved or taken id, too many surfaces, a shell
                    // surface from something that isn't the shell).
                    if (window_w <= 0 || window_h <= 0) {
                        LOG_ERROR("The display server refused the surface.");
                        return 1;
                    }
                    LOG_INFO("SurfaceReady Handshake Complete! Screen: {}x{}", window_w, window_h);
                    ready = true;
                    break;
                }
                off += sizeof(shared::RenderMessage);
            }
        }
        if (!ready) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    if (on_init) on_init(*g_xbus);

    // Announce app identity to the compositor.
    // XAPP_ID is set by xshell when launching a .xapp bundle.
    {
        const char* xapp_id = std::getenv("XAPP_ID");
        if (xapp_id && xapp_id[0]) {
            shared::XBusMessage ctx_msg{};
            ctx_msg.magic_ = shared::XBUS_MAGIC;
            std::strncpy(ctx_msg.service_name_, "com.freebsdx.SecurityContext",
                         sizeof(ctx_msg.service_name_) - 1);
            ctx_msg.opcode_ = static_cast<uint32_t>(shared::SecurityContextOpcode::SetContext);
            shared::SecurityContextInfo info{};
            info.surface_id_ = 0; // socket-level identity
            std::strncpy(info.app_id_, xapp_id, sizeof(info.app_id_) - 1);
            std::strncpy(info.sandbox_engine_, "org.freebsdx.Capsicum",
                         sizeof(info.sandbox_engine_) - 1);
            // instance_id = stringified PID
            auto pid_str = std::to_string(getpid());
            std::strncpy(info.instance_id_, pid_str.c_str(), sizeof(info.instance_id_) - 1);
            std::memcpy(ctx_msg.payload_, &info, sizeof(info));
            std::span<const uint8_t> sp(reinterpret_cast<const uint8_t*>(&ctx_msg),
                                        sizeof(ctx_msg));
            (void)shared_socket->sendMessage(sp);
        }
    }

    // The user's text size and reduce motion (accessibility): asked for now;
    // the answer, and every change after, comes in as a Preferences message.
    {
        shared::XBusMessage ask{};
        ask.magic_ = shared::XBUS_MAGIC;
        std::strncpy(ask.service_name_, "com.freebsdx.Accessibility", sizeof(ask.service_name_) - 1);
        ask.opcode_ = static_cast<uint32_t>(shared::AccessibilityOpcode::Preferences);
        (void)shared_socket->sendMessage({reinterpret_cast<const uint8_t*>(&ask), sizeof(ask)});
    }

    LOG_INFO("Initializing xkit Native Vulkan Client Renderer...");
    VulkanEngine renderer;
    if (!renderer.init(window_w, window_h, scale)) {
        LOG_ERROR("Vulkan Engine initialization failed.");
        return 1;
    }
    // The desktop shell renders a transparent desktop so app windows (stacked
    // below the shell) show through; its panels/overlays stay opaque. Apps and
    // the greeter keep an opaque background.
    renderer.setTransparentClear(transparent_bg);

    // Wrap the app's root in an OverlayHost so any widget can pop a
    // dropdown/menu/dialog via OverlayManager, rendered above all content. It is
    // transparent (pure pass-through) until an overlay is shown.
    auto host_root = std::make_shared<OverlayHostWidget>(root);
    auto root_element = host_root->createElement();
    root_element->mount(nullptr);

    // Apply default theme immediately so elements initialise their cached colors.
    root_element->onThemeChanged(ThemeManager::getInstance().getCurrentTheme());

    // Query the server for the persisted theme state (dark_mode + accent_idx).
    // The reply can be dropped during the burst of IPC traffic at startup: the
    // SOCK_STREAM transport coalesces messages and HandleIncoming only dispatches
    // the first message in each read, so a reply that shares a read with others
    // is lost. Re-issue the query (see the retry in the main loop) until it lands;
    // once the burst settles, replies arrive reliably. theme_applied stops it.
    auto theme_applied = std::make_shared<bool>(false);
    auto query_theme = [root_el = root_element, theme_applied]() {
        if (!g_xbus) return;
        g_xbus->Call("com.freebsdx.Theme",
            static_cast<uint32_t>(shared::ThemeOpcode::GetTheme),
            {},
            [root_el, theme_applied](const shared::XBusMessage& resp) {
                shared::ThemeState ts{};
                std::memcpy(&ts, resp.payload_, sizeof(ts));
                ThemeManager::getInstance().setDarkMode(ts.dark_mode_ != 0);
                ThemeManager::getInstance().setAccentIndex(static_cast<int>(ts.accent_idx_));
                root_el->onThemeChanged(ThemeManager::getInstance().getCurrentTheme());
                *theme_applied = true;
            });
    };
    query_theme();

    // Query the session locale and point the global Translator at it, so tr()
    // returns localized strings. Same retry rationale as query_theme; thereafter
    // a LocaleChanged broadcast (intercepted in the main loop) keeps it current.
    auto locale_applied = std::make_shared<bool>(false);
    auto query_locale = [locale_applied]() {
        if (!g_xbus) return;
        g_xbus->Call("com.freebsdx.Locale",
            static_cast<uint32_t>(shared::LocaleOpcode::GetLocale),
            {},
            [locale_applied](const shared::XBusMessage& resp) {
                shared::LocaleState ls{};
                std::memcpy(&ls, resp.payload_, sizeof(ls));
                Translator::global().setLocale(ls.locale_);
                *locale_applied = true;
            });
    };
    query_locale();

    // The time zone the user chose, and how the clock is read.
    if (g_xbus) g_xbus->Call("com.freebsdx.Timezone", static_cast<uint32_t>(shared::TimezoneOpcode::GetTZ), {}, [](const shared::XBusMessage& m) { followClock(m); });

    int sock_fd = shared_socket->fd();
    int flags = fcntl(sock_fd, F_GETFL, 0);
    fcntl(sock_fd, F_SETFL, flags | O_NONBLOCK);
    // Web fetches' own connection, if the app asked for one: opened now, while it can be.
    const int fetch_fd = detail::fetchChannelWanted() ? detail::openFetchChannel(socket_path) : -1;

    // --- Capsicum sandbox ---
    // By this point all filesystem access is complete:
    //   - XBus socket: connected and in non-blocking mode
    //   - Vulkan device + pipelines: opened/compiled during renderer.init()
    //   - Font atlas: loaded from disk during renderer.init() (FT_New_Face fd stays open)
    //   - Mesa shader cache: written during renderer.init(); subsequent writes fail silently
    // The shell only when it asked (sandboxShell()): it starts apps through a
    // launcher it forked first. Other shell surfaces (the lock screen) aren't.
#ifdef __FreeBSD__
    if (!is_shell || g_sandbox_shell) {
        // XBus socket: restrict to I/O and event-wait only
        cap_rights_t sock_rights;
        cap_rights_init(&sock_rights,
            CAP_READ, CAP_WRITE, CAP_RECV, CAP_SEND,
            CAP_EVENT, CAP_FCNTL, CAP_GETSOCKOPT, CAP_SETSOCKOPT);
        if (cap_rights_limit(sock_fd, &sock_rights) < 0) {
            LOG_WARN("cap_rights_limit(socket) failed: {}", strerror(errno));
        }
        if (fetch_fd >= 0 && cap_rights_limit(fetch_fd, &sock_rights) < 0) {
            LOG_WARN("cap_rights_limit(fetch socket) failed: {}", strerror(errno));
        }

        // stdout / stderr: write-only (logging)
        cap_rights_t io_rights;
        cap_rights_init(&io_rights, CAP_WRITE);
        (void)cap_rights_limit(STDOUT_FILENO, &io_rights);
        (void)cap_rights_limit(STDERR_FILENO, &io_rights);

        // The font directories, read-only: a face first asked for after cap_enter()
        // (a page's family, a weight like 500 nobody loaded yet) is opened through
        // these. Without them it drew in whatever face was loaded, while layout had
        // measured the right one: text came out clipped or overlapping.
        {
            std::vector<std::string> roots = {"/usr/local/share/fonts", "/usr/share/fonts"};
            if (const std::string& own = fbx::xrender::FontManager::bundledFontDir(); !own.empty())
                roots.push_back(own);   // the desktop's own (NanumGothic)
            if (const char* home = std::getenv("HOME"); home && *home) {
                roots.push_back(std::string(home) + "/.local/share/fonts");
                roots.push_back(std::string(home) + "/.fonts");
            }
            cap_rights_t font_rights;
            cap_rights_init(&font_rights, CAP_LOOKUP, CAP_READ, CAP_FSTAT, CAP_SEEK, CAP_FSTATAT, CAP_FCNTL);
            for (const std::string& dir : roots) {
                const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (fd < 0) continue;
                if (cap_rights_limit(fd, &font_rights) < 0) {
                    close(fd);
                    continue;
                }
                fbx::xrender::FontManager::addFontRoot(dir, fd);
            }
        }

        // Load the fonts text will ask for now: after cap_enter() a face can't
        // be opened any more (FreeType keeps the files it already has open),
        // so a face first needed later drew nothing — every label in a
        // sandboxed app came out blank.
        for (const char* family : {"", "monospace"})
            for (auto weight : {fbx::xrender::FontWeight::Light, fbx::xrender::FontWeight::Regular,
                                fbx::xrender::FontWeight::SemiBold, fbx::xrender::FontWeight::Bold})
                for (auto style : {fbx::xrender::FontStyle::Normal, fbx::xrender::FontStyle::Italic})
                    (void)fbx::xrender::FontManager::getFace(family, weight, style);
        (void)fbx::xrender::FontManager::getEmojiFace();
        (void)fbx::xrender::FontManager::getCjkFace();      // Japanese and Chinese text (and Korean's rest)
        (void)fbx::xrender::FontManager::getHangulFace();   // Korean text: its own font first
        (void)fbx::xrender::FontManager::getHangulFace(true);   // and their bolds
        (void)fbx::xrender::FontManager::getCjkFace(true);
        (void)fbx::xrender::FontManager::getLastResortFace();
        (void)fbx::xrender::FontManager::getIconFace();     // the desktop's own icons (#33)
        (void)fbx::xrender::FontManager::getSymbolFace();   // signs the text font hasn't

        // Read the time zone now: libc loads it on first use, and in the sandbox
        // that fails and every time shown is UTC.
        tzset();

        // libthr dlopen()s "/lib/libgcc_s.so.1" when a thread ends by
        // pthread_exit() (to unwind it). A full path makes the runtime linker
        // open the file even though the library is loaded, and in the sandbox
        // that fails: the thread ended without its destructors. Opening it by
        // that path now records the path, so the later call finds it.
        (void)dlopen("/lib/libgcc_s.so.1", RTLD_LAZY);

        // The text replacements' folder, read-only: the file is re-read when
        // Settings changes it (widget.cc).
        if (const char* home = std::getenv("HOME"); home && *home) {
            const std::string dir = std::string(home) + "/.config/freebsdx";
            // Made if missing: replacements added later must be seen too.
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            cap_rights_t r;
            cap_rights_init(&r, CAP_LOOKUP, CAP_READ, CAP_FSTAT, CAP_FSTATAT, CAP_SEEK, CAP_FCNTL);
            if (fd >= 0 && cap_rights_limit(fd, &r) == 0) detail::keepTextReplacementsFolder(fd);
            else if (fd >= 0) close(fd);
        }

        // Sanitizer builds: let the runtime cache the module map (and start its
        // symbolizer) now; inside capability mode it can't read either, and a
        // report came out as a CHECK failure instead of a stack.
        sanitizerPrepareForSandbox();

        // Enter capability mode — global namespace (filesystem, new sockets) now inaccessible.
        if (cap_enter() == 0) {
            LOG_INFO("Capsicum sandbox active.");

            // Notify the compositor so it can enforce tighter per-opcode policy.
            shared::XBusMessage sandbox_msg{};
            sandbox_msg.magic_ = shared::XBUS_MAGIC;
            std::strncpy(sandbox_msg.service_name_, "com.freebsdx.Sandbox",
                         sizeof(sandbox_msg.service_name_) - 1);
            sandbox_msg.opcode_ = static_cast<uint32_t>(shared::SandboxOpcode::EnterSandbox);
            shared::SandboxInfo info{};
            std::memcpy(sandbox_msg.payload_, &info, sizeof(info));
            std::span<const uint8_t> sp(
                reinterpret_cast<const uint8_t*>(&sandbox_msg), sizeof(sandbox_msg));
            (void)shared_socket->sendMessage(sp);
            // The fetch connection is this sandboxed app's too: the compositor treats it so.
            if (fetch_fd >= 0) (void)::send(fetch_fd, sp.data(), sp.size(), MSG_EOR);
        } else if (errno != ENOSYS) {
            // An app that should be sandboxed and isn't stops here rather than
            // run on unconfined. (The compositor no longer gives an unsandboxed
            // app more either: it asks the kernel, not this message.)
            // FBX_NO_SANDBOX=1 runs on, for debugging only.
            const char* dbg = std::getenv("FBX_NO_SANDBOX");
            if (!(dbg && std::strcmp(dbg, "1") == 0)) {
                LOG_ERROR("cap_enter() failed: {} — not running unsandboxed", strerror(errno));
                std::_Exit(1);
            }
            LOG_WARN("cap_enter() failed: {} — running unsandboxed (FBX_NO_SANDBOX=1)", strerror(errno));
        }
    }
#endif

    Ticker ticker;
    auto last_time = std::chrono::steady_clock::now();
    constexpr int kActiveFrameMs = 16;  // ~60 FPS while animating / interacting
    constexpr int kIdleFrameMs   = 100; // ~10 FPS when idle — enough to refresh
                                        // polled data (clock, CPU/mem) without
                                        // re-rendering a static UI 60x/second
    // While no one can see the window: ten everyday apps took 5% of a core, seen or not
    // (2026-12-28). A message, posted work, wakeIn and requestFrame run it at once, as ever.
    constexpr int kUnseenFrameMs = 1000;
    // In sight, but nothing has changed in it for three seconds: twice a second is enough
    // to find what an app only looks for (what comes to it wakes it at once). Whatever
    // changes has it look ten times a second again, so a clock's seconds stay even. Not the
    // shell (but setMayRest), nor an app that says itself when to draw (the Browser).
    constexpr int kCalmFrameMs = 500;
    constexpr auto kCalmAfter = std::chrono::seconds(3);
    auto last_change = std::chrono::steady_clock::now();

    // Cursor position accumulator — libinput sends relative motion; we track absolute here.
    float cursor_x = static_cast<float>(window_w) / 2.0f;
    float cursor_y = static_cast<float>(window_h) / 2.0f;

    // Last cursor shape we told the compositor to show while hovering our surface,
    // so we only send a set-shape request when the hovered widget's cursor changes.
    uint32_t last_cursor_shape = static_cast<uint32_t>(CursorShape::Default);
    bool pointer_here = false;   // a mouse is over the window (none was yet, or it left)
    const auto tell_cursor_shape = [&](const std::shared_ptr<RenderNode>& root) {
        if (!g_xbus) return;
        const uint32_t shape = static_cast<uint32_t>(root && g_bar.expired() ? root->resolveCursorAt({cursor_x, cursor_y}) : CursorShape::Default);
        if (shape == last_cursor_shape) return;
        last_cursor_shape = shape;
        g_xbus->Call("com.freebsdx.Input", 0x03, {reinterpret_cast<const uint8_t*>(&shape), sizeof(shape)}, nullptr);
    };

    // One finger: a widget's own touch handling, else a tap is a click, a drag
    // scrolls what's under it (or drags as a mouse would).
    TouchRouter touch_router({
        .raw = [&](const shared::InputMessage& m) { return root_element->handleEvent(m); },
        .pointer = [&](const shared::InputMessage& m) {
            cursor_x = std::clamp(static_cast<float>(m.value_a_), 0.0f, static_cast<float>(window_w));
            cursor_y = std::clamp(static_cast<float>(m.value_b_), 0.0f, static_cast<float>(window_h));
            g_cursor_x = cursor_x; g_cursor_y = cursor_y;
            if (m.type_ == shared::InputEventType::MouseButton && m.char_value_ != 0) pressedAt(root_element->getRenderNode(), {cursor_x, cursor_y});
            // (A finger's tap, handed on as a click: pointerFromTouch() while widgets hear it.)
            struct Tapping { Tapping() { g_pointer_from_touch = true; } ~Tapping() { g_pointer_from_touch = false; } } tapping;
            if (auto capture = getPointerCapture()) {
                (void)capture->handleEvent(m);
                if (m.type_ == shared::InputEventType::MouseButton && m.char_value_ == 0) releasePointer();
            } else {
                (void)root_element->handleEvent(m);
            }
        },
        .scrollAt = [&](Offset at) -> RenderScrollView* {
            auto rn = root_element->getRenderNode();
            return rn ? scrollViewAt(*rn, at) : nullptr;
        },
        .changed = [] { XApplication::requestFrame(); },
    });

    // Re-issue the startup theme query until its reply lands (see query_theme).
    // Retry roughly twice a second for the first ~8s so we ride out the startup
    // IPC burst; after that, any theme change arrives via the ThemeChanged
    // broadcast, so we stop re-asking.
    int  theme_retry_frames = 0;
    int  theme_retries_left = 16;
    int  locale_retry_frames = 0;
    int  locale_retries_left = 16;

    auto last_draw = std::chrono::steady_clock::now();
    bool drew = true;   // the last pass laid out and drew

    // The buffers the compositor may still be reading. Drawing into one of those
    // rewrote what was on screen, half-drawn, if the compositor composited it again
    // (a client drawing faster than it composites).
    LentBuffers lent;
    const auto takeRelease = [&](const std::vector<uint8_t>& data) {
        if (data.size() != sizeof(shared::RenderMessage)) return false;
        const auto* rm = reinterpret_cast<const shared::RenderMessage*>(data.data());
        if (rm->status_ != shared::RenderMessageStatus::BufferReleased || rm->surface_id_ != my_surface_id) return false;
        if (rm->buffer_index_ == shared::kReleases) lent.compositorReleases();
        else lent.released(rm->buffer_index_);
        return true;
    };

    // FBX_FRAME_STATS=1: once a second, how many frames were sent, how many areas each said
    // had changed and how much of the window those were (for finding what an app redraws);
    // and how many times it was painted to find nothing changed, which sends nothing.
    struct FrameStats {
        bool on = std::getenv("FBX_FRAME_STATS") != nullptr;
        std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
        int frames = 0, areas = 0, most_areas = 0, same = 0, large = 0;
        double share = 0, most = 0, draw_ms = 0;
        // `sent`: a frame went to the compositor (not one found the same as the last).
        void add(bool sent, size_t n, double part, double ms) {
            draw_ms += ms;
            if (sent) {
                ++frames;
                areas += static_cast<int>(n);
                most_areas = std::max(most_areas, static_cast<int>(n));
                large += part > 0.5;
                share += part;
                most = std::max(most, part);
            } else {
                ++same;
            }
            const auto now = std::chrono::steady_clock::now();
            const double s = std::chrono::duration<double>(now - since).count();
            if (s < 1) return;
            const int sent_n = std::max(frames, 1);
            std::fprintf(stderr, "[frames] %.1f s: %d frames sent, %.1f areas each (at most %d), %.1f%% of the window each (at most %.1f%%), %d of more than half; "
                                 "%d more painted and found unchanged (nothing sent); all in %.0f ms\n",
                         s, frames, static_cast<double>(areas) / sent_n, most_areas, 100 * share / sent_n, 100 * most, large, same, draw_ms);
            *this = {};
        }
    } frame_stats;

    // Render and export a frame.
    const auto present = [&](const std::shared_ptr<RenderNode>& root_node) {
        const auto paint_from = std::chrono::steady_clock::now();
        auto frame = renderer.paint(root_node);
        auto dmabuf_fd = frame.exportDmabuf();
        if (frame_stats.on && renderer.window_w_ && renderer.window_h_) {
            const double all = static_cast<double>(renderer.window_w_) * renderer.window_h_;
            double changed = 0;
            for (const RenderResult::Area& a : frame.areas_) changed += static_cast<double>(a.width) * a.height;
            if (frame.areas_.empty()) changed = static_cast<double>(frame.damage_width_) * frame.damage_height_;
            frame_stats.add(dmabuf_fd.isValid(), frame.areas_.empty() ? 1 : frame.areas_.size(), changed / all,
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - paint_from).count());
        }

        if (dmabuf_fd.isValid()) {
            last_change = std::chrono::steady_clock::now();
            for (const RenderResult::Area& a : frame.areas_) {
                shared::RenderMessage m{};
                m.surface_id_ = my_surface_id;
                m.status_ = shared::RenderMessageStatus::ChangedArea;
                m.damage_x_ = a.x;
                m.damage_y_ = a.y;
                m.damage_width_ = a.width;
                m.damage_height_ = a.height;
                if (!shared_socket->sendMessage({reinterpret_cast<const uint8_t*>(&m), sizeof(m)})) break;
            }
            shared::RenderMessage frame_msg{
                .surface_id_ = my_surface_id,
                .status_ = shared::RenderMessageStatus::FrameReady,
                .width_ = renderer.window_w_,    // the buffer's pixels
                .height_ = renderer.window_h_,
                .stride_ = scaled ? static_cast<uint32_t>(std::lround(renderer.scale() * 1000.0f)) : 0u,
                .damage_x_ = frame.damage_x_,
                .damage_y_ = frame.damage_y_,
                .damage_width_ = frame.damage_width_,
                .damage_height_ = frame.damage_height_,
                .buffer_index_ = frame.buffer_index_
            };
            std::span<const uint8_t> payload(reinterpret_cast<const uint8_t*>(&frame_msg), sizeof(frame_msg));
            auto send_res = shared_socket->sendMessage(payload, dmabuf_fd.get());
            if (!send_res) {
                LOG_ERROR("Failed to send FrameReady: {}", send_res.error().message());
                renderer.frameLost();   // (or, with nothing changing after it, the old one would stay in the window)
                g_frame_wanted = true;
                if (!g_frame_at) g_frame_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
            } else {
                lent.sent(frame.buffer_index_);
            }
        }

    };
    // Messages read while breathing, for the loop to take first.
    std::deque<decltype(shared_socket->receiveMessage())> held;
    bool wheel_held = false;   // (one of them is a wheel's turn: the next ones wait behind it)

    // Before drawing into a buffer the compositor may still be reading, wait for its
    // release: a tenth of a second at most (then draw anyway, as before). What else
    // comes meanwhile is kept for the loop.
    renderer.setBeforeDrawing([&](uint32_t index) {
        if (!lent.mustWait(index)) return;
        for (auto it = held.begin(); it != held.end();)   // a release read while breathing
            if (*it && takeRelease(it->value().first)) it = held.erase(it); else ++it;
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        while (lent.mustWait(index) && held.size() < 4096) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
            if (left <= 0) {
                static bool said = false;
                if (!std::exchange(said, true)) LOG_INFO("The compositor didn't release a buffer in time; drawing anyway");
                return;
            }
            (void)shared_socket->flushUnsent();   // (a release may wait on what we sent)
            struct pollfd pfd{shared_socket->fd(), POLLIN, 0};
            if (::poll(&pfd, 1, static_cast<int>(std::min<int64_t>(left, 10))) <= 0) continue;
            bool gone = false;
            while (held.size() < 4096) {
                auto got = shared_socket->receiveMessage();
                if (!got) {
                    const auto e = got.error();
                    if (e == std::errc::resource_unavailable_try_again || e.value() == EAGAIN || e.value() == EWOULDBLOCK) break;
                    held.push_back(std::move(got));   // (the loop says the compositor's gone)
                    gone = true;
                    break;
                }
                if (!takeRelease(got.value().first)) held.push_back(std::move(got));
            }
            if (gone) return;
        }
    });
    auto last_breath = std::chrono::steady_clock::now();
    g_breathe = [&](bool handles) {
        const auto now = std::chrono::steady_clock::now();
        const auto root = g_root_node.lock();
        if (now - last_breath < std::chrono::milliseconds(kActiveFrameMs) || !root) return;
        last_breath = now;
        while (handles && held.size() < 4096) {
            auto got = shared_socket->receiveMessage();
            if (!got) break;   // (an error comes again, in the loop)
            auto& data = got.value().first;
            // A wheel's turns scroll now; a pointer's move is known (a wheel goes by where
            // it is), and has its effect later.
            bool wheels = !data.empty() && data.size() % sizeof(shared::InputMessage) == 0;
            if (wheels && data.size() >= sizeof(shared::XBusMessage) && reinterpret_cast<const shared::XBusMessage*>(data.data())->magic_ == shared::XBUS_MAGIC) wheels = false;
            const auto* raws = reinterpret_cast<const shared::InputMessage*>(data.data());
            const size_t count = data.size() / sizeof(shared::InputMessage);
            if (wheels)
                for (size_t i = 0; i < count; ++i) {
                    if (raws[i].type_ == shared::InputEventType::MouseMove) {
                        g_cursor_x = std::clamp(static_cast<float>(raws[i].value_a_), 0.0f, static_cast<float>(window_w));
                        g_cursor_y = std::clamp(static_cast<float>(raws[i].value_b_), 0.0f, static_cast<float>(window_h));
                    }
                    if (raws[i].type_ != shared::InputEventType::MouseWheel) wheels = false;
                }
            if (held.empty()) wheel_held = false;
            if (wheels && !wheel_held && g_wheel_waits)
                for (size_t i = 0; i < count && !wheel_held; ++i) wheel_held = raws[i].type_ == shared::InputEventType::MouseWheel && g_wheel_waits(raws[i]);
            if (wheels && !wheel_held && !getPointerCapture()) {
                for (size_t i = 0; i < count; ++i) (void)root_element->handleEvent(raws[i]);
            } else {
                held.push_back(std::move(got));
            }
        }
        const bool scrolled = handles && stepScrollers();
        const bool shows = g_on_breathe && !g_window_hidden && g_on_breathe();
        if (scrolled || shows) present(root);
    };

    // However the loop is left from here on, the app hears that it's ending, once.
    struct Ending { ~Ending() { if (auto cb = std::exchange(g_ending_cb, nullptr)) cb(); } } ending;
    if (g_ending_cb) {
        // (Only a flag and a byte to wake the loop: all a signal's handler may do.)
        const auto asked = [](int) { g_asked_to_end.store(true); if (g_wake_pipe[1] >= 0) { const char one = 1; (void)::write(g_wake_pipe[1], &one, 1); } };
        std::signal(SIGTERM, asked);
        std::signal(SIGHUP, asked);
    }

    // --- Main Application Loop ---
    while (true) {
        AppSettings::tick();
        if (g_asked_to_end.load()) {   // the system asks it to end: as if its window had been closed
            AppSettings::flush();
            LOG_INFO("Asked to end by a signal: exiting.");
            return 0;
        }
        if (g_close_window) {   // closeWindow(): the window goes, then the app
            AppSettings::flush();
            shared::RenderMessage bye{};
            bye.surface_id_ = my_surface_id;
            bye.status_ = shared::RenderMessageStatus::SurfaceClosed;
            (void)shared_socket->sendMessage({reinterpret_cast<const uint8_t*>(&bye), sizeof(bye)});
            LOG_INFO("Window closed by the app — exiting.");
            return 0;
        }
        if (drew && !*theme_applied && theme_retries_left > 0 && ++theme_retry_frames >= 6) {
            theme_retry_frames = 0;
            --theme_retries_left;
            query_theme();
        }
        if (drew && !*locale_applied && locale_retries_left > 0 && ++locale_retry_frames >= 6) {
            locale_retry_frames = 0;
            --locale_retries_left;
            query_locale();
        }
        // Block until the compositor sends something (input/broadcast) or a
        // timeout fires, instead of busy-rendering at a fixed 60 FPS. This wakes
        // immediately on input (low latency), runs at 60 FPS while an animation
        // is active, and otherwise idles at ~10 FPS — so a static desktop no
        // longer re-renders and re-sends a full FrameReady 60x/second for no
        // visual change.
        bool only_woken = false;   // nothing but wakeIn's time having come
        bool only_messages = false;   // nothing but the compositor having something to say, before any time has come
        {
            const bool calm = (!is_shell || g_may_rest) && !g_draw_needed && std::chrono::steady_clock::now() - last_change > kCalmAfter;
            // (The sign-in or lock screen, told that the display is dark: nothing moves for anyone.)
            const bool dark = is_shell && (g_window_hidden || g_unseen);
            int timeout_ms = dark ? kUnseenFrameMs : ticker.hasActiveAnimations() ? kActiveFrameMs : g_unseen ? kUnseenFrameMs : calm ? kCalmFrameMs : kIdleFrameMs;
            for (const auto& at : {g_wake_at, g_frame_at}) {
                if (!at) continue;
                const auto left = std::chrono::duration_cast<std::chrono::microseconds>(*at - std::chrono::steady_clock::now()).count();
                timeout_ms = static_cast<int>(std::min<int64_t>(timeout_ms, std::max<int64_t>(0, (left + 999) / 1000)));
            }
            bool posted_pending;
            { std::lock_guard<std::mutex> lk(g_post_mu); posted_pending = !g_posted.empty(); }
            if (posted_pending || !held.empty()) timeout_ms = 0;
            // (Room for the rest of a message the kernel took part of wakes it too.)
            const short wanted = static_cast<short>(POLLIN | (shared_socket->hasUnsent() ? POLLOUT : 0));
            struct pollfd pfd[2] = {{shared_socket->fd(), wanted, 0}, {g_wake_pipe[0], POLLIN, 0}};
            (void)::poll(pfd, g_wake_pipe[0] >= 0 ? 2 : 1, timeout_ms);
            (void)shared_socket->flushUnsent();
            bool due = false;
            for (auto* at : {&g_wake_at, &g_frame_at})
                if (*at && std::chrono::steady_clock::now() >= **at) due = true, at->reset();
            only_woken = due && !posted_pending && held.empty() && !(pfd[0].revents & POLLIN) && !ticker.hasActiveAnimations() &&
                         !(g_wake_pipe[0] >= 0 && (pfd[1].revents & POLLIN));
            only_messages = !due && !posted_pending && held.empty() && (pfd[0].revents & POLLIN) &&
                            !(g_wake_pipe[0] >= 0 && (pfd[1].revents & POLLIN));
            if (g_wake_pipe[0] >= 0 && (pfd[1].revents & POLLIN)) {
                char buf[64];
                while (::read(g_wake_pipe[0], buf, sizeof(buf)) > 0) {}
            }
        }

        auto frame_start = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(frame_start - last_time).count();
        const auto time_before = last_time;
        last_time = frame_start;

        int new_w = window_w, new_h = window_h;   // what the compositor says the window is now
        float new_scale = renderer.scale();       // and at what scale
        // Drain all pending IPC messages
        int messages = 0, releases = 0;   // (only releases: nothing to draw for)
        while (true) {
            auto msg_res = held.empty() ? shared_socket->receiveMessage() : std::move(held.front());
            if (!held.empty()) held.pop_front();
            if (msg_res) {
                ++messages;
                auto& data = msg_res.value().first;
                // Intercept DnD messages before the generic XBus handler so they
                // don't consume a broadcast slot that apps may have set.
                if (data.size() >= sizeof(shared::XBusMessage)) {
                    const auto* xm =
                        reinterpret_cast<const shared::XBusMessage*>(data.data());
                    if (xm->magic_ == shared::XBUS_MAGIC &&
                        std::strcmp(xm->service_name_, "com.freebsdx.DnD") == 0) {
                        handleDnDMessage(*xm, std::move(msg_res.value().second));
                        continue;
                    }
                    // The accessibility preferences: text size and reduce motion,
                    // taken up from the next frame on.
                    if (xm->magic_ == shared::XBUS_MAGIC &&
                        std::strcmp(xm->service_name_, "com.freebsdx.Accessibility") == 0 &&
                        xm->opcode_ == static_cast<uint32_t>(shared::AccessibilityOpcode::Preferences)) {
                        shared::AccessibilityPreferences p{};
                        std::memcpy(&p, xm->payload_, sizeof(p));
                        prefs::g_text_scale = textScaleFor(p.text_size_);
                        prefs::g_reduce_motion = p.reduce_motion_ != 0;
                        XApplication::requestFrame();
                        continue;
                    }
                    // The desktop's popups: something else took the keyboard, so they close
                    // (drawn over the windows, they'd stay over the one now used) (#39). A question
                    // isn't lifted over them any more, and waits on the desktop.
                    if (xm->magic_ == shared::XBUS_MAGIC && is_shell && shell_surface_id == shared::kDesktopSurfaceId &&
                        std::strcmp(xm->service_name_, "com.freebsdx.Shell") == 0 &&
                        xm->opcode_ == static_cast<uint32_t>(shared::ShellOpcode::DesktopLift)) {
                        OverlayManager::instance().dismissPassing();
                        requestFrame();
                        continue;
                    }
                    if (xm->magic_ == shared::XBUS_MAGIC && !is_shell &&
                        std::strcmp(xm->service_name_, "com.freebsdx.Shell") == 0 &&
                        xm->opcode_ == static_cast<uint32_t>(shared::ShellOpcode::FullscreenChanged)) {
                        shared::FullscreenRequest r{};
                        std::memcpy(&r, xm->payload_, sizeof(r));
                        if (r.surface_id_ == my_surface_id && std::exchange(g_fullscreen, r.on_ != 0) != (r.on_ != 0) && g_fullscreen_cb)
                            g_fullscreen_cb(g_fullscreen);
                        requestFrame();
                        continue;
                    }
                    if (xm->magic_ == shared::XBUS_MAGIC && !is_shell &&
                        std::strcmp(xm->service_name_, "com.freebsdx.Shell") == 0 &&
                        xm->opcode_ == static_cast<uint32_t>(shared::ShellOpcode::PointerHeld)) {
                        shared::FullscreenRequest r{};
                        std::memcpy(&r, xm->payload_, sizeof(r));
                        if (r.surface_id_ == my_surface_id) {
                            g_pointer_held = r.on_ != 0;
                            if (g_pointer_held_cb) g_pointer_held_cb(g_pointer_held);
                        }
                        requestFrame();
                        continue;
                    }
                    if (xm->magic_ == shared::XBUS_MAGIC && !is_shell &&
                        std::strcmp(xm->service_name_, "com.freebsdx.Shell") == 0 &&
                        xm->opcode_ == static_cast<uint32_t>(shared::ShellOpcode::OpenHere)) {
                        shared::OpenHere o{};
                        std::memcpy(&o, xm->payload_, sizeof(o));
                        const std::string what(o.what_, ::strnlen(o.what_, sizeof(o.what_)));
                        if (g_open_cb) g_open_cb(what);
                        else g_to_open = what;
                        requestFrame();
                        continue;
                    }
                    // (The app may want to know as well: its broadcast goes on.)
                    if (xm->magic_ == shared::XBUS_MAGIC && std::strcmp(xm->service_name_, "com.freebsdx.Timezone") == 0 &&
                        xm->opcode_ == static_cast<uint32_t>(shared::TimezoneOpcode::TZChanged)) {
                        followClock(*xm);
                        requestFrame();
                    }
                    // LocaleChanged: repoint the Translator. Strings made afterwards
                    // are in the new language; an app's widgets keep theirs until it
                    // opens again. The shell, whose words are all made as it starts,
                    // ends to be started again in it (kShellExitForLanguage).
                    if (xm->magic_ == shared::XBUS_MAGIC &&
                        std::strcmp(xm->service_name_, "com.freebsdx.Locale") == 0 &&
                        xm->opcode_ == static_cast<uint32_t>(shared::LocaleOpcode::LocaleChanged)) {
                        shared::LocaleState ls{};
                        std::memcpy(&ls, xm->payload_, sizeof(ls));
                        ls.locale_[sizeof(ls.locale_) - 1] = '\0';
                        const std::string was = Translator::global().language();
                        Translator::global().setLocale(ls.locale_);
                        if (is_shell && shell_surface_id == shared::kShellSurfaceId &&
                            Translator::global().language() != was) {
                            LOG_INFO("The desktop's language is now {}: starting again in it", ls.locale_);
                            AppSettings::flush();
                            return shared::kShellExitForLanguage;
                        }
                        continue;
                    }
                }
                // The compositor closed our window (title-bar close, Super+Q,
                // Screen Time's "Close app"): the app ends. Before, the message
                // was dropped and the process lived on with no window.
                if (data.size() == sizeof(shared::RenderMessage)) {
                    const auto* rm = reinterpret_cast<const shared::RenderMessage*>(data.data());
                    if (rm->status_ == shared::RenderMessageStatus::SurfaceClosed &&
                        rm->surface_id_ == my_surface_id && !is_shell) {
                        LOG_INFO("Window closed — exiting.");
                        AppSettings::flush();
                        return 0;
                    }
                    // Asked to close (we said kAsksToClose): "got it" at once, so the
                    // compositor knows we're not hanging, then the app decides.
                    if (rm->status_ == shared::RenderMessageStatus::CloseRequested &&
                        rm->surface_id_ == my_surface_id && !is_shell) {
                        shared::RenderMessage got{};
                        got.surface_id_ = my_surface_id;
                        got.status_ = shared::RenderMessageStatus::CloseRequested;
                        (void)shared_socket->sendMessage({reinterpret_cast<const uint8_t*>(&got), sizeof(got)});
                        if (g_tab_close_cb) {
                            g_tab_close_cb(rm->stride_ == 1);
                            requestFrame();
                            continue;
                        }
                        // (Asked again while its question is there: that one's still to be
                        // answered, and another on top would ask the same.)
                        if (!g_close_request_cb) g_close_window = true;
                        else if (!Dialog::isOpen()) g_close_request_cb();
                        requestFrame();
                        continue;
                    }
                    if (takeRelease(data)) {
                        ++releases;
                        continue;
                    }
                    if (rm->status_ == shared::RenderMessageStatus::InFront && rm->surface_id_ == my_surface_id) {
                        g_in_front = rm->width_ != 0;
                        continue;
                    }
                    if (rm->status_ == shared::RenderMessageStatus::Visibility && rm->surface_id_ == my_surface_id) {
                        // (Only an app that asked to be told stops drawing: others may do
                        // more as they draw, a player its next song.)
                        g_window_hidden = g_shown_cb && rm->width_ == 0;
                        g_unseen = !g_shown_cb && rm->width_ == 0;
                        if (g_shown_cb) g_shown_cb(!g_window_hidden);
                        requestFrame();   // (shown: drawn as it is now)
                        continue;
                    }
                    if (rm->status_ == shared::RenderMessageStatus::ConfigureRequest) {
                        // With the display's scale (kScales): it changed. The shell, which
                        // doesn't resize otherwise, takes the screen's new logical size.
                        const bool with_scale = scaled && static_cast<uint32_t>(rm->geom_x_) == shared::kScales;
                        if ((resizes || with_scale) && rm->surface_id_ == my_surface_id && rm->width_ >= 64 && rm->height_ >= 64 &&
                            rm->width_ <= 16384 && rm->height_ <= 16384) {
                            new_w = static_cast<int>(rm->width_);
                            new_h = static_cast<int>(rm->height_);
                        }
                        if (with_scale && rm->surface_id_ == my_surface_id && std::isfinite(rm->damage_x_) &&
                            rm->damage_x_ >= 0.5f && rm->damage_x_ <= 4.0f)
                            new_scale = rm->damage_x_;
                        continue;
                    }
                }
                if (!g_xbus->HandleIncoming(data, &msg_res.value().second)) {
                    // The unframed SOCK_STREAM transport can coalesce several
                    // InputMessages into one recvmsg — a single key produces a
                    // press *and* a release, written back-to-back, and fast
                    // typing bunches more still. Dispatch every whole message in
                    // the buffer, not just the lone-message case; otherwise
                    // coalesced keystrokes are silently dropped (this is why the
                    // login greeter, which receives raw input, couldn't type).
                    if (data.size() >= sizeof(shared::InputMessage) &&
                        data.size() % sizeof(shared::InputMessage) == 0) {
                      const size_t input_count =
                          data.size() / sizeof(shared::InputMessage);
                      const auto* raws =
                          reinterpret_cast<const shared::InputMessage*>(data.data());
                      for (size_t input_i = 0; input_i < input_count; ++input_i) {
                        shared::InputMessage input_msg = raws[input_i];
                        if (input_msg.type_ == shared::InputEventType::PointerMotion) {
                            if (g_pointer_held && g_pointer_moved_cb)
                                g_pointer_moved_cb(static_cast<float>(input_msg.value_a_), static_cast<float>(input_msg.value_b_));
                            continue;
                        }

                        // Actions addressed to the app rather than a widget (the
                        // shell's Super+Space search, Super+C dashboard…): hand them
                        // to the app's broadcast handler as an InputMessage payload
                        // with no service name — the widgets never use them, and
                        // the shell's handler reads them from a broadcast payload.
                        {
                            using T = shared::InputEventType;
                            const T t = input_msg.type_;
                            const bool for_widgets =
                                t == T::MouseMove || t == T::MouseButton || t == T::MouseWheel ||
                                t == T::KeyPress || t == T::ThemeChanged ||
                                t == T::TouchDown || t == T::TouchMove || t == T::TouchUp ||
                                t == T::StylusDown || t == T::StylusMove || t == T::StylusUp ||
                                t == T::StylusProximity || t == T::GesturePinchBegin ||
                                t == T::GesturePinchUpdate || t == T::GesturePinchEnd ||
                                t == T::ImePreedit || t == T::ImeCommit || t == T::ImeQuery ||
                                t == T::GamepadButton || t == T::GamepadAxis;
                            if (!for_widgets) {
                                shared::XBusMessage action{};
                                action.magic_ = shared::XBUS_MAGIC;
                                std::memcpy(action.payload_, &input_msg, sizeof(input_msg));
                                g_xbus->deliverBroadcast(action);
                                continue;
                            }
                        }

                        // The compositor delivers surface-local absolute coordinates
                        // for mouse motion (it used to send relative deltas that the
                        // client accumulated, which drifted for off-centre windows and
                        // only tracked the focused surface). Clamp into the window and
                        // record as the current cursor position.
                        static int32_t real_x = 0, real_y = 0;   // where it is, in the window or not
                        if (input_msg.type_ == shared::InputEventType::MouseMove) {
                            real_x = input_msg.value_a_;
                            real_y = input_msg.value_b_;
                            cursor_x = std::clamp(static_cast<float>(input_msg.value_a_),
                                                  0.0f, static_cast<float>(window_w));
                            cursor_y = std::clamp(static_cast<float>(input_msg.value_b_),
                                                  0.0f, static_cast<float>(window_h));
                            input_msg.value_a_ = g_capture_beyond ? real_x : static_cast<int32_t>(cursor_x);
                            input_msg.value_b_ = g_capture_beyond ? real_y : static_cast<int32_t>(cursor_y);
                            g_cursor_x = cursor_x; g_cursor_y = cursor_y;
                        } else if (input_msg.type_ == shared::InputEventType::MouseButton) {
                            if (input_msg.value_b_ != 0) pressedAt(root_element->getRenderNode(), {cursor_x, cursor_y});
                            // Preserve the raw button state (1=down, 0=up) in
                            // char_value_ before overwriting value_a_/value_b_ with
                            // the cursor position for elements' bounds checks.
                            input_msg.char_value_ = input_msg.value_b_;
                            // value_a_ still holds the button code (272=left/273=
                            // right/274=middle) from the compositor — pack it into
                            // modifiers_'s high bits so widgets can read it, keeping
                            // keyboard mods in the low bits (Ctrl+click still works).
                            input_msg.modifiers_ = (input_msg.modifiers_ & 0x0000FFFFu) |
                                (static_cast<uint32_t>(input_msg.value_a_) << 16);
                            input_msg.value_a_ = g_capture_beyond ? real_x : static_cast<int32_t>(cursor_x);
                            input_msg.value_b_ = g_capture_beyond ? real_y : static_cast<int32_t>(cursor_y);
                        }

                        if (input_msg.type_ == shared::InputEventType::ThemeChanged) {
                            ThemeManager::getInstance().setDarkMode(input_msg.value_a_ != 0);
                            ThemeManager::getInstance().setAccentIndex(input_msg.value_b_);
                            root_element->onThemeChanged(ThemeManager::getInstance().getCurrentTheme());
                        } else if (
                            // Touch and stylus events carry absolute coordinates —
                            // skip the cursor accumulation step and deliver directly.
                            input_msg.type_ == shared::InputEventType::TouchDown   ||
                            input_msg.type_ == shared::InputEventType::TouchMove   ||
                            input_msg.type_ == shared::InputEventType::TouchUp     ||
                            input_msg.type_ == shared::InputEventType::StylusDown  ||
                            input_msg.type_ == shared::InputEventType::StylusMove  ||
                            input_msg.type_ == shared::InputEventType::StylusUp    ||
                            input_msg.type_ == shared::InputEventType::StylusProximity ||
                            input_msg.type_ == shared::InputEventType::GesturePinchBegin  ||
                            input_msg.type_ == shared::InputEventType::GesturePinchUpdate ||
                            input_msg.type_ == shared::InputEventType::GesturePinchEnd) {
                            // Slot-0 touch: mirror the absolute position to the cursor so
                            // widgets that only check cursor_x/cursor_y stay accurate.
                            if ((input_msg.type_ == shared::InputEventType::TouchDown ||
                                 input_msg.type_ == shared::InputEventType::TouchMove) &&
                                 input_msg.modifiers_ == 0) {
                                cursor_x = static_cast<float>(input_msg.value_a_);
                                cursor_y = static_cast<float>(input_msg.value_b_);
                                g_cursor_x = cursor_x; g_cursor_y = cursor_y;
                            }
                            if (input_msg.type_ == shared::InputEventType::TouchDown ||
                                input_msg.type_ == shared::InputEventType::TouchMove ||
                                input_msg.type_ == shared::InputEventType::TouchUp) {
                                touch_router.handle(input_msg, std::chrono::duration<double, std::milli>(
                                    std::chrono::steady_clock::now().time_since_epoch()).count());
                            } else {
                                (void)root_element->handleEvent(input_msg);
                            }
                        } else if (input_msg.type_ == shared::InputEventType::GamepadButton ||
                                   input_msg.type_ == shared::InputEventType::GamepadAxis) {
                            if (g_gamepad_cb) {
                                GamepadEvent ge{
                                    .is_axis        = (input_msg.type_ == shared::InputEventType::GamepadAxis),
                                    .code           = static_cast<uint32_t>(input_msg.value_a_),
                                    .value          = input_msg.value_b_,
                                    .controller_idx = input_msg.modifiers_,
                                };
                                g_gamepad_cb(ge);
                            }
                        } else if (input_msg.type_ == shared::InputEventType::MouseMove ||
                                   input_msg.type_ == shared::InputEventType::MouseButton ||
                                   input_msg.type_ == shared::InputEventType::MouseWheel) {
                            // Mouse events route by position (hit-testing from the
                            // root), independent of keyboard focus — except while an
                            // element holds a pointer capture (a drag), when they go
                            // straight to it so the drag continues off-bounds.
                            struct Press {
                                ~Press() { XBusClient::inPress(false); }
                            } press_done;
                            XBusClient::inPress(input_msg.type_ == shared::InputEventType::MouseButton);
                            if (auto capture = getPointerCapture()) {
                                (void)capture->handleEvent(input_msg);
                                // Auto-release on button-up (after the element sees it).
                                if (input_msg.type_ == shared::InputEventType::MouseButton &&
                                    input_msg.char_value_ == 0) {
                                    releasePointer();
                                }
                            } else {
                                (void)root_element->handleEvent(input_msg);
                            }
                        } else {
                            routeKey(input_msg, root_element);
                        }

                        // Hover feedback: resolve the cursor shape for the widget
                        // under the pointer and ask the compositor to show it when
                        // it changes. Uses the previous frame's layout, which is a
                        // frame stale at worst.
                        // A move to -1,-1: the pointer left this window (the compositor says
                        // so): nothing here is under it.
                        const bool pointer_gone = input_msg.type_ == shared::InputEventType::MouseMove &&
                                                  input_msg.value_a_ < 0 && input_msg.value_b_ < 0;
                        if (input_msg.type_ == shared::InputEventType::MouseMove)
                            hoverAt(root_element->getRenderNode(), pointer_gone, {cursor_x, cursor_y});
                        if (input_msg.type_ == shared::InputEventType::MouseMove) {
                            pointer_here = !pointer_gone;
                            if (pointer_here) tell_cursor_shape(root_element->getRenderNode());
                        }
                      }
                    }
                }
            } else {
                if (msg_res.error() == std::errc::resource_unavailable_try_again ||
                    msg_res.error().value() == EAGAIN || msg_res.error().value() == EWOULDBLOCK) {
                    break; // No more messages for now
                }
                LOG_ERROR("Display Server disconnected. Reason: {}", msg_res.error().message());
                return 0;
            }
        }

        // A frame that was asked for (requestFrame) comes at its time, not sooner. Each frame
        // drawn makes the compositor give a buffer back, which wakes this loop at once: a
        // pass for that alone ran the app's onFrame, which asked for the next frame, which
        // was drawn there and then, and brought the next buffer back. A canvas that moves
        // drew some 250 times a second that way. Such a pass goes back to waiting.
        if (only_messages && messages > 0 && messages == releases && g_frame_at && new_w == window_w && new_h == window_h &&
            new_scale == renderer.scale() && !ticker.hasActiveAnimations() && !g_window_hidden &&
            std::getenv("FBX_NO_QUIET_SKIP") == nullptr) {
            last_time = time_before;   // (the time that passed is the next pass's)
            continue;
        }

        // FBX_LOOP_TIMING=<ms>: a pass that takes longer says where the time went (what
        // keeps typed keys waiting).
        static const double timing_ms = [] { const char* e = std::getenv("FBX_LOOP_TIMING"); return e ? std::atof(e) : 0.0; }();
        using Clock = std::chrono::steady_clock;
        const auto since = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        const Clock::time_point t_input = Clock::now();
        // What the messages had asked for is drawn in this pass: no other one for it 16 ms on.
        // (What wants one after this, as an animation does, asks again below.)
        g_frame_at.reset();
        Clock::time_point t_posted = t_input, t_frame = t_input, t_layout = t_input;
        const auto report = [&](const char* how) {
            if (timing_ms <= 0) return;
            const Clock::time_point end = Clock::now();
            if (since(frame_start, end) < timing_ms) return;
            timespec wall{};
            clock_gettime(CLOCK_REALTIME, &wall);
            std::fprintf(stderr, "[loop-timing] at %.3f %.1f ms (%s): input %.1f (%d messages), posted %.1f, frame %.1f, layout %.1f, draw %.1f\n",
                         static_cast<double>(wall.tv_sec % 100000) + wall.tv_nsec / 1e9, since(frame_start, end), how, since(frame_start, t_input), messages, since(t_input, t_posted),
                         since(t_posted, t_frame), since(t_frame, t_layout), since(t_layout, end));
        };
        const bool resized = new_w != window_w || new_h != window_h || new_scale != renderer.scale();
        if (resized) {
            if (renderer.resize(new_w, new_h, new_scale)) {
                window_w = new_w;
                window_h = new_h;
                g_window_w = window_w;
                g_window_h = window_h;
                cursor_x = std::min(cursor_x, static_cast<float>(window_w));
                cursor_y = std::min(cursor_y, static_cast<float>(window_h));
                if (g_resize_cb) g_resize_cb(window_w, window_h);
                g_frame_wanted = true;
            } else {
                LOG_ERROR("No buffers for a {}x{} window: it stays {}x{}", new_w, new_h, window_w, window_h);
            }
        }

        ticker.tick(dt);

        {   // work posted from other threads runs here, on the UI thread
            std::vector<std::function<void()>> posted;
            { std::lock_guard<std::mutex> lk(g_post_mu); posted.swap(g_posted); }
            for (auto& fn : posted) if (fn) fn();
        }
        t_posted = Clock::now();
        if (g_frame_cb) g_frame_cb();   // before this frame's sync and layout
        t_frame = t_layout = Clock::now();
        const bool wanted = std::exchange(g_frame_wanted, false);
        if (g_window_hidden) {   // no one sees it: nothing laid out or drawn
            if (wanted) g_frame_wanted = false;
            drew = false;
            report("hidden");
            continue;
        }
        // (Nor, for an app that says when it must draw, for what changes nothing drawn: the
        // compositor giving a buffer back, which each frame drawn brings, or the idle tick.
        // Drawn for those, the Browser drew its page some 200 times a second, each frame
        // waking it for the next.)
        static const bool always = std::getenv("FBX_NO_QUIET_SKIP") != nullptr;   // (drawn for those, as before)
        const bool quiet = only_woken || (!always && !resized && messages == releases && !ticker.hasActiveAnimations());
        if (quiet && !wanted && g_draw_needed && !g_draw_needed() &&
            std::chrono::steady_clock::now() - last_draw < std::chrono::milliseconds(kIdleFrameMs)) {
            drew = false;
            report("not drawn");
            continue;
        }
        drew = true;
        last_draw = std::chrono::steady_clock::now();
        Constraints c{0, (float)window_w, 0, (float)window_h};
        auto root_node = root_element->getRenderNode();
        g_root_node = root_node;
        (void)XApplication::stepScrollers();                     // (by the time gone by: a view that steps itself too goes no further)
        root_element->syncState();
        (void)root_node->layout(c);
        followPlace(*root_node);
        t_layout = Clock::now();

        {
            static const bool audit = [] { const char* e = std::getenv("FBX_LAYOUT_AUDIT"); return e && (*e == '1' || *e == '2'); }();
            static int audit_frame = 0;
            if (audit && ++audit_frame == 3) auditLayout(*root_node, static_cast<float>(window_w), static_cast<float>(window_h));
            if (g_ui_dump_requested.exchange(false)) dumpUiText(*root_node);
        }

        // The desktop shell: tell the compositor where its open popups are, so
        // a click on one that sits over an app window reaches the shell. Popups
        // are the visible layers of the shell's root stack (the overlay host's
        // child 0) that paint a background and aren't full-screen (the
        // desktop/taskbar layer is), plus xkit's own overlays (menus, dialogs).
        if (is_shell && shell_surface_id == 999 && g_xbus) {
            shared::ShellInputRegion region{};
            const float screen_area = static_cast<float>(window_w) * static_cast<float>(window_h);
            // A layer that paints nothing itself (a popup placed by a transparent wrapper, or
            // the full-screen desktop layer) is looked into, a few levels down: since the
            // desktop's icons (#39) take presses where the shell has nothing, what the shell
            // shows must all be in its region, not only what sits over a window.
            std::function<void(const RenderNode&, bool, int)> add = [&](const RenderNode& n, bool needs_background, int depth) {
                if (region.count_ >= std::size(region.rects_) || !n.isVisible()) return;
                Size sz = n.getSize();
                if (sz.width_ <= 0 || sz.height_ <= 0) return;
                const bool whole = sz.width_ * sz.height_ >= 0.9f * screen_area;
                if ((needs_background && !n.paintsBackground() && !n.takesPointer()) || (whole && !n.takesPointer())) {
                    if (needs_background && depth > 0)
                        for (const auto& child : n.children()) add(*child, true, depth - 1);
                    return;
                }
                Offset o = n.getAbsoluteOffset();
                region.rects_[region.count_++] = {
                    static_cast<int16_t>(o.x_), static_cast<int16_t>(o.y_),
                    static_cast<int16_t>(sz.width_), static_cast<int16_t>(sz.height_)};
            };
            const auto& host_children = root_node->children();
            if (!host_children.empty())
                for (const auto& layer : host_children[0]->children()) add(*layer, true, 4);
            for (size_t i = 1; i < host_children.size(); ++i) add(*host_children[i], false, 0);
            static shared::ShellInputRegion sent_region{};
            static bool sent_once = false;
            if (!sent_once || std::memcmp(&region, &sent_region, sizeof(region)) != 0) {
                sent_region = region;
                sent_once = true;
                g_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(shared::ShellOpcode::SetInputRegion),
                             {reinterpret_cast<const uint8_t*>(&region), sizeof(region)}, nullptr);
            }
        }

        // The desktop's icons (#39): its popups (menus, cards, toasts: xkit's overlays) are
        // drawn again over the app windows, and take the pointer there.
        if (is_shell && shell_surface_id == shared::kDesktopSurfaceId && g_xbus) {
            shared::ShellInputRegion lift{};
            const auto& host_children = root_node->children();
            for (size_t i = 1; i < host_children.size() && lift.count_ < 8; ++i) {
                const RenderNode& n = *host_children[i];
                const Size sz = n.getSize();
                if (!n.isVisible() || sz.width_ <= 0 || sz.height_ <= 0) continue;
                const Offset o = n.getAbsoluteOffset();
                lift.rects_[lift.count_++] = {static_cast<int16_t>(o.x_), static_cast<int16_t>(o.y_),
                                              static_cast<int16_t>(std::ceil(sz.width_)), static_cast<int16_t>(std::ceil(sz.height_))};
            }
            static shared::ShellInputRegion sent_lift{};
            if (std::memcmp(&lift, &sent_lift, sizeof(lift)) != 0) {
                sent_lift = lift;
                g_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(shared::ShellOpcode::DesktopLift),
                             {reinterpret_cast<const uint8_t*>(&lift), sizeof(lift)}, nullptr);
            }
        }

        if (g_title_buttons > 0.0f) {
            tellTitleBar(*shared_socket, *root_node, static_cast<float>(window_w));
            tellBarTabs(*shared_socket);
        }

        present(root_node);
        // What's under a pointer that's still may be another thing now: a list scrolled, a
        // page moved. (Asked after a move only, the hand of a link that had gone stayed.)
        if (pointer_here) tell_cursor_shape(root_node);
        report("drawn");

        // Pacing is handled by the poll() at the top of the loop — no fixed
        // trailing sleep, so input is serviced as soon as it arrives.
    }

    return 0;
}

void XApplication::setFullscreen(bool on) noexcept {
    if (!g_xbus) return;
    const shared::FullscreenRequest r{g_surface_id, on ? 1u : 0u};
    g_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(shared::ShellOpcode::Fullscreen),
                 {reinterpret_cast<const uint8_t*>(&r), sizeof(r)}, nullptr);
}
bool XApplication::isFullscreen() noexcept { return g_fullscreen; }
void XApplication::setOnOpen(std::function<void(const std::string&)> cb) noexcept {
    g_open_cb = std::move(cb);
    if (g_open_cb && !g_to_open.empty()) post([what = std::exchange(g_to_open, {})] { if (g_open_cb) g_open_cb(what); });
}
void XApplication::setOnFullscreen(std::function<void(bool)> cb) noexcept { g_fullscreen_cb = std::move(cb); }
void XApplication::holdPointer(bool on) noexcept {
    if (!g_xbus) return;
    const shared::FullscreenRequest r{g_surface_id, on ? 1u : 0u};
    g_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(shared::ShellOpcode::PointerHold),
                 {reinterpret_cast<const uint8_t*>(&r), sizeof(r)}, nullptr);
}
bool XApplication::isPointerHeld() noexcept { return g_pointer_held; }
void XApplication::setOnPointerHeld(std::function<void(bool)> held, std::function<void(float, float)> moved) noexcept {
    g_pointer_held_cb = std::move(held);
    g_pointer_moved_cb = std::move(moved);
}

void XApplication::startDrag(const std::string& mime_type,
                              const std::string& data) noexcept {
    if (!g_xbus || g_dnd_source_active) return;
    // Cut short, it would name something else.
    if (data.size() > shared::kMostDragged) {
        LOG_WARN("DnD: {} bytes are too many to drag", data.size());
        return;
    }
    const bool in_parts = data.size() >= sizeof(shared::DnDStartRequest::data_);
    if (in_parts)
        shared::eachPart(data, [](const shared::DnDPart& p) {
            g_xbus->Call("com.freebsdx.DnD", static_cast<uint32_t>(shared::DnDOpcode::Part), {reinterpret_cast<const uint8_t*>(&p), sizeof(p)}, nullptr);
        });
    shared::DnDStartRequest req{};
    req.surface_id_ = g_surface_id;
    std::strncpy(req.mime_type_, mime_type.c_str(), sizeof(req.mime_type_) - 1);
    if (!in_parts) std::strncpy(req.data_, data.c_str(), sizeof(req.data_) - 1);
    g_xbus->Call("com.freebsdx.DnD",
                 static_cast<uint32_t>(shared::DnDOpcode::StartDrag),
                 {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                 nullptr);
    g_dnd_source_active = true;
    LOG_INFO("DnD drag started: mime={} data={}", mime_type, data);
}

void XApplication::setOnDrop(
    const std::string& mime_type,
    std::function<void(float, float, const std::string&)> cb) noexcept {
    g_drop_mime = mime_type;
    g_drop_cb   = std::move(cb);
}

void XApplication::setOnShortcut(
    std::function<bool(const shared::InputMessage&)> cb) noexcept {
    g_shortcut_cb = std::move(cb);
}

void XApplication::setOnKey(std::function<bool(int, bool, uint32_t)> cb) noexcept {
    g_key_cb = std::move(cb);
}
void XApplication::setOnEscape(std::function<bool()> cb) noexcept { g_escape_cb = std::move(cb); }

void XApplication::setOnEnding(std::function<void()> cb) noexcept { g_ending_cb = std::move(cb); }

void XApplication::setOnCloseRequest(std::function<void()> cb) noexcept {
    g_close_request_cb = std::move(cb);
}

void XApplication::setOnTabClose(std::function<void(bool)> cb) noexcept { g_tab_close_cb = std::move(cb); }

void XApplication::tellTabClosing(shared::TabClosing what, bool window) noexcept {
    const auto socket = g_window_socket.lock();
    if (!socket) return;
    shared::RenderMessage m{};
    m.surface_id_ = g_surface_id;
    m.status_ = shared::RenderMessageStatus::CloseRequested;
    m.stride_ = static_cast<uint32_t>(what);
    m.width_ = window ? 1u : 0u;
    (void)socket->sendMessage({reinterpret_cast<const uint8_t*>(&m), sizeof(m)});
}

void XApplication::setTitleBar(float height) noexcept {
    g_title_bar = std::clamp(std::round(height), static_cast<float>(shared::kBarMin), static_cast<float>(shared::kBarMax));
}

float XApplication::titleButtonsWidth() noexcept { return g_title_buttons; }

void XApplication::setTitleBarTabs(std::vector<BarTab> tabs) noexcept { g_bar_tabs = std::move(tabs); }

void XApplication::closeWindow() noexcept {
    g_close_window = true;
    requestFrame();   // (wakes the loop)
}

void XApplication::setBadge(uint32_t count) noexcept {
    static uint32_t said = 0;
    if (!g_xbus || g_surface_id == 0 || count == said) return;
    said = count;
    shared::WindowBadgeRequest req{};
    req.surface_id_ = g_surface_id;
    req.count_ = count;
    g_xbus->Call("com.freebsdx.Window", static_cast<uint32_t>(shared::WindowOpcode::SetBadge),
                 {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
}

void XApplication::setTitle(const std::string& title) noexcept {
    if (!g_xbus || g_surface_id == 0) return;
    shared::WindowTitleRequest req{};
    req.surface_id_ = g_surface_id;
    shared::personal::put(req.title_, title);
    g_xbus->Call("com.freebsdx.Window",
                 static_cast<uint32_t>(shared::WindowOpcode::SetTitle),
                 {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                 nullptr);
}

} // namespace fbx::xkit
