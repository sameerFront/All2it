#!/bin/bash
# make-appimage.sh <build folder> <output file>. Needs appimagetool and its runtime file: APPIMAGETOOL, APPIMAGE_RUNTIME.
set -euo pipefail
build=$1; out=$(realpath -m "$2"); dir=$build/AppDir; id=io.github.sameerfront.All2it
rm -rf "$dir"; DESTDIR=$dir cmake --install "$build" --prefix /usr --strip
ln -s usr/bin/all2it "$dir/AppRun"
cp "$dir/usr/share/applications/$id.desktop" "$dir/"
cp "$dir/usr/share/icons/hicolor/256x256/apps/$id.png" "$dir/"; ln -s "$id.png" "$dir/.DirIcon"
# SQLite is the one library that may be missing on a minimal desktop.
cp -L "$(ldconfig -p | awk '/libsqlite3.so.0/ {print $NF; exit}')" "$dir/usr/lib/all2it/lib/"
ARCH=$(uname -m) "$APPIMAGETOOL" --runtime-file "$APPIMAGE_RUNTIME" --no-appstream "$dir" "$out"
