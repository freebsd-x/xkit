# Hello: a FreeBSD-X app to start from

```sh
meson setup build && ninja -C build
./build/hello        # in the Terminal on the desktop
./bundle.sh          # install it for you; restart the desktop to see it
```

Needs the `freebsd-x` package (the SDK) and `meson ninja pkgconf`.
See [../docs/GUIDE.md](../docs/GUIDE.md).
