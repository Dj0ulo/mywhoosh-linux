#!/usr/bin/env bash
# Run anttest.exe against libusb0.dll under Wine, with a pty pair standing in
# for the stick: no hardware needed.
#
#   ./test.sh
#   WINE=<wine binary> WINEPREFIX=<prefix> ./test.sh
#
# Needs socat.  Uses a throwaway prefix unless WINEPREFIX is set; the game's
# own prefix is never touched.
set -u
cd "$(dirname "$0")" || exit 1
./build.sh >/dev/null || exit 1
command -v socat >/dev/null || { echo "test.sh needs socat" >&2; exit 1; }

tmp="$(mktemp -d)"
trap '"${WINESERVER:-wineserver}" -k 2>/dev/null; kill $socat 2>/dev/null; rm -rf "$tmp"' EXIT
export WINEPREFIX="${WINEPREFIX:-$tmp/prefix}"
export WINEDEBUG=-all

socat pty,raw,echo=0,link="$tmp/ant" pty,raw,echo=0,link="$tmp/peer" &
socat=$!
for _ in $(seq 50); do [ -e "$tmp/ant" ] && [ -e "$tmp/peer" ] && break; sleep 0.1; done

# Through WINEPATH, the way the installers make the game find it.
WINEPATH="Z:$PWD/build" \
ANT_SERIAL_PORT="Z:$(readlink "$tmp/ant")" \
ANT_TEST_PEER="Z:$(readlink "$tmp/peer")" \
MYWHOOSH_SHIM_LOG="$tmp/session.log" \
    "${WINE:-wine}" build/anttest.exe
status=$?
echo "--- session.log"
cat "$tmp/session.log" 2>/dev/null
exit $status
