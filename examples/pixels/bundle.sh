#!/bin/sh
# Put the built app into its bundle and install it for you (xpkg), or pack it
# for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#               ./bundle.sh pack     write Pixels-<version>.xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/pixels ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
mkdir -p Pixels.xapp/bin
cp build/pixels Pixels.xapp/bin/pixels
if [ "${1:-}" = pack ]; then
    xpkg pack Pixels.xapp
else
    xpkg install Pixels.xapp
fi
