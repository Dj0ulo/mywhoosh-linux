#!/usr/bin/env bash
# Check MyWhooshStore.dll under Wine, with no game: build it, register it in a
# scratch prefix with register-store.py (as a launch does), and run
# storetest.exe, which activates StoreContext through combase and makes the
# calls MyWhoosh makes.
#
#   ./test.sh                 Wine from PATH
#   WINE=/opt/wine-staging/bin/wine ./test.sh
set -e
cd "$(dirname "$0")"
WINE="${WINE:-wine}"
# Beside the real wine, not the PATH symlink: /usr/bin/wine and
# /usr/bin/wineserver can belong to two different Wine installs, and -w on the
# wrong server returns before the prefix is written.
WINESERVER="${WINESERVER:-$(dirname "$(readlink -f "$(command -v "$WINE")")")/wineserver}"

./build.sh
WINEPREFIX="$(mktemp -d)"
export WINEPREFIX
export WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
trap '"$WINESERVER" -k 2>/dev/null; rm -rf "$WINEPREFIX"' EXIT

"$WINE" wineboot --init >/dev/null 2>&1
"$WINESERVER" -w
mkdir "$WINEPREFIX/bleshim"
cp build/MyWhooshStore.dll "$WINEPREFIX/bleshim/"
python3 -I register-store.py "$WINEPREFIX" "$WINEPREFIX/bleshim/MyWhooshStore.dll"

MYWHOOSH_SHIM_LOG="$WINEPREFIX/bleshim/session.log" "$WINE" build/storetest.exe
echo "--- what the DLL logged:"
cat "$WINEPREFIX/bleshim/session.log"
