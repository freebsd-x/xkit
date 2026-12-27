# To Do: a list that is typed in, ticked off and kept

A list that changes: things are added, ticked off and removed. `each()` makes a
row for every one, and its key keeps the rows apart. The list is remembered.

Try: a button that removes everything that is done.

```sh
meson setup build && ninja -C build
./build/todo        # in the Terminal on the desktop
./bundle.sh          # install it for you; restart the desktop to see it
```

Needs the `freebsd-x` package (the SDK) and `meson ninja pkgconf`.
