#!/bin/sh
# Runs inside a fresh container as root: installs the package given as $1, uses it, removes it.
set -eu
case "$1" in
  *.deb) apt-get update -qq; DEBIAN_FRONTEND=noninteractive apt-get install -y -qq "$1" > /dev/null;;
  *.rpm) if command -v dnf > /dev/null; then dnf install -y -q "$1" > /dev/null; else zypper -nq install --allow-unsigned-rpm "$1" > /dev/null; fi;;
esac
# Nothing may be missing, for a real desktop either.
missing=$(for f in /usr/lib/all2it/plugins/platforms/libqxcb.so /usr/lib/all2it/plugins/platforms/libqwayland-generic.so /usr/lib/all2it/bin/All2it /usr/lib/all2it/bin/All2itWorker; do LD_LIBRARY_PATH=/usr/lib/all2it/lib ldd $f 2>/dev/null | grep "not found" || true; done | sort -u)
[ -z "$missing" ] || { echo "$missing"; exit 1; }
mkdir -p /tmp/demo /tmp/data; echo x > "/tmp/demo/quarterly report.txt"
a2cli --index /tmp/i --root /tmp/demo quarterly | grep -q "quarterly report.txt"
echo '{"welcomeShown":true}' > /tmp/data/settings.json
QT_QPA_PLATFORM=offscreen all2it --data-dir /tmp/data --background & pid=$!
sleep 5; kill -0 $pid
QT_QPA_PLATFORM=offscreen all2it --data-dir /tmp/data --exit; wait $pid
case "$1" in *.deb) apt-get remove -y -qq all2it > /dev/null;; *) rpm -e all2it;; esac
[ ! -e /usr/lib/all2it/bin/All2it ] && [ ! -e /usr/bin/all2it ]
echo "package test passed: $1"
