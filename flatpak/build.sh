#!/usr/bin/env bash
# Build the MyWhoosh Flatpaks.
#
#   ./build.sh              build and install both editions (--user)
#   ./build.sh standard     just MyWhoosh
#   ./build.sh hd           just MyWhoosh HD
#   ./build.sh --bundle     also write flatpak/*.flatpak bundles
#
# Wine is built once into io.github.dj0ulo.MyWhoosh.BaseApp, which the two
# editions use as their base, so this always builds the base app first.
#
# Needs flatpak-builder.  The script installs org.freedesktop.Platform 26.08,
# its SDK and the mingw-w64 extension from Flathub if they are missing.
set -e
cd "$(dirname "$0")"

bundle=0
edition=all
for a in "$@"; do
    case "$a" in
    --bundle) bundle=1 ;;
    standard|hd) edition="$a" ;;
    *) echo "usage: $0 [standard|hd] [--bundle]" >&2; exit 2 ;;
    esac
done

say() { echo "[flatpak] $*"; }

# The runtime, SDK and the mingw-w64 extension (which builds Wine's PE DLLs) are
# build dependencies: make sure they are there, in the user installation (no
# root).  flatpak-builder would pull them too, but saying so early beats a
# failure halfway through the Wine build.
for ref in org.freedesktop.Platform//26.08 org.freedesktop.Sdk//26.08 org.freedesktop.Sdk.Extension.mingw-w64//26.08; do
    flatpak info --user "$ref" >/dev/null 2>&1 || {
        say "installing $ref"
        flatpak install --user -y flathub "$ref"
    }
done

# The base app (Wine) must be installed before the editions can build against
# it, whatever edition is asked for.
say "building the base app (Wine)"
flatpak-builder --force-clean --user --install --install-deps-from=flathub \
    build-baseapp io.github.dj0ulo.MyWhoosh.BaseApp.yml

build_one() {   # <id> <manifest>
    local id="$1" manifest="$2"
    say "building $id"
    flatpak-builder --force-clean --user --install \
        build "$manifest"
    if [ "$bundle" = 1 ]; then
        mkdir -p repo
        flatpak build-export repo build
        flatpak build-bundle repo "$id.flatpak" "$id"
        say "wrote $id.flatpak (needs io.github.dj0ulo.MyWhoosh.BaseApp installed)"
    fi
}

case "$edition" in
all|standard) build_one io.github.dj0ulo.MyWhoosh io.github.dj0ulo.MyWhoosh.yml ;;
esac
case "$edition" in
all|hd) build_one io.github.dj0ulo.MyWhoosh.HD io.github.dj0ulo.MyWhoosh.HD.yml ;;
esac
