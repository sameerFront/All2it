#!/bin/bash
# bundle-qt.sh <Qt folder> <program folder>: copies the plugins the program uses and every Qt library they need.
set -euo pipefail
qt=$(realpath "$1"); dest=$2
mkdir -p "$dest/lib" "$dest/plugins"
for p in platforms/libqxcb.so platforms/libqoffscreen.so platforms/libqwayland-generic.so platforms/libqwayland-egl.so \
         imageformats/libqjpeg.so imageformats/libqgif.so imageformats/libqico.so imageformats/libqsvg.so imageformats/libqwebp.so imageformats/libqtiff.so \
         tls/libqopensslbackend.so iconengines/libqsvgicon.so platformthemes/libqxdgdesktopportal.so platformthemes/libqgtk3.so \
         xcbglintegrations/libqxcb-glx-integration.so xcbglintegrations/libqxcb-egl-integration.so \
         wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
  [ -e "$qt/plugins/$p" ] || { echo "not in this Qt: $p"; continue; }
  mkdir -p "$dest/plugins/$(dirname "$p")"; cp -r "$qt/plugins/$p" "$dest/plugins/$p"
done
# Libraries that resolve into the Qt folder belong to us; everything else comes from the system.
while :; do
  before=$(ls "$dest/lib" | wc -l)
  while read -r name; do
    [ -e "$qt/lib/$name" ] && [ ! -e "$dest/lib/$name" ] && cp -L "$qt/lib/$name" "$dest/lib/$name"
  done < <(find "$dest" -type f \( -name '*.so*' -o -path '*/bin/*' \) -exec objdump -p {} + 2>/dev/null | awk '/NEEDED/ {print $2}' | sort -u) || true
  [ "$(ls "$dest/lib" | wc -l)" = "$before" ] && break
done
printf '[Paths]\nPrefix = ..\nPlugins = plugins\nLibraries = lib\n' > "$dest/bin/qt.conf"
