#!/bin/sh
# Put the built app into its bundle and install it for you (xpkg), or pack it
# for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#               ./bundle.sh pack     write Board-<version>.xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/board ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
mkdir -p Board.xapp/bin
cp build/board Board.xapp/bin/board
if [ "${1:-}" = pack ]; then
    xpkg pack Board.xapp
else
    xpkg install Board.xapp
fi
