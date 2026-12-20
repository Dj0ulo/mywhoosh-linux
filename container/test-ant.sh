#!/usr/bin/env bash
# Check that an ANT+ stick reaches the bridge in the container, with a pty pair
# standing in for the stick: no hardware needed.
#
#   ./test-ant.sh <image>                     e.g. mywhoosh-linux:<version> from ./build.sh
#   MYWHOOSH_CONTAINER_TOOL=docker ./test-ant.sh <image>
#
# The launcher builds the command (--dry-run), with MYWHOOSH_TEST_BY_ID pointing
# it at a fake by-id link to the pty.  In the container, ../antbridge's
# antprobe.exe then finds libusb0.dll on the entrypoint's WINEPATH and the stick
# under /dev/serial/by-id, and sends bytes both ways.  The image's own
# libusb0.dll is the one tested.
#
# What the command is changed in: a throwaway volume and container name, never
# the game's; and, under docker only, the stick is bind-mounted rather than
# passed with --device.  docker makes its own device node, and a pty opens only
# through the devpts it lives in (EIO otherwise) -- a real stick, a ttyUSB, has
# no such limit, but this test cannot show that docker --device works with one.
#
# Needs socat and MinGW-w64 or clang + lld (../antbridge/build.sh).
set -u
cd "$(dirname "$0")" || exit 1
image="${1:?usage: $0 <image>}"
command -v socat >/dev/null || { echo "test-ant.sh needs socat" >&2; exit 1; }
../antbridge/build.sh >/dev/null || exit 1
probe="$PWD/../antbridge/build/antprobe.exe"

tmp="$(mktemp -d)"
volume=mywhoosh-test-ant
cleanup() {
    kill "$socat" 2>/dev/null
    [ -n "${tool:-}" ] && "$tool" volume rm -f "$volume" >/dev/null 2>&1
    rm -rf "$tmp"
}
trap cleanup EXIT

socat pty,raw,echo=0,link="$tmp/stick" pty,raw,echo=0,link="$tmp/peer" &
socat=$!
for _ in $(seq 50); do [ -e "$tmp/stick" ] && [ -e "$tmp/peer" ] && break; sleep 0.1; done
mkdir "$tmp/by-id"
ln -s "$(readlink "$tmp/stick")" "$tmp/by-id/usb-Dynastream_Innovations_ANT_USB-m_Stick_test-if00-port0"

# The peer and the probe are bind mounts under either tool: the peer is the
# test's own end, not something the launcher passes.  The probe alone, not its
# directory: Windows looks beside the .exe before PATH, and ../antbridge/build
# has a libusb0.dll of its own.
out=$(MYWHOOSH_TEST_BY_ID="$tmp/by-id" MYWHOOSH_NVIDIA=0 MYWHOOSH_IMAGE="$image" \
      MYWHOOSH_CONTAINER_ARGS="-v $(readlink "$tmp/peer"):/dev/antpeer -v $probe:/probe/antprobe.exe:ro" \
      ./mywhoosh --shell --dry-run) || { echo "the launcher failed" >&2; exit 1; }
eval "cmd=($out)"
tool=${cmd[0]}

for i in "${!cmd[@]}"; do
    case "${cmd[$i]}" in
    mywhoosh-standard*:/data) cmd[i]="$volume:/data" ;;
    mywhoosh-standard*)       cmd[i]="$volume" ;;
    *:/dev/serial/by-id/*)
        echo "launcher: ${cmd[i-1]} ${cmd[$i]}"
        [ "$tool" = docker ] && [ "${cmd[i-1]}" = --device ] && cmd[i-1]=-v ;;
    esac
done
printf '%s\n' "${cmd[@]}" | grep -q '/dev/serial/by-id/' ||
    { echo "FAIL  the launcher did not pass the stick in" >&2; exit 1; }
"$tool" volume rm -f "$volume" >/dev/null 2>&1

# shell mode skips the launch's own steps, so this does the two the probe
# needs: the shim directory from the image, and a prefix.  Single-quoted: it
# expands in the container, not here.
# shellcheck disable=SC2016
"${cmd[@]}" -c '
set -o pipefail
echo "WINEPATH=$WINEPATH"
mkdir -p "$WINEPREFIX/bleshim" && cp /opt/mywhoosh/bleshim/* "$WINEPREFIX/bleshim/"
export WINEDEBUG=-all
wineboot --init >/dev/null 2>&1; wineserver -w
"$WINEPREFIX/bleshim/mywhoosh-ble.sh" check 2>&1 | grep -i "ant+"
wine /probe/antprobe.exe | tee /tmp/probe.out; rc=$?
grep antbridge "$MYWHOOSH_SHIM_LOG" 2>/dev/null
# The bridge from the image, found through WINEPATH -- not one from elsewhere.
grep -qF "from Z:\\data\\prefix\\bleshim\\libusb0.dll" /tmp/probe.out ||
    { echo "FAIL  libusb0.dll was not the one in the shim directory"; rc=1; }
exit $rc
'
