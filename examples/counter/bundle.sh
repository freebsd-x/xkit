#!/bin/sh
# Put the built app into its bundle and install it for you (xpkg), or pack it
# for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#               ./bundle.sh pack     write Counter-<version>.xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/counter ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
mkdir -p Counter.xapp/bin
cp build/counter Counter.xapp/bin/counter
if [ "${1:-}" = pack ]; then
    xpkg pack Counter.xapp
else
    xpkg install Counter.xapp
fi
