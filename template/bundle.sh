#!/bin/sh
# Put the built app into its bundle and install it for you (xpkg), or pack it
# for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#               ./bundle.sh pack     write Hello-<version>.xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/hello ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
mkdir -p Hello.xapp/bin
cp build/hello Hello.xapp/bin/hello
if [ "${1:-}" = pack ]; then
    xpkg pack Hello.xapp
else
    xpkg install Hello.xapp
fi
