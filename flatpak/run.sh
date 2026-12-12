#!/usr/bin/env bash
# The MyWhoosh Flatpak entry point.  Mirrors container/entrypoint.sh, with the
# persistent data under the Flatpak's own directory rather than a volume.
#
# On every launch:
#   1. create the Wine prefix, the first time
#   2. bring the prefix's copy of the shim, DXVK and vkd3d-proton up to /app's
#   3. install the game, the first time (mywhoosh-update.py --install)
#   4. mywhoosh-ble.sh start   -- updates the game, starts the Bluetooth helper
#   5. run the game, and wait for every Wine process to end
#   6. mywhoosh-ble.sh stop    -- on every way out, by trap
#
# Laid out exactly as a Lutris install is -- $DATA/prefix is Lutris' $GAMEDIR,
# with the shim in its bleshim/ -- so mywhoosh-ble.sh and the updater run here
# unchanged, and find the game the way they do there.
#
#   run.sh             the game
#   run.sh shell       a shell in the same environment, for debugging
#
# MYWHOOSH_EDITION=standard|hd picks the game.  The HD Flatpak sets it through
# its own finish-args (--env=MYWHOOSH_EDITION=hd).
set -u

say() { echo "[mywhoosh] $*"; }
die() { echo "[mywhoosh] $*" >&2; exit 1; }

EDITION="${MYWHOOSH_EDITION:-standard}"
case "$EDITION" in
standard) STORE_ID=9ndh0f2vhzx2; GAME_DIR=MyWhoosh ;;
hd)       STORE_ID=9nvdcph3xdz2; GAME_DIR=MyWhooshHD ;;
*)        die "MYWHOOSH_EDITION must be standard or hd, not '$EDITION'" ;;
esac

# The app's persistent data lives under its own directory; the game and the
# prefix (several GB) go here, never on the host's filesystem.
DATA="${XDG_DATA_HOME:-$HOME/.local/share}/mywhoosh"
export WINEPREFIX="$DATA/prefix"
GAME="$WINEPREFIX/drive_c/$GAME_DIR"
SHIM="$WINEPREFIX/bleshim"
BLE="$SHIM/mywhoosh-ble.sh"

# Wine names the profile directory after the user, and maps My Documents and
# AppData links under HOME: keep all of that inside DATA, not the sandbox home.
export HOME="$DATA/home"
export USER=mywhoosh LOGNAME=mywhoosh
# What the Lutris installers put in the game's environment (lutris/*.yml).
export MYWHOOSH_SHIM_LOG="${MYWHOOSH_SHIM_LOG:-$SHIM/session.log}"
export MONO_PATH="Z:$SHIM"
# The Flatpak decides the shim (copied below at every launch), so mywhoosh-ble.sh
# must not update the volume's copy itself.
export MYWHOOSH_SELF_UPDATE=0
# Our own Flatpak grants org.bluez and org.freedesktop.Avahi on the system bus:
# the helper runs in-sandbox, so the flatpak-spawn detour must stay off.
export MYWHOOSH_NO_FLATPAK_SPAWN=1
# The game's ANT_DLL finds the ANT+ bridge (libusb0.dll) on the Windows PATH.
export WINEPATH="Z:$SHIM${WINEPATH:+;$WINEPATH}"

# dbus-python and PyGObject are installed into /app (the runtime's python3 does
# not carry them).  mywhoosh-ble.sh's clean_env re-applies PYTHONPATH from
# MYWHOOSH_PYTHONPATH, so the helper can import them after the strip.
PYTHONPATH=""
for d in /app/lib/python3.*/site-packages; do
    [ -d "$d" ] || continue
    PYTHONPATH="${PYTHONPATH:+$PYTHONPATH:}$d"
done
export PYTHONPATH
export MYWHOOSH_PYTHONPATH="$PYTHONPATH"

# $XDG_DATA_HOME is the app's own writable directory; create what is needed
# underneath it (mkdir fails with a clear message when it is not writable).
mkdir -p "$DATA" "$HOME" "$WINEPREFIX" || die "cannot write to $DATA"

# ------------------------------------------------------------------- edition
# Two editions in one data directory would be two games in one prefix, which
# the updater refuses ("holds more than one game").  Say so before a 4 GB
# download.
if [ -f "$DATA/edition" ]; then
    have=$(cat "$DATA/edition")
    [ "$have" = "$EDITION" ] || die "this data directory holds MyWhoosh $have, not $EDITION"
else
    echo "$EDITION" > "$DATA/edition"
fi

# ------------------------------------------------------------- exit and signals
# Every way out stops the helper: a normal exit, a failed install, Ctrl-C.  Long
# steps run in the background and are waited for, because bash defers a trap
# until a foreground child returns -- and a 2 GB download is a long time to
# ignore Ctrl-C.
child=
INHIBIT_PID=
# Both run from the traps below, which shellcheck cannot follow.
# shellcheck disable=SC2317,SC2329
cleanup() {
    trap - EXIT
    [ -x "$BLE" ] && "$BLE" stop
    [ -n "$INHIBIT_PID" ] && kill "$INHIBIT_PID" 2>/dev/null
}
# shellcheck disable=SC2317,SC2329
on_signal() {
    say "interrupted"
    # As PID 1, -1 is every other process in the sandbox: the updater, the
    # helper, the game.  The download resumes at the next launch.
    if [ $$ = 1 ]; then kill -TERM -1 2>/dev/null; else [ -n "$child" ] && kill -TERM "$child" 2>/dev/null; fi
    wineserver -k 2>/dev/null
    wait 2>/dev/null
    cleanup
    exit 130
}
trap cleanup EXIT
trap on_signal INT TERM HUP

run() {
    "$@" &
    child=$!
    wait "$child"
    local rc=$?
    child=
    return $rc
}

if [ "${1:-}" = shell ]; then
    shift
    exec bash "$@"
fi

# -------------------------------------------------------------------- prefix
# mshtml= : no Gecko download dialog; the game shows no web content.
# winemenubuilder.exe= : no menu entries or file associations in the sandbox.
export WINEARCH=win64
export WINEDEBUG="${WINEDEBUG:--all}"
export WINEDLLOVERRIDES="mshtml=;winemenubuilder.exe="
if [ ! -f "$WINEPREFIX/system.reg" ]; then
    say "creating the Wine prefix ($(wine --version))"
    run wineboot --init || die "wineboot failed"
    run wineserver -w
fi

# No "Bonjour Service" may run in the prefix: with one, the game takes the
# Bonjour COM path wine-mono cannot handle (bleshim/ENGINEERING.md, "The
# Bonjour gate").  Nothing here installs it; this says so if something did.
if grep -q '^\[System\\\\CurrentControlSet\\\\Services\\\\Bonjour Service\]' "$WINEPREFIX/system.reg" 2>/dev/null; then
    say "WARNING: a \"Bonjour Service\" is registered in this prefix; the game's Bluetooth will not work"
fi

# ---------------------------------------------------- what comes from the app
# The Flatpak is what decides these versions, so a new Flatpak brings them into
# an existing prefix.  Copied only when they differ.
sync_file() { cmp -s "$1" "$2" || cp -f --remove-destination "$1" "$2"; }
mkdir -p "$SHIM"
for f in /app/mywhoosh/bleshim/*; do
    sync_file "$f" "$SHIM/$(basename "$f")"
done
sys32="$WINEPREFIX/drive_c/windows/system32"
wow64="$WINEPREFIX/drive_c/windows/syswow64"
DXVK_DLLS="d3d8 d3d9 d3d10core d3d11 dxgi"
for d in $DXVK_DLLS; do
    sync_file "/app/mywhoosh/dxvk/x64/$d.dll" "$sys32/$d.dll"
    [ -d "$wow64" ] && sync_file "/app/mywhoosh/dxvk/x32/$d.dll" "$wow64/$d.dll"
done
overrides="${DXVK_DLLS// /,}=n,b"
# HD renders with Direct3D 12; as lutris/mywhoosh-hd.yml does, only it gets
# vkd3d-proton, and only the 64-bit DLLs -- the game is.
if [ "$EDITION" = hd ]; then
    for d in d3d12 d3d12core; do sync_file "/app/mywhoosh/vkd3d-proton/x64/$d.dll" "$sys32/$d.dll"; done
    overrides="$overrides;d3d12,d3d12core=n"
fi

# ------------------------------------------------------------------- the game
# A game directory with no manifest is a first launch, or one whose install
# was interrupted: --install picks up the download where it stopped.
if [ ! -f "$GAME/AppxManifest.xml" ]; then
    say "installing MyWhoosh ($EDITION) from the Microsoft Store"
    say "about $([ "$EDITION" = hd ] && echo 9 || echo 4) GB free needed"
    run python3 -I "$SHIM/mywhoosh-update.py" --install "$STORE_ID" "$GAME" ||
        die "the game could not be installed (see above); launch again to resume"
fi

# Updates the game (unless MYWHOOSH_AUTO_UPDATE=0), then starts the helper.
# It never fails: a Bluetooth problem must not keep the game from starting.
run "$BLE" start

# ------------------------------------------------------------------- display
# With --socket=wayland and --socket=fallback-x11, a Wayland session exposes no
# X11: Wine then uses its own Wayland driver.  Wine picks X11 whenever DISPLAY
# is set, so this is the case only when there is none.
[ -n "${WAYLAND_DISPLAY:-}" ] && [ -z "${DISPLAY:-}" ] && say "using Wine's native Wayland driver"

export WINEDLLOVERRIDES="$WINEDLLOVERRIDES;$overrides"
say "starting MyWhoosh ($EDITION)"
cd "$GAME" || die "$GAME is missing"

# ------------------------------------------------------------ screen lock/suspend
# The game under Wine does not inhibit the session, so a ride would end in a
# locked or sleeping machine.  Ask the XDG portal to inhibit idle and suspend
# for the game's duration; cleanup() SIGTERMs it afterwards.
python3 "${MYWHOOSH_INHIBIT:-/app/mywhoosh/inhibit.py}" &
INHIBIT_PID=$!

# MyWhoosh.exe starts the shipping binary and may return before it does, so
# the game is over when the last Wine process is: wineserver -w waits for that.
run wine MyWhoosh.exe
rc=$?
run wineserver -w
say "MyWhoosh exited"
exit $rc
