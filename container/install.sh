#!/bin/sh
# Install the MyWhoosh container launcher:
#
#   curl -fsSL https://github.com/Dj0ulo/mywhoosh-linux/releases/latest/download/install.sh | sh
#
# Puts `mywhoosh` in ~/.local/bin and pulls its image, so the first launch
# starts at the game's download rather than the image's.  Needs no root: the
# launcher runs everything in podman or docker, which you install yourself.
#
#   MYWHOOSH_BIN_DIR=<dir>   install the launcher there instead
#   MYWHOOSH_NO_PULL=1       do not pull the image now (the first launch will)
#
# POSIX sh, not bash: `| sh` is dash on Debian and Ubuntu.  The body is one
# function called on the last line, so a download cut short runs nothing.

# The release this script was published with.  `dist.sh --release` bumps this
# line: the launcher installed is the one from the same release, never a newer
# one this script has not been tested with.
shim_release=v0.2.2

main() {
    set -eu
    say()  { echo "[mywhoosh] $*" >&2; }
    die()  { echo "[mywhoosh] $*" >&2; exit 1; }
    have() { command -v "$1" >/dev/null 2>&1; }

    [ "$(id -u)" != 0 ] || die "run this as yourself, not as root: the launcher runs the game as the user who starts it"
    [ "$(uname -s)" = Linux ] || die "this is for Linux"
    have curl || die "curl is not installed"

    if ! have podman && ! have docker; then
        say "neither podman nor docker is installed.  Install one, then run this again:"
        say "    Debian, Ubuntu, Mint:  sudo apt install podman"
        say "    Fedora:                sudo dnf install podman"
        say "    Arch:                  sudo pacman -S podman"
        exit 1
    fi

    bin="${MYWHOOSH_BIN_DIR:-$HOME/.local/bin}"
    url="https://github.com/Dj0ulo/mywhoosh-linux/releases/download/$shim_release/mywhoosh"
    mkdir -p "$bin"
    # Downloaded beside the target and renamed into place, so a failed download
    # never leaves a broken launcher where a working one was.
    tmp="$bin/.mywhoosh.$$"
    trap 'rm -f "$tmp"' EXIT
    say "installing the launcher ($shim_release) in $bin/mywhoosh"
    curl -fsSL -o "$tmp" "$url" || die "could not download $url"
    chmod +x "$tmp"
    mv -f "$tmp" "$bin/mywhoosh"

    if [ "${MYWHOOSH_NO_PULL:-0}" != 1 ]; then
        say "pulling the image (about 1 GB, once)"
        "$bin/mywhoosh" --pull || say "the pull failed; the first launch will try again"
    fi

    case ":$PATH:" in
    *":$bin:"*) run=mywhoosh ;;
    *)          run="$bin/mywhoosh"
                say "$bin is not in your PATH: add it, or run the launcher by its full path" ;;
    esac
    say ""
    say "done.  Start MyWhoosh with:   $run"
    say "             MyWhoosh HD:     $run --hd"
    say "The first launch downloads the game (about 2 GB, 4.5 GB for HD) into a container volume."
}

main "$@"
