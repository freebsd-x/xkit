# Note: text opened from a file and saved to one

Text from a file and back to it. The app is sandboxed: it can open no file by
itself, so the desktop's file picker asks the person and hands the app the open
file. Closing the window with something unsaved asks first.

Try: show how many words there are.

```sh
meson setup build && ninja -C build
./build/note        # in the Terminal on the desktop
./bundle.sh          # install it for you; restart the desktop to see it
```

Needs the `freebsd-x` package (the SDK) and `meson ninja pkgconf`.
