# Counter: a number and two buttons

The smallest whole app: what it knows is one number, `build()` says what the
screen is for it, and `setState()` changes it. The number is remembered.

Try: a button that adds ten.

```sh
meson setup build && ninja -C build
./build/counter     # in the Terminal on the desktop
./bundle.sh          # install it for you; restart the desktop to see it
```

Needs the `freebsd-x` package (the SDK) and `meson ninja pkgconf`.
