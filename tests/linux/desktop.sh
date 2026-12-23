#!/bin/bash
# desktop.sh <folder with programs> <folder for screenshots>: uses the real program in an X11 session through simulated keys
# and the mouse. Run inside xvfb-run and dbus-run-session; needs openbox, stalonetray, xdotool and ImageMagick.
set -euo pipefail
bin=$(realpath "$1"); shots=$(realpath -m "$2"); mkdir -p "$shots"; work=$(mktemp -d /tmp/Demo-XXXX); export QT_QPA_PLATFORM=xcb
fail() { echo "FAILED: $*"; import -window root "$shots/failed.png"; exit 1; }
visible() { for _ in $(seq 50); do xdotool search --onlyvisible --name "$1" > /dev/null 2>&1 && return 0; sleep 0.2; done; return 1; }
gone() { for _ in $(seq 50); do xdotool search --onlyvisible --name "$1" > /dev/null 2>&1 || return 0; sleep 0.2; done; return 1; }
openbox & stalonetray --geometry 5x1-0+0 & sleep 1
mkdir -p "$work/files/Invoices" "$work/data"; for i in 1 2 3; do echo "Total $i" > "$work/files/Invoices/Invoice 10$i.txt"; done; echo notes > "$work/files/Meeting notes.md"
cat > "$work/data/settings.json" <<J
{"welcomeShown":true,"hotkeyEnabled":true,"hotkey":"Ctrl+Shift+Space","closeToTray":true,"indexing":{"fixedDrives":false,"removableDrives":false,"extraFolders":["$work/files"]}}
J
"$bin/All2it" --data-dir "$work/data" & app=$!
visible '^All2it$' || fail "the main window did not open"
sleep 2; xdotool search --onlyvisible --name '^All2it$' windowactivate --sync; xdotool type --delay 60 'invoice'; sleep 1.5
import -window root "$shots/linux-main-window.png"
echo x > "$work/files/Invoices/Invoice 999.txt"; sleep 3; import -window root "$shots/linux-after-new-file.png"

xdotool key alt+F4; sleep 1;  # openbox asks the window to close; xdotool's windowclose would destroy it
 gone '^All2it$' || fail "closing did not hide the window"
kill -0 $app || fail "closing the window ended the program although the tray is present"
before=$(xdotool search --onlyvisible --pid $app 2>/dev/null | wc -l)
xdotool key ctrl+shift+space; sleep 1.5
after=$(xdotool search --onlyvisible --pid $app 2>/dev/null | wc -l)
import -window root "$shots/linux-quick-search.png"
[ "$after" -gt "$before" ] || fail "the global shortcut did not open quick search ($before -> $after windows)"
xdotool type --delay 60 'meeting'; sleep 1; import -window root "$shots/linux-quick-results.png"; xdotool key Escape; sleep 0.5
"$bin/All2it" --data-dir "$work/data"; visible '^All2it$' || fail "a second start did not show the running window"
xdotool search --class stalonetray > /dev/null && import -window root "$shots/linux-tray.png"
"$bin/All2it" --data-dir "$work/data" --exit; wait $app || fail "exit code $?"
echo "desktop test passed"; rm -rf "$work"
