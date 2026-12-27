# Pixels: a small picture painted square by square

A canvas the app draws itself, and the mouse or a finger on it: a click paints a
square, dragging paints along the way. Only what changed is drawn again.

Try: a bigger picture, or a colour of your own.

```sh
meson setup build && ninja -C build
./build/pixels      # in the Terminal on the desktop
./bundle.sh          # install it for you; restart the desktop to see it
```

Needs the `freebsd-x` package (the SDK) and `meson ninja pkgconf`.
