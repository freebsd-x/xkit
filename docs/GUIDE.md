# Writing a FreeBSD-X app

This guide takes you from nothing to an app in the launcher. It starts from
a starter app that `xpkg new` makes for you, which builds outside the FreeBSD-X
source tree against the installed SDK. (The starters are in the package, in
`/usr/local/share/freebsdx/sdk`, and this guide is in
`/usr/local/share/doc/freebsdx`; in the source tree they are
[`template/`](../template) and `template-canvas/`.)

## What you need

- The `freebsd-x` package. It installs the desktop and the SDK: the headers in
  `/usr/local/include/freebsdx`, `libfbx-ui.so`, its pkg-config file
  (`fbx-ui`), and `xpkg`.
- `pkg install meson ninja pkgconf`. The compiler in FreeBSD's base system
  (clang) is enough: the SDK needs C++23.

## Make, build and run an app

```sh
xpkg new Hello
cd hello
meson setup build && ninja -C build
./build/hello
```

`xpkg new Timer` makes the folder `timer` with an app named Timer in it
(`org.example.timer`; change that in `Timer.xapp/manifest.json` to a name of
your own). The rest of this guide says Hello.

There are four starters:

| | What you get | Its guide |
|---|---|---|
| `xpkg new Hello` | A plain window, with buttons and text | this one |
| `xpkg new Hello --canvas` | A window that draws for itself: a chart, a board | `canvas-guide.md` |
| `xpkg new Hello --game` | A small game, with keys, a gamepad and sounds | `games-guide.md` |
| `xpkg new Hello --3d` | A scene in 3D, with a figure that moves | `3d-guide.md` |

The guides are beside this one, in `/usr/local/share/doc/freebsdx`.

Run `./build/hello` in the Terminal on the desktop. The window opens beside
your other apps.

To test without touching your session, start a compositor of your own with no
screen, on its own socket:

```sh
export XBUS_SOCKET=$HOME/test.sock
freebsdx --headless --headless-size=1280x800 &
./build/hello
```

An app connects to `$XBUS_SOCKET` when it is set, and to the desktop's
socket when it isn't.

## Put it in the launcher

```sh
./bundle.sh
```

The script copies the binary into `Hello.xapp/bin/` and runs `xpkg install`,
which puts the bundle in `~/.local/share/freebsdx/apps/`. The shell looks for
apps when it starts, so restart the desktop to see the app:
`xsession restart`.

`xpkg list` shows what is installed; `xpkg uninstall org.example.hello`
removes it. As root, `xpkg install` installs for everyone, into
`/usr/local/share/freebsdx/apps`.

### The bundle

```
Hello.xapp/
  manifest.json
  Resources/icon.svg      (or icon.png)
  bin/hello               (bundle.sh puts it here)
```

```json
{
  "name": "Hello",
  "identifier": "org.example.hello",
  "version": "0.1.0",
  "executable": "bin/hello",
  "mime_types": ["text/plain"],
  "network": ["api.example.com"]
}
```

- `name` is what the launcher shows.
- `identifier` is a reverse-domain name, under 32 characters. It is how the
  system knows your app: its permissions and its settings are kept under it.
  Identifiers under `com.freebsdx.` belong to the system's apps. A user's
  bundle that claims one, or one a system app already has, isn't recognised.
- `executable` is the binary, relative to the bundle.
- `mime_types` (optional) are the file types the app opens. Opening such a
  file in Files starts the app with `--open PATH`. Open that path before
  `XApplication::Run` sandboxes the app (see below); `TextEditor.xapp` shows
  how.
- `network` (optional) are the hosts the app fetches from; see the sandbox,
  below.
- A bundle may hold only files and folders: `xpkg` refuses symbolic links.

## Share it

```sh
./bundle.sh pack                          # Hello-0.1.0.xpkg
xpkg sign Hello-0.1.0.xpkg my.key         # minisign; writes .minisig beside it
```

Someone you give both files to installs it with `xpkg install
Hello-0.1.0.xpkg`. If they trust your key (`xpkg trust my.pub`) and turn on
`xpkg signing-policy on`, xpkg installs only packages signed by a key they
trust.

## How an app is made

Read the template's [`src/main.cc`](../template/src/main.cc) alongside this
section.

**The screen, from the state.** An app says what its screen *is* for what it
knows, and the toolkit works out what changed, as in Flutter. That's a
`Component` (`xkit/component.h`): its members are the state, `build()` returns
the tree, and `setState()` changes the state and has `build()` called again
before the next frame.

```cpp
#include <xkit/component.h>
#include <xkit/ui.h>
using namespace fbx::xkit;
using namespace fbx::xkit::ui;

class Counter : public Component {
    int n_ = 0;
    std::shared_ptr<Widget> build() override {
        return Column{
            Text("Pressed " + std::to_string(n_), TextRole::Title),
            Row{ Button("Add one", [this] { setState([this] { ++n_; }); }),
                 Button("Clear", [this] { setState([this] { n_ = 0; }); }).enabled(n_ > 0) }.gap(8),
            when(n_ >= 10, Text("That's a lot")),
        }.padding(16).gap(12);
    }
};
```

**Values.** State in a `Value` needs no `setState()`: changing it is enough.
The components that read it in their `build()` are built again, and no others,
so a value several of them share can sit in one place.

```cpp
class Counter : public Component {
    Value<int> n_ = 0;
    Value<std::vector<std::string>> names_;
    std::shared_ptr<Widget> build() override {
        return Column{
            Button("Pressed " + std::to_string(n_), [this] { ++n_; }),
            Button("Add a name", [this] { names_.change([](auto& all) { all.push_back("New"); }); }),
            Text(std::to_string(names_->size()) + " names"),
        }.gap(8);
    }
};
```

What the user is doing stays: the keyboard's focus, the caret, half-typed text
and how far a list is scrolled, because an element goes on as the one at its
place if it has the same type and key. So give each of a list's rows a key:
`each(notes_, [](const Note& n) { return Text(n.title).key(n.id); })`. A child
that's there only sometimes goes in `when(…)`, which keeps its place. A
canvas, a video or a drawing surface is kept in a member and returned again.

`xkit/ui.h` is the short way to write a tree: `Column`, `Row`, `Stack`,
`Scroll`, `Text`, `Button`, `Field`, `Switch`, `Checkbox`, `Slider`, `Image`,
`Space`, `Fill`, and after any of them `.padding()`, `.gap()`, `.grow()`,
`.size()`, `.margin()`, `.main()`, `.cross()`, `.key()`, `.enabled()`,
`.visible()`, `.label()`. Each is the widget with the long name (`Column` is a
`FlexColumn`), so they mix: wrap a widget with no short name in `of(…)` to
write the same after it, and use `.with([](auto& w) { … })` for what only that
widget has.

**By hand.** You can also build a tree of widgets once, keep it and change it
(`label->setText(…)`); it shows on the next frame. Older apps are written so.
Layout is flex either way: `FlexColumn` and `FlexRow`, with `Spacer`, padding,
`setFlexGrow` and fixed sizes. The headers in `xkit/widget.h` and the other
`xkit/*.h` files are the reference.

The widget set:

- Text and input: `TextWidget`, `TextInputWidget`,
  `MultilineTextInputWidget` (an editor: selection, undo, find, a caret API).
- Controls: `ButtonWidget`, `CheckboxWidget`, `SwitchWidget`,
  `RadioButtonWidget`, `SliderWidget`, `StepperWidget`, `DropdownWidget`,
  `SegmentedControlWidget`, `DatePickerWidget`.
- Layout: `ScrollViewWidget`, `StackWidget`, `SplitterWidget`, `CardWidget`,
  `ExpanderWidget`, `WrapRowWidget`, `AdaptiveWidget`.
- Data: `TableWidget`, `ListTileWidget`, `TabBarWidget`, and for long lists
  `ListViewWidget` (`xkit/list_view.h`): only the rows in sight are drawn, with
  picking several, keys, menus and columns (`setColumns`). `setPlain(true)` makes
  it a short list to choose from, at the side of a window.
- Status: `ProgressBarWidget`, `SpinnerWidget`, `BadgeWidget`,
  `TooltipWidget`.
- Graphics: `ImageWidget`, `DrawingSurfaceWidget`.
  An SVG is drawn at the display's scale by itself. For a picture you draw (a page, a
  chart), give `ImageWidget(w, h, source)`: it's asked for at each scale it's shown at.
- Windows: `Dialog` (`alert`, `confirm`, `show`), menus (`xkit/menu.h`),
  toasts (`xkit/toast.h`).

**Running.** `XApplication::Run(root, socket, …, on_init)` connects to the
desktop, opens the window and runs until the window closes. `on_init` runs
once, after the app is connected: set the title and shortcuts there.

**One thread for the UI.** Widgets aren't thread-safe. Do slow work (a big
file, a search) on a thread of your own. Hand its results back with
`XApplication::post(fn)`, which runs `fn` on the UI thread. In a `Component`,
don't hand `[this]` to anything that may answer after the screen is gone (a
download, a thread, a timer): wrap it in `whileHere(fn)`, or in
`fromAnywhere(fn)` if it's called on another thread; both do nothing once
the component is gone. A button's or field's own callback needs no wrapping.
For timed work
use `XApplication::setOnFrame` and `wakeIn(ms)`.

**Keys on controls.** A key goes, in this order, to: an open menu; the app's
`setOnKey` and `setOnShortcut`; focus (Tab, and Enter or Space on what has the
focus ring); the control that has the keyboard; then scrolling (Page Up/Down,
Home, End) if nothing used it. What each control does with keys is its
contract, tested in `tests/unit/overlay_test.cc` (`KeysOnControls`) and the
controls' own tests, so a screen needn't add rules of its own:

| Control | Tab comes to it | Keys it uses |
|---|---|---|
| Button, checkbox, switch, radio button, a section's header | yes, unless disabled | plain Enter and Space: one press, one answer, however long it's held |
| A number's − and + (stepper) | each, unless disabled | plain Enter and Space, repeating while held |
| Slider | yes | arrows, Home, End |
| Text field | yes | everything typed; Enter submits (Ctrl+Enter in a field of several lines); never Esc |
| List | as one stop | arrows, Home, End, Page Up/Down, Enter, Space |
| Open menu | (the keyboard stays where it was) | arrows, Home, End, Tab, Enter, Space, Esc |
| Dialog | its buttons only, while it's up | Esc is its Cancel if it has a button named Cancel; otherwise it waits for an answer |

Enter and Space with Shift, Ctrl, Alt or Super held press nothing: they're the
app's (a shortcut) or the field's. Segments, tabs and table rows are pressed
with Enter or Space like buttons; the arrows don't move among them yet.

**Keys.** `XApplication::setOnShortcut` sees every key before the focused
widget does; return true to consume it. Key codes are evdev's (`S` is 31);
modifier bits are 1 Shift, 2 Ctrl and 8 Super.

**Closing.** By default the window closes when the user closes it. If the app
has unsaved work, call `XApplication::setOnCloseRequest(cb)` before `Run`.
Closing then calls `cb` instead, which can ask the user and call
`XApplication::closeWindow()` when it is done. An app that hangs can still be
closed: if it hasn't answered after 3 seconds, closing it again ends it.

## The sandbox

Every app runs in a Capsicum sandbox. It starts when `Run` has connected,
just after `on_init`, and from then on the app can't open a path, a socket or
another program. Anything the app needs from disk at startup (its settings
file, a file passed with `--open`) has to be opened before then.

- **Files.** Ask the user. `XFileDialog::pickToOpen` and `pickToSave` show the
  system's file picker and give the app back an open file: what the user
  chose, and nothing else. The template's Save button does this.
- **Settings.** `AppSettings::save("zoom", "125")` and `AppSettings::load("zoom", got)`
  (`xkit/app_settings.h`) keep small values between starts: yours alone, up to 64,
  removed with the app. Not for documents. Your window's size and place are
  remembered without you doing anything.
- **Network.** `xkit::fetch(url, done)` (`xkit/fetch.h`) asks the compositor
  to fetch a URL. Name the hosts you need in the manifest:
  `"network": ["api.example.com"]`. The first time your app fetches, the user
  sees the list and allows it or not; the fetch waits for the answer, and is
  refused (`Denied`) if it's no. An update that names another host asks again.
  Up to four full host names, no wildcards or addresses, and only `https://`
  URLs; redirects aren't followed, a reply may be up to 8 MB, and hosts on
  this machine or the local network can't be reached. If one entry isn't
  allowed, the whole list is ignored.
- **The clipboard, drag and drop, notifications** and the other desktop
  services go through `XApplication` and the `xkit/` headers. They need
  nothing from you.

The compositor knows which app is calling by the binary that is running,
never by what the app says about itself: a bundle's identity is its own
`executable`.

## Printing

No permission is needed: the desktop asks the user what to print on, and your app makes the
PDF once they've pressed Print. `textPdf` and `picturePdf` (`xkit/print_pdf.h`) make one from
a text or a picture, `PdfWriter` from anything else, and a PDF you already have will do.

```cpp
#include "xkit/print.h"

Print::document("notes.txt", {}, [text](const Print::Job& job, std::string& error) {
    return textPdf("notes.txt", text, job.paper, job.range, /*monospace=*/true, error);
});
```

"Save as PDF" and the messages when something goes wrong are taken care of. For Ctrl+P, ask
`Print::isShortcut` in your `setOnShortcut` handler.

## Icons

Signs like 🔔 or ⟳ draw only where a font has them. The desktop's own icons are built in and
follow the text's size and colour; they're text themselves, so they go wherever text does:

```cpp
#include "shared/icons.h"
auto refresh = std::make_shared<ButtonWidget>(ICON_REFRESH " Refresh", [] { … });
```

Their names are in that header. A button with nothing but an icon is read out by the icon's
name; give it a better one with `setAccessibilityLabel`. Emoji people write themselves show
in colour, with the `noto-emoji` font the desktop's package brings.

## Accessibility

Give every control a name a screen reader can say:

```cpp
button->setAccessibilityLabel("Save");
button->setAccessibilityRole("button");
```

Buttons whose only content is text are named from that text. Icon buttons
need a label. For a change the user should hear about (an error, "Saved"),
call `XApplication::announce(text)`.

## Compatibility

An app you built goes on working after updates, for as long as the toolkit's library keeps
its version: the number in `libfbx-ui.so.3`. It's raised when a release changes something
your app was built on. The app then says that it can't find its library, rather than
misbehaving; build it again and it runs. This holds for the classes and functions on the
reference page, but for the toolkit's own parts, listed last there. The layout of the messages between
apps and the desktop is frozen. [`ABI.md`](ABI.md) has the details.

## Where to look next

- How it should look: [`DESIGN.md`](DESIGN.md), the colours, spacing, text
  sizes and components every app shares.
- The template: [`template/`](../template). For an app that draws for itself (a game,
  a moving chart): [`template-canvas/`](../template-canvas).
- Drawing of your own: in 2D with x2d (`canvas-guide.md`: charts, drawings, a
  game's board), in 3D with x3d (`3d-guide.md`: scenes, models, shadows).
- Games: `games-guide.md`, and `physics-guide.md` for things that fall and collide.
- The system's own apps, in `apps/*.xapp` in the workspace. TextEditor is a
  complete one: files, find and replace, a close prompt, shortcuts.
- Every class and function, on one page to search: `/usr/local/share/doc/freebsdx/reference.html`,
  made from the headers, which are in `/usr/local/include/freebsdx/xkit/`.
