#!/bin/sh
# Put the built app into its bundle and install it for you (xpkg), or pack it
# for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#               ./bundle.sh pack     write ToDo-<version>.xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/todo ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
mkdir -p ToDo.xapp/bin
cp build/todo ToDo.xapp/bin/todo
if [ "${1:-}" = pack ]; then
    xpkg pack ToDo.xapp
else
    xpkg install ToDo.xapp
fi
