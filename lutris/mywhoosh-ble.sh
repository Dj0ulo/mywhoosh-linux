#!/usr/bin/env bash
# The Linux half of the Bluetooth stack, as Lutris drives it.
#
#   mywhoosh-ble.sh check     once, at the end of the install
#   mywhoosh-ble.sh start     Lutris' pre-launch script: updates this
#                             directory to the latest release, then the game,
#                             then starts the helper
#   mywhoosh-ble.sh stop      Lutris' post-exit script
#
# The installer copies this next to blehelper.py inside the game directory and
# points the game's prelaunch_command/postexit_command at it, so a user starts
# MyWhoosh from Lutris and the helper comes and goes with it.  Without the
# helper running the game's Bluetooth simply reads as off -- there is no error
# on screen -- which is why `start` says so out loud instead of failing quietly.
#
# Nothing here ever exits non-zero: a problem with Bluetooth must not stop the
# game from launching, and a problem at install time must not throw away a
# finished download.  Say what is wrong, then get out of the way.
set -u

DIR="$(cd "$(dirname "$0")" && pwd)"
HELPER="$DIR/blehelper.py"
UPDATER="$DIR/mywhoosh-update.py"
STORE_REGISTER="$DIR/register-store.py"
PIDFILE="$DIR/blehelper.pid"
LOG="${MYWHOOSH_SHIM_LOG:-$DIR/session.log}"
PORT="${MYWHOOSH_BLE_PORT:-27019}"
ADAPTER="${MYWHOOSH_BLE_ADAPTER:-auto}"
# The assemblies the game loads instead of WinRT live beside this script, and
# the installer's MONO_PATH is what points mono here -- as a Windows path,
# because that is how mono inside the prefix reads it.
SHIM_DLLS="Windows.dll System.Runtime.WindowsRuntime.dll MyWhooshShim.dll MyWhooshStore.dll"
MONO_DIR="Z:$DIR"
# Where v0.1.0 copied them instead.  Only a prefix with wine-mono installed in
# it ever probed that directory, so an install from then works only if that
# tree is real -- which is what shim_reachable asks.
MONO_TREE="$(dirname "$DIR")/drive_c/windows/mono/mono-2.0/lib"
# Where releases come from, and the key they are signed with.  The key is the
# one in this directory -- the installed release's -- so a new release is
# trusted only if the one already here vouches for it.
REPO_URL="${MYWHOOSH_REPO_URL:-https://github.com/Dj0ulo/mywhoosh-linux}"
SIGNERS="$DIR/allowed_signers"
SIGNER=mywhoosh-release
SIG_NAMESPACE=mywhoosh-linux
# The ANT+ bridge, also beside this script, which the installer's WINEPATH
# puts on the Windows PATH.
ANT_DLL="libusb0.dll"

# ------------------------------------------------------------ the Flatpak case
# Lutris is very often a Flatpak, and its sandbox is no place to reach Bluetooth
# from: the Flathub manifest grants no --socket=system-bus and no
# --system-talk-name=org.bluez, so BlueZ is not merely unauthorised, it is
# absent.  Two other things it does grant make this a detour rather than a wall:
#
#   --talk-name=org.freedesktop.Flatpak  so flatpak-spawn can run the helper on
#                                        the host, with the host's python3 and
#                                        the host's system bus
#   --share=network                      so the host's loopback is the same
#                                        loopback the shim inside Wine dials
#
# Everything that wants Linux rather than the sandbox therefore goes through
# $HOST.  Outside a Flatpak both are empty and the commands run as written.
IN_FLATPAK=0
[ -f /.flatpak-info ] && IN_FLATPAK=1
# A Flatpak of our own grants org.bluez and org.freedesktop.Avahi on the system
# bus, so the helper reaches BlueZ in-sandbox and must not be spawned on the
# host.  MYWHOOSH_NO_FLATPAK_SPAWN=1, set by that Flatpak's launcher, makes this
# read as a native install; the default keeps the Flatpak-Lutris detour, for
# sandboxes that cannot reach BlueZ themselves.
if [ "$IN_FLATPAK" = 1 ] && [ "${MYWHOOSH_NO_FLATPAK_SPAWN:-0}" = 1 ]; then
    IN_FLATPAK=0
fi
HOST=""
HOST_BG=""
if [ "$IN_FLATPAK" = 1 ] && command -v flatpak-spawn >/dev/null 2>&1; then
    HOST="flatpak-spawn --host"
    # --watch-bus so the helper on the host dies with the flatpak-spawn that
    # started it: that process is what the pidfile holds, and killing it is the
    # only handle `stop` has on a process in another namespace.
    HOST_BG="flatpak-spawn --host --watch-bus"
fi

# Lutris hands its pre-launch script the game's own environment, which carries
# the Lutris runtime's LD_LIBRARY_PATH.  The system python3 loading dbus and gi
# against those libraries is a segfault or an ImportError, depending on the
# distribution.  The helper is a Linux program and wants a Linux environment.
clean_env() {
    unset LD_PRELOAD LD_LIBRARY_PATH PYTHONHOME
    # dbus-python and PyGObject live in the Flatpak's /app, which the runtime's
    # python3 sees only through PYTHONPATH.  MYWHOOSH_PYTHONPATH (set by the
    # launcher there) survives the strip; under Lutris it is unset, so the
    # game's own PYTHONPATH is still removed.
    if [ -n "${MYWHOOSH_PYTHONPATH:-}" ]; then
        PYTHONPATH="$MYWHOOSH_PYTHONPATH"
        export PYTHONPATH
    else
        unset PYTHONPATH
    fi
}

# Is something already serving the port?  Asked of /proc rather than by
# connecting to it: the helper serves one client at a time and a new connection
# drops the old one, so a probe would unsubscribe the sensors of a game that is
# already riding.  /proc/net/tcp lists the listening socket as 0100007F:<port>
# in state 0A, and needs no tool the distribution might not have.  A Flatpak
# shares the host's network namespace, so this is the same table there.
port_open() {
    local hex
    hex=$(printf '0100007F:%04X' "$PORT")
    grep -qi " $hex .* 0A " /proc/net/tcp 2>/dev/null
}

say() { echo "[mywhoosh-ble] $*"; }

# Both at install time and at launch: the same questions, asked of the machine
# rather than of the user.
deps_report() {
    local ok=0 ver selected err

    if [ "$IN_FLATPAK" = 1 ]; then
        if [ -n "$HOST" ]; then
            say "ok    Flatpak Lutris -- the helper runs on the host, via flatpak-spawn"
        else
            say "MISSING flatpak-spawn inside this Flatpak"
            say "      the sandbox cannot reach BlueZ itself, and without"
            say "      flatpak-spawn there is no way out to the host that can."
            say "      A distro package of Lutris has no such problem."
            ok=1
        fi
    fi

    if ver=$($HOST python3 -V 2>&1); then
        say "ok    python3 ($ver)"
    else
        say "MISSING python3 -- the helper cannot run at all"
        ok=1
    fi

    local missing=""
    $HOST python3 -c "import dbus" 2>/dev/null || missing="$missing dbus-python"
    $HOST python3 -c "import gi; gi.require_version('GLib','2.0')" 2>/dev/null || missing="$missing PyGObject"
    if [ -z "$missing" ]; then
        say "ok    python dbus + PyGObject"
    else
        say "MISSING python modules:$missing"
        # Nearly always already there, since a distro package of Lutris depends
        # on both.  Worth naming anyway: a Flatpak Lutris pulls in neither, and
        # the host it spawns the helper on may have neither either.
        say "      Debian/Ubuntu:  sudo apt install python3-dbus python3-gi"
        say "      Fedora:         sudo dnf install python3-dbus python3-gobject"
        say "      Arch:           sudo pacman -S python-dbus python-gobject"
        ok=1
    fi

    # Use the helper's selection logic on the host, including under Flatpak.
    # Preserve explicit overrides; auto selects again at every game launch.
    # Only stdout is the answer: anything on stderr (a warning, flatpak-spawn
    # chatter) must not end up in --adapter, and a traceback is one line too many.
    err=$(mktemp)
    if selected=$($HOST python3 "$HELPER" --check-adapter --adapter "$ADAPTER" 2>"$err") \
       && [ -n "$selected" ]; then
        ADAPTER="$selected"
        say "ok    BlueZ adapter $ADAPTER"
    else
        say "WARN  $(tail -n 1 "$err")"
        say "      check with:  bluetoothctl list  /  bluetoothctl power on"
        say "      another adapter: set MYWHOOSH_BLE_ADAPTER in Lutris' environment variables"
        ok=1
    fi
    rm -f "$err"

    # Network devices -- controllers such as BikeControl (OpenBikeControl)
    # and Wahoo trainers on Direct Connect -- are found over mDNS by
    # avahi-daemon.  Optional: Bluetooth needs none of it, so this never fails
    # the check, it only says what will not be found.
    if $HOST python3 -c "import dbus, sys; sys.exit(0 if dbus.SystemBus().name_has_owner('org.freedesktop.Avahi') else 1)" 2>/dev/null; then
        say "ok    avahi-daemon (BikeControl, and Wahoo trainers on Direct Connect)"
    else
        say "note  no avahi-daemon -- Bluetooth is unaffected, but network devices"
        say "      (BikeControl, a KICKR on Direct Connect) will not be found.  It is"
        say "      usually the avahi-daemon package, enabled with:"
        say "      sudo systemctl enable --now avahi-daemon"
    fi

    # An ANT+ USB stick is optional, and most players have none: say nothing
    # unless one is plugged in.  The kernel makes it a serial device that is
    # root:dialout 0660, which the game cannot open without the udev rule.
    local stick
    for stick in /dev/serial/by-id/*Dynastream*; do
        [ -e "$stick" ] || continue
        if [ -r "$stick" ] && [ -w "$stick" ]; then
            say "ok    ANT+ stick $(basename "$stick")"
        else
            say "note  ANT+ stick found, but you cannot open it -- the game will not see it."
            say "      The one-line udev rule is at $ANT_HELP"
            say "      Replug the stick after adding it."
        fi
        ant_report
        break
    done

    return $ok
}

ANT_HELP="https://github.com/Dj0ulo/mywhoosh-linux/blob/main/TROUBLESHOOTING.md#ant-usb-stick"

# The bridge is found on the Windows PATH, which comes after the game's own
# directory and system32 -- so another libusb0.dll in either (a game update, a
# Garmin installer run in this prefix) wins over it without a word.
ant_report() {
    if [ ! -f "$DIR/$ANT_DLL" ]; then
        say "note  this install predates ANT+ support ($DIR/$ANT_DLL is missing)."
        say "      Reinstall from Lutris to use the stick."
        return
    fi
    local other root
    root="$(dirname "$DIR")/drive_c"
    other=$(find "$root"/windows/system32 "$root"/MyWhoosh*/MyWhoosh/Binaries/Win64 \
                 -maxdepth 1 -iname "$ANT_DLL" 2>/dev/null | head -1)
    if [ -n "$other" ]; then
        say "note  $other"
        say "      is found before the ANT+ bridge, so the game will not see the stick."
        say "      Rename or remove it if nothing else in this prefix needs it."
    fi
}

# Will ANT_DLL find the bridge?  Asked at launch, like shim_reachable: an
# install from before ANT+ support has no WINEPATH.  Only worth saying with a
# stick plugged in.
ant_reachable() {
    local stick
    for stick in /dev/serial/by-id/*Dynastream*; do
        [ -e "$stick" ] || continue
        [ -f "$DIR/$ANT_DLL" ] || return 0   # ant_report already said so
        case ";${WINEPATH:-};" in *";$MONO_DIR;"*) return 0 ;; esac
        say "note  ANT+ stick plugged in, but WINEPATH does not name $MONO_DIR,"
        say "      so the game will not find the ANT+ bridge.  Add WINEPATH=$MONO_DIR"
        say "      to this game's environment variables in Lutris, or reinstall."
        return 0
    done
}

# Will mono find the shim when the game starts?  Asked at launch, of the
# game's own environment: either MONO_PATH names this directory, or this is an
# install from before MONO_PATH whose prefix really has wine-mono in it.
shim_reachable() {
    case ";${MONO_PATH:-};" in *";$MONO_DIR;"*) return 0 ;; esac
    [ -f "$MONO_TREE/mono/4.5/mscorlib.dll" ] && [ -f "$MONO_TREE/Windows.dll" ]
}

# The game refuses to start once the Store has a newer build, and nothing else
# in a Lutris install can update it.  The updater checks in a fraction of a
# second, shows its own progress when there is something to download, and
# leaves the installed game whole whatever happens -- so whatever it returns,
# the launch goes on.  It finds the game (MyWhoosh or MyWhooshHD) itself.
update_game() {
    case "${MYWHOOSH_AUTO_UPDATE:-1}" in
    0|no|false|off)
        say "game updates are off (MYWHOOSH_AUTO_UPDATE=$MYWHOOSH_AUTO_UPDATE)" | tee -a "$LOG"
        return ;;
    esac
    if [ ! -f "$UPDATER" ]; then
        say "no game updater in $DIR -- reinstall to get one" | tee -a "$LOG"
        return
    fi
    python3 -I "$UPDATER" "$(dirname "$DIR")" ||
        say "starting the installed game as it is" | tee -a "$LOG"
}

# MyWhoosh 6.4+ activates Windows.Services.Store.StoreContext at startup and
# crashes when Wine has no such class.  ../storeshim's MyWhooshStore.dll is
# one, and this points the prefix's registry at it -- every launch, because it
# costs nothing when already done and a moved prefix needs the new path.
register_store() {
    if [ ! -f "$STORE_REGISTER" ]; then
        say "no $STORE_REGISTER -- MyWhoosh 6.4 and later will crash at startup; reinstall" | tee -a "$LOG"
        return
    fi
    python3 -I "$STORE_REGISTER" "$(dirname "$DIR")" "$DIR/MyWhooshStore.dll" 2>&1 | tee -a "$LOG"
}

# ------------------------------------------------------- updating this directory
# Everything here -- the shim, the helper, this script, the game updater -- is
# one release archive, and so is updated as one: at launch, before the helper
# starts and before mono has loaded anything, while nothing here is open.
#
#   - the latest release is what github.com/.../releases/latest redirects to:
#     one HEAD request, no API, no token, no rate limit worth the name;
#   - only a newer v-tag than MANIFEST's replaces it: a local build (debug.sh,
#     named after its commit) is left alone, and a deleted release is never a
#     downgrade;
#   - the archive must carry a signature from the key in *this* directory, and
#     match its own MANIFEST's hashes;
#   - it is unpacked beside this directory, on the same filesystem, and swapped
#     in by two renames, so there is never half a release.  The logs move over.
#   - then the new release's own `start` runs, in place of the rest of this one.
#
# What does not live here is not updated: the installer's own settings
# (MONO_PATH, the pre-launch hooks, the runner) change only with a reinstall.
# Any failure leaves the installed release as it was, and the launch goes on.
installed_version() { sed -n 's/^version  *//p' "$DIR/MANIFEST" 2>/dev/null | head -1; }

# Is release tag $1 newer than $2?
newer() { [ "$1" != "$2" ] && [ "$(printf '%s\n%s\n' "$1" "$2" | sort -V | tail -1)" = "$1" ]; }

latest_release() {
    local url
    url=$($HOST curl -fsSIL -o /dev/null -w '%{url_effective}' \
          --connect-timeout 5 --max-time 15 "$REPO_URL/releases/latest" 2>/dev/null) || return 1
    case "$url" in */releases/tag/v[0-9]*) echo "${url##*/}" ;; *) return 1 ;; esac
}

log() { say "$*" | tee -a "$LOG"; }

update_self() {
    case "${MYWHOOSH_SELF_UPDATE:-1}" in
    0|no|false|off)
        log "Bluetooth stack updates are off (MYWHOOSH_SELF_UPDATE=$MYWHOOSH_SELF_UPDATE)"
        return ;;
    esac
    local have latest name stage f
    have=$(installed_version)
    case "$have" in
    v[0-9]*) ;;
    *) log "Bluetooth stack ${have:-of unknown version} is not a release -- not updating it"; return ;;
    esac
    if [ ! -f "$SIGNERS" ]; then
        log "no release key in $DIR -- reinstall to get updates"
        return
    fi
    # Under Flatpak these run on the host, like the helper: the sandbox may
    # have neither, and the paths here are valid on both sides.
    for f in curl ssh-keygen; do
        if ! $HOST sh -c "command -v $f" >/dev/null 2>&1; then
            log "no $f on this machine -- cannot update the Bluetooth stack ($have)"
            return
        fi
    done
    if ! latest=$(latest_release); then
        log "could not reach GitHub -- keeping the Bluetooth stack at $have"
        return
    fi
    newer "$latest" "$have" || return 0

    log "updating the Bluetooth stack: $have -> $latest"
    name="mywhoosh-bleshim-$latest"
    stage="$(dirname "$DIR")/.$(basename "$DIR").update"
    rm -rf "$stage"
    mkdir -p "$stage/new" || { log "cannot write $stage -- keeping $have"; return; }
    fail() { log "$1 -- keeping $have"; rm -rf "$stage"; }

    for f in "$name.tar.gz" "$name.tar.gz.sig"; do
        $HOST curl -fsSL --connect-timeout 5 --max-time 300 -o "$stage/$f" \
            "$REPO_URL/releases/download/$latest/$f" || { fail "could not download $f"; return; }
    done
    $HOST ssh-keygen -Y verify -f "$SIGNERS" -I "$SIGNER" -n "$SIG_NAMESPACE" \
        -s "$stage/$name.tar.gz.sig" < "$stage/$name.tar.gz" >> "$LOG" 2>&1 ||
        { fail "$name.tar.gz is not signed by the release key"; return; }
    tar -xzf "$stage/$name.tar.gz" -C "$stage/new" --strip-components=1 2>> "$LOG" ||
        { fail "could not unpack $name.tar.gz"; return; }
    [ "$(sed -n 's/^version  *//p' "$stage/new/MANIFEST" 2>/dev/null)" = "$latest" ] ||
        { fail "$name.tar.gz holds no $latest"; return; }
    (cd "$stage/new" && grep -E '^[0-9a-f]{64}  ' MANIFEST | sha256sum -c --quiet --strict) >> "$LOG" 2>&1 ||
        { fail "$name.tar.gz does not match its MANIFEST"; return; }
    [ -x "$stage/new/mywhoosh-ble.sh" ] || { fail "$name.tar.gz has no mywhoosh-ble.sh"; return; }

    # The swap.  Between the two renames there is no $DIR -- and no pre-launch
    # script for Lutris to run -- for as long as one rename takes.
    sync
    if ! mv -T "$DIR" "$stage/old"; then
        fail "could not move $DIR aside"; return
    fi
    if ! mv -T "$stage/new" "$DIR"; then
        # $stage/old is the only copy of the installed release: it is not
        # fail's to delete unless it is back where it belongs.
        if mv -T "$stage/old" "$DIR"; then
            fail "could not move $latest into place"
        else
            log "could not move $latest into place, nor $have back -- it is in $stage/old; move it to $DIR"
        fi
        return
    fi
    for f in session.log session.log.prev; do
        [ -f "$stage/old/$f" ] && mv -f "$stage/old/$f" "$DIR/$f"
    done
    # This script's own file goes with the rest; bash keeps reading the open
    # one, and the exec below never returns to it.  Out of the directory being
    # deleted first: the new `start` goes back into $DIR itself.
    cd / && rm -rf "$stage"
    # execfail: a failed exec returns here to be logged instead of ending
    # the script without a word.
    shopt -s execfail
    # shellcheck disable=SC2093  # execfail, just above
    MYWHOOSH_SHIM_UPDATED="$have" exec "$DIR/mywhoosh-ble.sh" start
    log "could not start $DIR/mywhoosh-ble.sh"
}

notify() {
    # Through the host as well: the Flatpak runtime may have no notify-send,
    # and the manifest asks for no notification name on the session bus.
    $HOST notify-send -a MyWhoosh -u critical "MyWhoosh: no Bluetooth" "$1" 2>/dev/null
    say "$1"
}

case "${1:-}" in
check)
    clean_env
    # Into the log as well: Lutris shows an install step's output to nobody
    # once the install has finished, and this is where a user looks afterwards.
    exec > >(tee -a "$LOG") 2>&1
    say "checking the Bluetooth setup"
    for dll in $SHIM_DLLS; do
        if [ -f "$DIR/$dll" ]; then
            say "ok    $dll"
        else
            say "MISSING $DIR/$dll"
        fi
    done
    [ -x "$HELPER" ] || chmod +x "$HELPER" 2>/dev/null
    [ -f "$HELPER" ] || say "MISSING $HELPER"

    if deps_report; then
        say "ready -- start MyWhoosh from Lutris and pair your trainer in the game"
    else
        say "the game will run, but it will report Bluetooth as off until the above is fixed"
    fi
    exit 0
    ;;

start)
    clean_env
    # Lutris starts this in the game's directory, which an update replaces:
    # left there, every command after it would run in a deleted directory,
    # and flatpak-spawn hands that cwd on to the host.
    cd "$DIR" || cd /
    # Rotate before starting, but only if we are the ones starting: a helper
    # already running holds the old file open, and renaming it underneath would
    # send the rest of its output to a file named .prev.
    # Not the Bluetooth stack either: that helper is one of its builds, and
    # very likely talking to a game that loaded another.
    if port_open; then
        say "a helper is already listening on 127.0.0.1:$PORT -- leaving it alone"
        update_game
        register_store
        exit 0
    fi

    if [ -n "${MYWHOOSH_SHIM_UPDATED:-}" ]; then
        # The previous release's `start` has rotated the log, updated this
        # directory and handed over.
        log "updated the Bluetooth stack: $MYWHOOSH_SHIM_UPDATED -> $(installed_version)"
        unset MYWHOOSH_SHIM_UPDATED
    else
        # One log per run, with the previous one kept: the interesting failures
        # (a sensor that never appears) are read after quitting the game.
        [ -f "$LOG" ] && mv -f "$LOG" "$LOG.prev" 2>/dev/null
        say "log: $LOG"
        update_self
    fi
    update_game
    register_store

    # Not a Bluetooth problem but a fatal one: without the shim the game dies
    # at its first Bluetooth call, with a TypeLoadException naming `Windows`.
    if ! shim_reachable; then
        notify "mono will not find the Bluetooth shim -- add MONO_PATH=$MONO_DIR to this game's environment variables in Lutris, or reinstall"
    fi
    ant_reachable | tee -a "$LOG"

    if [ ! -f "$HELPER" ]; then
        notify "the Bluetooth helper is missing ($HELPER)"
        exit 0
    fi

    if ! deps_report >> "$LOG" 2>&1; then
        sed -n 's/^/  /p' "$LOG" >&2
        notify "Bluetooth support is not set up on this machine -- see $LOG"
        exit 0
    fi

    # shellcheck disable=SC2086  # HOST_BG is a command prefix, or nothing
    setsid nohup $HOST_BG python3 "$HELPER" -v --port "$PORT" --adapter "$ADAPTER" \
        >> "$LOG" 2>&1 < /dev/null &
    echo $! > "$PIDFILE"

    # The shim retries the connection every 5 s, so a slow start is survivable;
    # waiting here is only so that a helper which dies immediately is reported
    # now rather than looking like a trainer that will not pair.
    for _ in $(seq 40); do
        port_open && { say "helper up on 127.0.0.1:$PORT (pid $(cat "$PIDFILE"))"; exit 0; }
        kill -0 "$(cat "$PIDFILE")" 2>/dev/null || break
        sleep 0.25
    done

    rm -f "$PIDFILE"
    notify "the Bluetooth helper failed to start -- see $LOG"
    tail -5 "$LOG" >&2 2>/dev/null
    exit 0
    ;;

stop)
    # Only what we started: a helper someone is running by hand in a terminal
    # has no pidfile here and is none of our business.  Under Flatpak the pid is
    # the flatpak-spawn that carries the helper, which --watch-bus ties to it.
    if [ -f "$PIDFILE" ]; then
        pid=$(cat "$PIDFILE")
        kill "$pid" 2>/dev/null && say "stopped the helper (pid $pid)"
        for _ in $(seq 20); do kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
        kill -9 "$pid" 2>/dev/null
        rm -f "$PIDFILE"
    fi
    exit 0
    ;;

*)
    echo "usage: $0 check|start|stop" >&2
    exit 0
    ;;
esac
