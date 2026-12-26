# Board: a FreeBSD-X app that draws for itself

A canvas the size of the window, drawn again every frame: where a game, a chart
that moves or a drawing tool starts. It is drawn by the graphics card where
there is one and by the processor where there isn't, with the same code.

```sh
meson setup build && ninja -C build
./build/board        # in the Terminal on the desktop
./bundle.sh          # install it for you; restart the desktop to see it
```

Needs the `freebsd-x` package (the SDK) and `meson ninja pkgconf`.
See the canvas guide, [../../x2d/docs/GUIDE.md](../../x2d/docs/GUIDE.md), and
the app guide, [../docs/GUIDE.md](../docs/GUIDE.md). For widgets, dialogs and
files, start from [../template](../template) instead.
