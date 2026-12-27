#!/bin/sh
# Put the built app into its bundle and install it for you (xpkg), or pack it
# for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#               ./bundle.sh pack     write Note-<version>.xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/note ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
mkdir -p Note.xapp/bin
cp build/note Note.xapp/bin/note
if [ "${1:-}" = pack ]; then
    xpkg pack Note.xapp
else
    xpkg install Note.xapp
fi
