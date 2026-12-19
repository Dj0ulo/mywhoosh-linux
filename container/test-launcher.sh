#!/usr/bin/env bash
# Check which volume, container name and image cleanup the launcher chooses for
# several users of one PC.  docker, podman and id are stand-ins, so this needs
# neither a container tool nor a second user.
#
#   ./test-launcher.sh
set -u
cd "$(dirname "$0")" || exit 1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/bin" "$tmp/run"

# The stand-ins.  What exists is in the environment: VOLUMES ("name:owner ..."),
# TAGS, RUNNING.  Every call is logged, and the game's `run` does only that.
cat > "$tmp/bin/docker" <<'FAKE'
#!/usr/bin/env bash
echo "$*" >> "$CALLS"
case "$1 ${2-}" in
"version "*)       [ -z "${NO_ACCESS:-}" ] || { echo "permission denied while trying to connect" >&2; exit 1; } ;;
"volume inspect")  for v in $VOLUMES; do [ "${v%%:*}" = "$3" ] && exit 0; done; exit 1 ;;
"volume ls")       for v in $VOLUMES; do echo "${v%%:*}"; done ;;
"image ls")        printf '%s\n' $TAGS ;;
"ps "*)            printf '%s\n' $RUNNING ;;
"run "*)
    case "$*" in *"--entrypoint sh"*)
        [ -z "${PROBE_FAILS:-}" ] || exit 125
        for v in $VOLUMES; do case "$*" in *"-v ${v%%:*}:/data:ro"*) echo "${v#*:}" ;; esac; done ;;
    esac ;;
esac
exit 0
FAKE
cp "$tmp/bin/docker" "$tmp/bin/podman"
cat > "$tmp/bin/id" <<'FAKE'
#!/bin/sh
case "$1" in -un) echo "user$FAKE_UID" ;; *) echo "$FAKE_UID" ;; esac
FAKE
chmod +x "$tmp/bin/"*
# A display the launcher accepts: any socket will do.
python3 -c 'import socket, sys; s = socket.socket(socket.AF_UNIX); s.bind(sys.argv[1]); s.close()' "$tmp/run/wayland-0"

failed=0
# launch <uid> <tool> [VAR=value ...] [-- launcher arguments]
launch() {
    local who="$1" tool="$2" vars=(); shift 2
    while [ $# -gt 0 ] && [ "$1" != -- ]; do vars+=("$1"); shift; done
    [ "${1-}" = -- ] && shift
    : > "$tmp/calls"
    env -u DISPLAY -u MYWHOOSH_IMAGE -u MYWHOOSH_CONTAINER_ARGS -u MYWHOOSH_LAUNCHER_UPDATED \
        PATH="$tmp/bin:$PATH" CALLS="$tmp/calls" FAKE_UID="$who" VOLUMES="" TAGS="" RUNNING="" \
        XDG_RUNTIME_DIR="$tmp/run" WAYLAND_DISPLAY=wayland-0 MYWHOOSH_NVIDIA=0 \
        MYWHOOSH_SELF_UPDATE=0 MYWHOOSH_CONTAINER_TOOL="$tool" "${vars[@]}" \
        ./mywhoosh "$@" > "$tmp/out" 2>&1 < /dev/null
    rc=$?
}
result() {   # what, 0 if it held
    if [ "$2" = 0 ]; then echo "ok    $1"; else echo "FAIL  $1"; sed 's/^/      /' "$tmp/calls" "$tmp/out"; failed=1; fi
}
# The game's own `run`, with this container name and volume.
game()       { grep -qE -- "^run --rm --name $2 -v $3:/data " "$tmp/calls"; result "$1" $?; }
called()     { grep -qxF -- "$2" "$tmp/calls"; result "$1" $?; }
not_called() { ! grep -qF -- "$2" "$tmp/calls"; result "$1" $?; }
printed()    { grep -qF -- "$2" "$tmp/out"; result "$1" $?; }
refused()    { [ "$rc" != 0 ] && ! grep -q -- '--name' "$tmp/calls"; result "$1" $?; }

repo=ghcr.io/dj0ulo/mywhoosh-linux

launch 1000 docker
game "docker: a new user's names carry the uid" mywhoosh-standard-1000 mywhoosh-standard-1000
called "docker: their volume is created" "volume create mywhoosh-standard-1000"
launch 1000 docker -- --hd
game "docker: HD too" mywhoosh-hd-1000 mywhoosh-hd-1000

launch 1000 docker VOLUMES="mywhoosh-standard:1000"
game "old volume: its owner keeps it" mywhoosh-standard-1000 mywhoosh-standard
not_called "old volume: nothing is created" "volume create"
launch 1001 docker VOLUMES="mywhoosh-standard:1000"
game "old volume: another user gets their own" mywhoosh-standard-1001 mywhoosh-standard-1001
launch 1000 docker VOLUMES="mywhoosh-standard:none"
game "old volume with no prefix: not used" mywhoosh-standard-1000 mywhoosh-standard-1000
launch 1001 docker VOLUMES="mywhoosh-standard:1000 mywhoosh-standard-1001:1001"
game "own volume there already: used" mywhoosh-standard-1001 mywhoosh-standard-1001
not_called "own volume there already: the old one is not looked at" "--entrypoint sh"
launch 1001 docker VOLUMES="mywhoosh-standard:1000" PROBE_FAILS=1
refused "old volume that cannot be read: no launch"

launch 1000 podman VOLUMES="mywhoosh-standard:1000"
game "podman: names unchanged" mywhoosh-standard mywhoosh-standard

launch 1000 docker NO_ACCESS=1
refused "no access to docker: no launch"
printed "no access to docker: says what to do" "usermod -aG docker user1000"

launch 1000 docker RUNNING="mywhoosh-hd-1001"
printed "another user playing: a warning" "another user is running MyWhoosh"
game "another user playing: launches anyway" mywhoosh-standard-1000 mywhoosh-standard-1000
launch 1000 docker RUNNING="mywhoosh-hd-1000"
! grep -q "another user" "$tmp/out"
result "own other edition running: no warning" $?

# After an update from v0.2.0 (this launcher's own release is newer).
launch 1000 docker MYWHOOSH_LAUNCHER_UPDATED=v0.2.0 TAGS="v0.2.0 v0.1.9" VOLUMES="mywhoosh-standard:1000 mywhoosh-hd-1000:1000"
called "update, only user: the replaced image goes" "image rm $repo:v0.2.0"
for other in mywhoosh-hd-1001:1001 mywhoosh-hd:1001; do
    launch 1000 docker MYWHOOSH_LAUNCHER_UPDATED=v0.2.0 TAGS="v0.2.0 v0.1.9 mine" VOLUMES="mywhoosh-standard-1000:1000 $other"
    not_called "update, other user's ${other%:*}: the replaced image stays" "image rm $repo:v0.2.0"
    called "update, other user's ${other%:*}: an older one goes" "image rm $repo:v0.1.9"
    not_called "update, other user's ${other%:*}: other tags stay" "image rm $repo:mine"
done

exit $failed
