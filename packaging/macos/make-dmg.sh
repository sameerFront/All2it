#!/bin/bash
# make-dmg.sh <build folder> <version text> <output.dmg>
# Signs with MACOS_SIGN_IDENTITY (and notarises with MACOS_NOTARY_PROFILE) when they are set, otherwise ad hoc.
set -euo pipefail
build=$1; version=$2; out=$3; root=$(cd "$(dirname "$0")/../.." && pwd)
stage=$build/dmg; app=$stage/All2it.app
rm -rf "$stage"; mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources/licenses"
cmake --install "$build" --prefix "$app/Contents/MacOS" --strip
sed "s/@VERSION@/${version%%-*}/g" "$root/packaging/macos/Info.plist.in" > "$app/Contents/Info.plist"
set=$build/all2it.iconset; rm -rf "$set"; mkdir -p "$set"
for s in 16 32 128 256; do
  sips -z $s $s "$root/resources/icons/all2it.png" --out "$set/icon_${s}x${s}.png" > /dev/null
  [ $s -lt 256 ] && sips -z $((s*2)) $((s*2)) "$root/resources/icons/all2it.png" --out "$set/icon_${s}x${s}@2x.png" > /dev/null
done
iconutil -c icns "$set" -o "$app/Contents/Resources/all2it.icns"
cp "$root"/LICENSE "$root"/licenses/* "$app/Contents/Resources/licenses/"
embed=()
if [ -e "$app/Contents/MacOS/All2itEmbed" ]; then
  mkdir -p "$app/Contents/Frameworks"; cp -L "$root"/third_party/onnxruntime/lib/libonnxruntime.1*.dylib "$app/Contents/Frameworks/"
  cp "$root/third_party/onnxruntime/LICENSE" "$app/Contents/Resources/licenses/ONNXRuntime-MIT.txt"; cp "$root/third_party/onnxruntime/ThirdPartyNotices.txt" "$app/Contents/Resources/licenses/ONNXRuntime-ThirdPartyNotices.txt"
  embed=("-executable=$app/Contents/MacOS/All2itEmbed")
fi
"$root/third_party/qt/bin/macdeployqt" "$app" -executable="$app/Contents/MacOS/All2itWorker" -executable="$app/Contents/MacOS/a2cli" ${embed[@]+"${embed[@]}"} -libpath="$root/third_party/onnxruntime/lib" -verbose=1
rm -rf "$app/Contents/PlugIns/sqldrivers" "$app/Contents/PlugIns/networkinformation"

identity=${MACOS_SIGN_IDENTITY:--}; hardened=(); [ "$identity" != - ] && hardened=(--options runtime --timestamp)
find "$app/Contents/PlugIns" "$app/Contents/Frameworks" -name '*.dylib' -exec codesign --force ${hardened[@]+"${hardened[@]}"} -s "$identity" {} +
for f in "$app"/Contents/Frameworks/*.framework "$app/Contents/MacOS/All2itWorker" "$app/Contents/MacOS/a2cli" "$app"/Contents/MacOS/All2itEmbed* "$app"; do [ -e "$f" ] || continue; codesign --force ${hardened[@]+"${hardened[@]}"} -s "$identity" "$f"; done
codesign --verify --deep --strict "$app"
# Universal means everything inside is universal.
while read -r f; do [ "$(lipo -archs "$f" | tr ' ' '\n' | sort | xargs)" = "arm64 x86_64" ] || { echo "not universal: $f"; exit 1; }; done < <(find "$app" -type f -perm -u+x -exec sh -c 'file -b "$1" | grep -q Mach-O && echo "$1"' _ {} \;)

ln -s /Applications "$stage/Applications"
hdiutil create -volname All2it -srcfolder "$stage" -ov -format UDZO "$out"
if [ "$identity" != - ]; then
  codesign -s "$identity" --timestamp "$out"
  if [ -n "${MACOS_NOTARY_PROFILE:-}" ]; then xcrun notarytool submit "$out" --keychain-profile "$MACOS_NOTARY_PROFILE" --wait; xcrun stapler staple "$out"; fi
fi
