#!/usr/bin/env bash
# Check that the launcher asks for the screen to stay on during the game, and
# only then.  docker and systemd-inhibit are stand-ins, and python3 fails, so
# this needs neither a container tool nor a desktop.
#
#   ./test-keep-awake.sh
set -u
cd "$(dirname "$0")" || exit 1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/bin" "$tmp/run"
# A display the launcher accepts: any socket will do.
python3 -c 'import socket, sys; s = socket.socket(socket.AF_UNIX); s.bind(sys.argv[1]); s.close()' "$tmp/run/wayland-0"

# shellcheck disable=SC2016  # expanded by the stand-ins, not here
{
    printf '#!/bin/sh\necho "docker $*" >> "$CALLS"\n' > "$tmp/bin/docker"
    printf '#!/bin/sh\necho "systemd-inhibit $*" >> "$CALLS"\n' > "$tmp/bin/systemd-inhibit"
}
printf '#!/bin/sh\nexit 1\n' > "$tmp/bin/python3"
chmod +x "$tmp/bin/"*

failed=0
# launch [VAR=value ...] [-- launcher arguments]
launch() {
    local vars=()
    while [ $# -gt 0 ] && [ "$1" != -- ]; do vars+=("$1"); shift; done
    [ "${1-}" = -- ] && shift
    : > "$tmp/calls"
    env -u MYWHOOSH_IMAGE -u MYWHOOSH_CONTAINER_ARGS -u MYWHOOSH_KEEP_AWAKE DISPLAY="" \
        PATH="$tmp/bin:$PATH" CALLS="$tmp/calls" XDG_RUNTIME_DIR="$tmp/run" \
        WAYLAND_DISPLAY=wayland-0 MYWHOOSH_NVIDIA=0 MYWHOOSH_SELF_UPDATE=0 \
        MYWHOOSH_CONTAINER_TOOL=docker "${vars[@]}" \
        ./mywhoosh "$@" > "$tmp/out" 2>&1 < /dev/null
}
result() {   # what, 0 if it held
    if [ "$2" = 0 ]; then echo "ok    $1"; else echo "FAIL  $1"; sed 's/^/      /' "$tmp/calls" "$tmp/out"; failed=1; fi
}
not_asked() {
    sleep 0.5
    grep -q '^docker run ' "$tmp/calls" && ! grep -q '^systemd-inhibit ' "$tmp/calls"
    result "$1" $?
}

# The request is made in the background, so it may come after the game's `run`.
launch
for _ in $(seq 50); do grep -q '^systemd-inhibit ' "$tmp/calls" && break; sleep 0.1; done
grep -qE '^systemd-inhibit --what=idle .* tail --pid=[0-9]+ ' "$tmp/calls"
result "the screen is kept on during the game" $?
launch MYWHOOSH_KEEP_AWAKE=0
not_asked "MYWHOOSH_KEEP_AWAKE=0: it is not"
launch -- --shell
not_asked "a shell: it is not"

exit $failed
