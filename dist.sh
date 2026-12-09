#!/usr/bin/env bash
# Build the Bluetooth stack and pack it as the release archive the Lutris
# installer downloads.
#
#   ./dist.sh                  build and pack into build/
#   ./dist.sh --release v2     ... and publish it as a GitHub release
#
# The installer runs on a machine with no Mono compiler and no checkout, so it
# fetches one archive: the three assemblies, the ANT+ bridge, the Linux-side
# helper, and the script that runs it.  One archive on purpose -- the helper
# and the shim inside the prefix speak a private protocol over loopback, and
# fetching them separately is how they end up being different builds of it.
#
# The game updater (lutris/mywhoosh-update.py) resolves downloads with the
# Microsoft Store downloader the installer uses, so a copy ships beside it --
# pinned, because it runs on every machine with an update to fetch.  Bump both
# lines together, after reading the new commit.
DOWNLOADER_COMMIT=4dbdee1ed08e3c24ff34a41fa92f3407188a24ad
DOWNLOADER_SHA256=01a524cdc2bd48863da4f86eb9eebb2b9f0f061eef32ef9f983d2ac92b63a7b9
#
# Releases are signed, because installs update themselves to the latest one at
# launch (lutris/mywhoosh-ble.sh, container/mywhoosh) and check it against the
# key in allowed_signers first.  The private half signs here:
#
#   MYWHOOSH_RELEASE_KEY  default ~/.ssh/mywhoosh-release
#
# Env overrides: GAME_LIBS (passed through to bleshim/build.sh, which checks the
# shim's surface against the game's own metadata -- worth setting, since a
# missing member is a MissingMethodException in the middle of a ride).
set -e
cd "$(dirname "$0")"

tag=
case "${1-}" in
    "")        ;;
    --release) tag="${2-}" ;;
    *)         echo "usage: ./dist.sh [--release <tag>]" >&2; exit 2 ;;
esac
if [ "${1-}" = "--release" ] && [ -z "$tag" ]; then
    echo "usage: ./dist.sh --release <tag>" >&2
    exit 2
fi

# Unreleased builds are named after the commit they came from, so an archive
# lying around in build/ can still be identified a month later.
commit="$(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
git diff --quiet 2>/dev/null || commit="$commit+dirty"
version="${tag:-$commit}"

# The launcher carries the public key itself (it is one file on the user's
# machine), so the two copies must agree: a launcher with another key would
# refuse every update after it.
signers="$(cat allowed_signers)"
if ! grep -qxF "release_signers='$signers'" container/mywhoosh; then
    echo "container/mywhoosh's release_signers is not allowed_signers' line" >&2
    exit 1
fi
key="${MYWHOOSH_RELEASE_KEY:-$HOME/.ssh/mywhoosh-release}"
if [ -n "$tag" ] && [ ! -f "$key" ]; then
    echo "no release signing key at $key (set MYWHOOSH_RELEASE_KEY)" >&2
    exit 1
fi

./bleshim/build.sh
./exportshim/build.sh
./storeshim/build.sh
./antbridge/build.sh

name="mywhoosh-bleshim-$version"
stage="build/$name"
rm -rf "$stage"
mkdir -p "$stage"

cp -f bleshim/build/Windows.dll \
      bleshim/build/System.Runtime.WindowsRuntime.dll \
      exportshim/build/MyWhooshShim.dll \
      storeshim/build/MyWhooshStore.dll \
      storeshim/register-store.py \
      antbridge/build/libusb0.dll \
      bleshim/blehelper.py \
      lutris/mywhoosh-ble.sh \
      lutris/mywhoosh-update.py \
      lutris/msixdelta.py \
      allowed_signers \
      "$stage/"
chmod +x "$stage/blehelper.py" "$stage/mywhoosh-ble.sh" "$stage/mywhoosh-update.py" "$stage/register-store.py"

mkdir -p build/cache
downloader="build/cache/ms_store_download-$DOWNLOADER_COMMIT.py"
if ! echo "$DOWNLOADER_SHA256  $downloader" | sha256sum -c --status 2>/dev/null; then
    curl -fsSL -o "$downloader" \
        "https://raw.githubusercontent.com/Dj0ulo/ms-store-download/$DOWNLOADER_COMMIT/ms_store_download.py"
    echo "$DOWNLOADER_SHA256  $downloader" | sha256sum -c --quiet
fi
cp -f "$downloader" "$stage/ms_store_download.py"

# The manifest is the only way a user can tell which build they are running:
# the installer unpacks this into a prefix, where nothing else records where it
# came from.  It ships inside the archive, next to what it describes.
# (written last, so the hashes below cover everything but the manifest itself)
{
    echo "# Built by dist.sh -- do not edit"
    echo "version $version"
    echo "date    $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "commit  $commit"
    echo "mcs     $(mcs --version | head -1)"
    echo "cc      $(cat storeshim/build/toolchain)  (MyWhooshStore.dll, from storeshim/storecontext.c)"
    echo "cc      $(cat antbridge/build/toolchain)  (libusb0.dll, from antbridge/libusb0.c)"
    echo
    (cd "$stage" && sha256sum -- *)
} > "build/$name.MANIFEST"
mv -f "build/$name.MANIFEST" "$stage/MANIFEST"

archive="build/$name.tar.gz"
tar -czf "$archive" -C build "$name"

echo
cat "$stage/MANIFEST"
echo
echo "packed $archive"

if [ -z "$tag" ]; then
    echo
    echo "publish with:  ./dist.sh --release <tag>"
    exit 0
fi

# The installers are release assets too, so a user installs a tested pair
# rather than whatever the branch looked like today -- which means the tag has
# to point at the commit that pins it.  Bump first, commit, then publish.
#
# So are the container launcher and its installer, and their pin is the image's tag: publishing
# the release is what makes .github/workflows/image.yml build
# ghcr.io/dj0ulo/mywhoosh-linux:$tag from this archive.  A game release never
# rebuilds it -- the game lives in the user's volume and updates at launch.
sed -i "s|^\( *shim_release: \).*|\1$tag|" lutris/*.yml
sed -i "s|^shim_release=.*|shim_release=$tag|" container/mywhoosh container/install.sh
if ! git diff --quiet || ! git diff --cached --quiet; then
    echo
    echo "lutris/*.yml, container/mywhoosh and container/install.sh now pin $tag, and the tree has uncommitted changes."
    echo "The release is tagged at HEAD, so commit and push first, then run this again:"
    echo
    echo "    git commit -am 'Release $tag' && git push && ./dist.sh --release $tag"
    exit 1
fi

# gh creates a missing tag on GitHub, at the commit --target names; without it,
# at the default branch's tip -- which is not HEAD when HEAD was never pushed,
# and v0.2.1 was first tagged on a commit pinning v0.2.0 that way.  So HEAD has
# to be on GitHub already, and the tag goes on HEAD, not on whatever main is.
head=$(git rev-parse HEAD)
git fetch --quiet --prune origin
if [ -z "$(git branch -r --contains "$head")" ]; then
    echo
    echo "HEAD ($(git rev-parse --short HEAD)) is on no branch of origin, so GitHub cannot tag it."
    echo "Push it first, then run this again:"
    echo
    echo "    git push && ./dist.sh --release $tag"
    exit 1
fi

# Signed with ssh-keygen, which every machine with OpenSSH can verify -- unlike
# minisign or signify, nothing to install.  Each signature is checked against
# allowed_signers before upload: a wrong key here would strand every install.
sign() {
    rm -f "$1.sig"
    ssh-keygen -q -Y sign -f "$key" -n mywhoosh-linux "$1"
    ssh-keygen -Y verify -f allowed_signers -I mywhoosh-release -n mywhoosh-linux \
        -s "$1.sig" < "$1" >/dev/null
}
launcher="build/mywhoosh"
cp -f container/mywhoosh "$launcher"
sign "$archive"
sign "$launcher"

gh release create "$tag" \
    --target "$head" \
    --title "$tag" \
    --notes "$(printf 'Run it in a container:\n\n    curl -fsSL https://github.com/Dj0ulo/mywhoosh-linux/releases/download/%s/install.sh | sh\n\nor install it with Lutris:\n\n    lutris -i https://github.com/Dj0ulo/mywhoosh-linux/releases/download/%s/mywhoosh.yml\n' "$tag" "$tag")" \
    "$archive" "$archive.sig" lutris/mywhoosh.yml lutris/mywhoosh-hd.yml "$launcher" "$launcher.sig" container/install.sh

echo
echo "released $tag"
