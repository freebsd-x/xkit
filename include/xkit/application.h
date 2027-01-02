#pragma once

#include "xkit/widget.h"
#include "xkit/xbus_client.h"
#include <memory>
#include <string>
#include <functional>

namespace fbx::xkit {

class XApplication {
public:
    using InitCallback = std::function<void(XBusClient&)>;

    // Bootstraps the application, connects to the compositor, and enters the event loop.
    // If 'sandboxed' is true, drops into Capsicum capability mode after connecting.
    // If 'is_shell' is true, registers as a shell overlay in the compositor.
    // If 'transparent_bg' is true, the surface is cleared to transparent instead of
    // the opaque window background — the desktop shell uses this so its empty desktop
    // area lets app windows (stacked below it) show through, while its panels/overlays
    // stay opaque. Left false for apps and the greeter (opaque backgrounds).
    // shell_surface_id: the surface id used when is_shell is true. Defaults to the
    // desktop shell id (999). The lock screen passes a distinct id (998) so it
    // doesn't collide with the still-running desktop's surface state.
    static int Run(std::shared_ptr<Widget> rootWidget, const std::string& socket_path = "/tmp/freebsdx.sock", bool sandboxed = false, bool is_shell = false, InitCallback on_init = nullptr, bool transparent_bg = false, uint32_t shell_surface_id = 999) noexcept;

    // The desktop shell calls this (in on_init, once it has what it needs from
    // outside the sandbox) to be sandboxed like the apps; other shell surfaces
    // stay as they are.
    static void sandboxShell() noexcept;

    static void requestFocus(std::shared_ptr<Element> element) noexcept;
    static std::shared_ptr<Element> getFocusedElement() noexcept;

    // ── Pointer capture ────────────────────────────────────────────────────
    // While an element holds the pointer, every mouse event is routed straight
    // to it — bypassing focus and spatial hit-testing — so a drag keeps working
    // when the cursor leaves the element's bounds (e.g. a splitter or slider).
    // Capture is released explicitly, or automatically on the next button-up.
    // For MouseButton events the raw button state is preserved in the message's
    // char_value_ field (1 = down, 0 = up) since the coordinate injection
    // overwrites value_a_/value_b_.
    static void capturePointer(std::shared_ptr<Element> element) noexcept;
    // The same, told where the pointer really is while it's outside the window (else it's
    // held at the edge, as a slider wants it): for turning a scene, a web page's drags.
    static void capturePointerBeyond(std::shared_ptr<Element> element) noexcept;
    static void releasePointer() noexcept;
    static std::shared_ptr<Element> getPointerCapture() noexcept;

    // Last known pointer position (window coords). Handy for opening a context
    // menu at the cursor, positioning a tooltip, etc.
    static void cursorPosition(float& x, float& y) noexcept;

    // Which pointer button a MouseButton event carries (left/right/middle). The
    // compositor delivers the raw button code; Run() packs it into the event so
    // widgets can distinguish clicks (e.g. right-click for a context menu).
    enum class PointerButton : uint32_t { Unknown = 0, Left = 272, Right = 273, Middle = 274 };
    static PointerButton pointerButton(const shared::InputMessage& event) noexcept;
    // Whether the click a widget is being told of now is a finger's tap, not a mouse's.
    [[nodiscard]] static bool pointerFromTouch() noexcept;

    // Returns the global XBusClient if the application is connected.
    static XBusClient* getBus() noexcept;

    // How many things wait for the user in this window (unread messages, say): the taskbar
    // shows it on the app's icon. 0: none. Said again only when it changes. UI thread.
    static void setBadge(uint32_t count) noexcept;

    // For unit tests: a key as the loop routes it (an open menu, the app's hooks, focus keys,
    // the control that has the keyboard, scrolling), with `root` the mounted tree.
    static void keyForTests(const shared::InputMessage& key, const std::shared_ptr<Element>& root);

    // Set the window title bar text.
    static void setTitle(const std::string& title) noexcept;

    // ── Drag and Drop ──────────────────────────────────────────────────────
    // Call from within a press/gesture handler to begin a content drag.
    // mime_type: "text/uri-list" or "text/plain".  data: the payload string.
    static void startDrag(const std::string& mime_type,
                          const std::string& data) noexcept;

    // Register a drop handler for a specific MIME type.  The callback is
    // invoked when another app drops compatible data onto this window.
    // (x, y) is the drop position in logical pixels within this surface.
    // Text ("text/plain") the app has no handler for goes into the text field it's dropped on.
    static void setOnDrop(const std::string& mime_type,
                          std::function<void(float x, float y,
                                            const std::string& data)> cb) noexcept;

    // In that callback, for "text/uri-list" dragged out of Files: the file itself, open to
    // read (and to write, where the user may). A sandboxed app can't open the path, so
    // without this it has to ask through XFileDialog. Empty from other apps, for a folder,
    // and the second time.
    [[nodiscard]] static xserver::UniqueFd takeDroppedFile() noexcept;

    // Register a global keyboard-shortcut handler, checked on every KeyPress
    // BEFORE the event is routed to the focused element. Return true to consume
    // the event (e.g. Ctrl+S for save) so a focused text field never sees it.
    static void setOnShortcut(std::function<bool(const fbx::shared::InputMessage&)> cb) noexcept;
    // Esc, when nothing else has used it: no menu, list or question is open, and what has the
    // keyboard doesn't want it. To go back, or close a form or panel. True: used.
    static void setOnEscape(std::function<bool()> cb) noexcept;

    // Every key, going down and coming up again, before shortcuts and before what has the
    // keyboard: for a game, which needs to know what is held. `code` is the key's number
    // (as setOnShortcut's value_a_), `down` false when it is let go, `modifiers` Shift 1,
    // Ctrl 2, Alt 4, Super 8. A key held may come down more than once (its repeats). Return
    // true to take it: nothing else hears of it then. An open menu's keys stay the menu's,
    // and the desktop's own (Super+Q, Alt+Tab) never come here.
    static void setOnKey(std::function<bool(int code, bool down, uint32_t modifiers)> cb) noexcept;

    // The user asked to close the window (its close button, Super+Q): called instead
    // of the app ending, so it can ask "Save changes?" first; closeWindow() then ends
    // it. Set it before Run(): the compositor is told at the window's creation. (An
    // app that stops responding is closed anyway when the user closes it again.)
    static void setOnCloseRequest(std::function<void()> cb) noexcept;
    // The Browser's tabs, whose closing is the desktop's: `cb` is called when this one is to
    // close (`window`: with its whole window) after it said MayAsk; it answers with Asking
    // or Close. See shared::TabClosing.
    static void setOnTabClose(std::function<void(bool window)> cb) noexcept;
    static void tellTabClosing(shared::TabClosing what, bool window = false) noexcept;
    // The app is ending: called once, on the UI thread, just before Run() returns, however it
    // came to that: its window closed, the desktop gone, or the system asking it to end
    // (SIGTERM, SIGHUP: with this set those end Run() instead of the process on the spot).
    // Not a question, and nothing can be drawn or asked any more: for keeping what would be
    // lost (what was being written, where the person was), quickly. Set it before Run().
    static void setOnEnding(std::function<void()> cb) noexcept;
    // The window was hidden (false: another tab of its group is in front) or shown again
    // (true). While hidden nothing is drawn; frames' callbacks still run. The sign-in and lock
    // screens: the display went dark, or was lit again.
    static void setOnShown(std::function<void(bool shown)> cb) noexcept;
    // Whether this window is the one the person is at: it (or a menu or question of its own)
    // has the keyboard, with the screen lit and unlocked. False until the desktop says so,
    // which it does a moment after the window opens in front. For what needn't be said to
    // somebody looking at it (a notification of a message they can see arrive).
    [[nodiscard]] static bool inFront() noexcept;
    // The window's top `height` pixels are its title bar: the app draws it (tabs, a
    // toolbar), and the desktop draws only the window's buttons, over its right end.
    // Dragging it moves the window and a double click maximizes it, except on controls
    // (what shows a hand or a text cursor). Set it before Run(). From the on_init
    // callback on, titleButtonsWidth() is how much to leave empty at the right end:
    // 0 if the desktop draws its own title bar above the window after all.
    static void setTitleBar(float height) noexcept;
    [[nodiscard]] static float titleButtonsWidth() noexcept;
    // Tabs drawn in that title bar, from left to right: each one's id (fetch.h's listTabs)
    // and where it and its close sign are, from the window's left (the sign's from and to
    // equal: none shown). The desktop closes one itself when its sign, or the tab with the
    // middle button, is clicked, even while the app is busy; those clicks don't come here.
    struct BarTab {
        uint32_t id = 0;
        float from = 0, to = 0, cross_from = 0, cross_to = 0;
        bool operator==(const BarTab&) const = default;
    };
    static void setTitleBarTabs(std::vector<BarTab> tabs) noexcept;
    // Close the window and end Run() (returning 0), after the current event.
    static void closeWindow() noexcept;

    // The window covers the whole screen, over the taskbar, or goes back to what it was.
    // The desktop may end it too; `cb` is told how it is whenever that changes.
    static void setFullscreen(bool on) noexcept;
    [[nodiscard]] static bool isFullscreen() noexcept;
    static void setOnFullscreen(std::function<void(bool on)> cb) noexcept;

    // The pointer held by the window (looking around in 3D): it isn't shown and stays where
    // it is; `moved` is told how far it's moved instead, and presses still come. Only the
    // window in use may, and the desktop ends it at Esc or when something else is used:
    // `held` is told how it is whenever that's asked for or changes.
    static void holdPointer(bool on) noexcept;
    [[nodiscard]] static bool isPointerHeld() noexcept;
    static void setOnPointerHeld(std::function<void(bool on)> held, std::function<void(float dx, float dy)> moved) noexcept;

    // The desktop asks this running app to show something: a notification of its own was
    // clicked, or a search result ("note:12"). Its window is in front by then. Empty: no
    // more than that. An app that isn't running is started with "--open <what>" instead.
    static void setOnOpen(std::function<void(const std::string& what)> cb) noexcept;

    // Called once per frame, before the widget tree is synced and laid out. With nothing going
    // on that's 10 times a second, twice once nothing has changed for a while, and once while
    // no one can see the window: what must be on time asks for it (wakeIn, post).
    static void setOnFrame(std::function<void()> cb) noexcept;
    // The next frame's callback in this long, at most (it's 100 ms when nothing moves):
    // for work that's due then. One frame's asking; asked again as needed. UI thread.
    static void wakeIn(double ms) noexcept;
    // A frame laid out and drawn, at the next one's time: something is moving.
    static void requestFrame() noexcept;
    // Called now and then by what takes long on the UI thread (a page's script): wheel
    // events come since scroll what they're over, and it's drawn as it was last laid out.
    // Nothing else is done; other messages wait their turn.
    static void breathe() noexcept;
    // Asked there, 60 times a second at most: has something to show (a video's next picture)
    // that can be drawn over what was last laid out? True draws it. It may be asked in the
    // middle of anything that breathes: it takes the new pixels, and does nothing else.
    static void setOnBreathe(std::function<bool()> cb) noexcept;
    // As breathe, where nothing may be handled at all, a wheel's turn either (a page's memory
    // gone through): only what setOnBreathe has to show is drawn. Messages wait.
    static void showNext() noexcept;
    // Asked there of a wheel's turn: must it wait for the loop (what it's over may want to
    // use it itself, and can't be asked now)? Those after one that waits do too.
    static void setWheelWaits(std::function<bool(const shared::InputMessage&)> cb) noexcept;
    // In breathe (or showNext) now: what's drawn is between two frames, for that alone.
    [[nodiscard]] static bool breathing() noexcept;
    // What moves steps here (each frame, and in breathe): false when it's come to rest.
    static void addScroller(std::function<bool()> step) noexcept;
    // A step of each (true: some moved). The frame loop's; and a test's.
    static bool stepScrollers() noexcept;
    // Called when the window has a new size, before anything is laid out at it: for what
    // isn't sized by layout (a canvas made of pixels, a page's scripts).
    static void setOnResize(std::function<void(int w, int h)> cb) noexcept;
    // Asked after setOnFrame's callback when the frame came of wakeIn alone: false if there's
    // nothing new to lay out and draw, or it's too soon to (then neither's done).
    static void setDrawNeeded(std::function<bool()> cb) noexcept;
    // For a part of the desktop itself (Run()'s `is_shell`), before Run(): it changes only by
    // what comes to it, so it may rest as an app's window does. (The taskbar may not.)
    static void setMayRest() noexcept;

    // Run `fn` on the UI thread (at the start of the next frame). Widgets are
    // not thread-safe: a background thread (a download, a search) must hand
    // any widget change or state the UI reads to the UI thread with this —
    // changing them directly races the frame that's reading them. Thread-safe.
    static void post(std::function<void()> fn) noexcept;
    // Is the caller on the UI thread (the one running XApplication::Run)?
    static bool onUiThread() noexcept;

    // The window's size in pixels, as the compositor granted it (known from the
    // on_init callback on; 0x0 before). It changes as the window's resized (maximized,
    // snapped, its edge dragged): the widgets are laid out at the new size the next frame.
    static void windowSize(int& w, int& h) noexcept;

    // Does the clock go to 12 (am, pm) or to 24? As it's set; on_init is too early to ask.
    static bool hour12() noexcept;

    // Keyboard focus: move it to the next / previous control (as Tab /
    // Shift+Tab do), or to a given widget (a text field also starts editing).
    // focusWidget returns false if the widget isn't on screen.
    static void moveFocus(bool forward) noexcept;
    static bool focusWidget(const std::shared_ptr<Widget>& widget) noexcept;
    // Tab, or Shift+Tab, inside one widget only: a card over everything else.
    static bool moveFocusWithin(const std::shared_ptr<Widget>& widget, bool forward) noexcept;
    // What Tab goes through first, wherever it's drawn: a bar over the rest comes last in its
    // stack, and is at the window's top all the same.
    static void setTabFirst(const std::shared_ptr<Widget>& widget) noexcept;
    // Something has come up in the window (a panel, a question in a row of it): it doesn't take
    // the keyboard from what's being typed, but the next Tab goes to its first control.
    static void setTabNext(const std::shared_ptr<Widget>& widget) noexcept;
    // Scroll the view the widget is in (one below the fold too) so that it's at the top.
    static bool scrollTo(const std::shared_ptr<Widget>& widget) noexcept;
    // …or only as far as it takes to see it.
    static bool reveal(const std::shared_ptr<Widget>& widget) noexcept;

    // ── Gamepad ────────────────────────────────────────────────────────────
    // Register a callback invoked for every GamepadButton or GamepadAxis
    // event forwarded by the compositor to this app.
    // is_axis: true → axis event; false → button event.
    // code: BTN_* evdev code (buttons) or logical axis ID (axes: 0=LX,1=LY,
    //       2=RX,3=RY,4=LT,5=RT,6=DpadX,7=DpadY).
    // value: buttons: 1=pressed/0=released; axes: -1000 to +1000.
    // controller_idx: 0-based gamepad index.
    struct GamepadEvent {
        bool     is_axis;
        uint32_t code;
        int32_t  value;
        uint32_t controller_idx;
    };
    static void onGamepadEvent(std::function<void(const GamepadEvent&)> cb) noexcept;

    // ── Accessibility ──────────────────────────────────────────────────────
    // Push a UTF-8 text string to any connected screen reader.
    // Call this for live-region updates (alerts, status messages, etc.).
    // Also called automatically by requestFocus() when an element is focused.
    static void announce(const std::string& text) noexcept;

    // Serialise the element tree rooted at `root` and push it to the compositor
    // so screen readers can query the navigable widget hierarchy.
    static void updateAccessibilityTree(const std::shared_ptr<Element>& root) noexcept;
};

} // namespace fbx::xkit
