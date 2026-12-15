# xkit

xkit — the FreeBSD-X UI toolkit (widgets, layout, and client rendering).

Part of **FreeBSD-X**, a GUI platform for FreeBSD. The full workspace is a
multi-repo project assembled with the [`repo`](https://gerrit.googlesource.com/git-repo)
tool:

```sh
repo init -u https://github.com/freebsd-x/manifest.git
repo sync
```

## Writing an app

[docs/GUIDE.md](docs/GUIDE.md) goes from nothing to an app in the launcher,
starting from [template/](template), which builds outside the source tree
against the installed SDK (the `freebsd-x` package).

## License

Released under the MIT License — see [LICENSE](LICENSE).
