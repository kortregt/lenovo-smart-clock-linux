#!/bin/sh
# Build the standalone application overlay using the existing Linux cross-build cache.
set -eu
project=$(cd "$(dirname "$0")/.." && pwd)
test -d "$BUILD/lvgl"
out=$BUILD/clockface-out
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
make -C "$project/userspace/clockface" LVGL="$BUILD/lvgl" OUT="$out" standalone
cp -R "$project/standalone/overlay/." "$stage/"
find "$stage" -name '*.pyc' -delete
find "$stage" -name __pycache__ -type d -empty -delete
install -m 755 "$out/smartclock" "$stage/usr/local/bin/clockface"
aarch64-linux-gnu-gcc -static -O2 -Wall -o "$stage/usr/local/bin/autobright" \
    "$project/userspace/autobright.c" -lm
mkdir -p "$stage/usr/local/share/clock/nixie" "$project/build"
cp "$out"/nixie/tube_?.raw "$stage/usr/local/share/clock/nixie/"
(cd "$stage" && tar --owner=0 --group=0 -czf "$project/build/standalone.tar.gz" etc usr)
sha256sum "$project/build/standalone.tar.gz"
