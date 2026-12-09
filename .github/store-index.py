#!/usr/bin/env python3
"""Publish a chunk index for each edition's current Store package.

    .github/store-index.py [--dry-run] [--download-dir D] [--keep N]

Run by .github/workflows/store-index.yml on a schedule.  For each edition it
asks the Store catalog for the current package, and when the `store-index`
release has no index for it yet, downloads the package, makes the index with
lutris/msixdelta.py and uploads it.  Updaters fetch it from
releases/download/store-index/<package file name>.idx -- the name
mywhoosh-update.py gives the package -- and find in their installed game the
data that moved (lutris/README.md, "Updating the game").

The release is a prerelease and never "latest": the launchers' self-update
follows releases/latest, and only to a v<N> tag, but neither should ever see
this one.  The index holds hashes and lengths, nothing of the game.

ms_store_download.py is the copy dist.sh pins, by commit and hash.
"""

import argparse
import base64
import hashlib
import importlib.util
import json
import pathlib
import re
import subprocess
import sys
import tempfile
import urllib.request

REPO = pathlib.Path(__file__).resolve().parent.parent
RELEASE = "store-index"
ARCH = "x64"
# Identity Name -> Store product id, as in lutris/mywhoosh-update.py.
EDITIONS = {
    "MyWhooshTechnologyService.644173E064ED2": "9ndh0f2vhzx2",
    "MyWhooshTechnologyService.MyWhoosh": "9nvdcph3xdz2",
}
NOTES = ("Chunk indexes of the Microsoft Store's MyWhoosh packages, made by "
         ".github/workflows/store-index.yml. The game updater fetches the one for the "
         "version it updates to, and downloads less with it. Hashes and lengths only; "
         "not a release of this project.")


def log(fmt, *a):
    print(fmt % a if a else fmt, flush=True)


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, str(path))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def downloader(cache):
    """dist.sh's pinned ms_store_download.py."""
    dist = (REPO / "dist.sh").read_text()
    commit = re.search(r"^DOWNLOADER_COMMIT=(\w+)", dist, re.M).group(1)
    digest = re.search(r"^DOWNLOADER_SHA256=(\w+)", dist, re.M).group(1)
    path = cache / ("ms_store_download-%s.py" % commit)
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        url = "https://raw.githubusercontent.com/Dj0ulo/ms-store-download/%s/ms_store_download.py" % commit
        with urllib.request.urlopen(url, timeout=60) as r:
            data = r.read()
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit("ms_store_download.py at %s does not match dist.sh's hash" % commit)
        path.write_bytes(data)
    return load("ms_store_download", path)


def gh(*args, check=True):
    return subprocess.run(["gh", *args], check=check, text=True, capture_output=True)


def published():
    """{asset name: id} of the release, or None when there is no release yet."""
    r = gh("release", "view", RELEASE, "--json", "assets", check=False)
    if r.returncode != 0:
        if "release not found" in r.stderr:
            return None
        sys.exit("gh release view failed: %s" % r.stderr.strip())
    return {a["name"]: a for a in json.loads(r.stdout)["assets"]}


def sha256_b64(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return base64.b64encode(h.digest()).decode()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--dry-run", action="store_true", help="make the indexes, upload nothing")
    ap.add_argument("--download-dir", help="keep packages here (one already there is reused)")
    ap.add_argument("--keep", type=int, default=3, help="indexes kept per edition (default 3)")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        msd = downloader(tmp)
        md = load("msixdelta", REPO / "lutris" / "msixdelta.py")
        assets = published()
        if assets is None:
            log("no %s release yet", RELEASE)
            if not args.dry_run:
                gh("release", "create", RELEASE, "--title", "Store chunk indexes", "--notes", NOTES,
                   "--prerelease", "--latest=false")
            assets = {}

        failed = False
        for name, store_id in EDITIONS.items():
            try:
                pkg = msd.get_latest_package(store_id, name, architecture=ARCH, source="catalog")
                version, digest = pkg["Version"], pkg["Digest"]
                # The file name mywhoosh-update.py gives the package.
                filename = "%s_%s_%s.msix" % (name, version, ARCH)
                index_name = filename + ".idx"
                if index_name in assets:
                    log("%s: %s is indexed", name, version)
                    continue
                if not digest:
                    raise msd.StoreError("the catalog gave no SHA-256")
                log("%s: indexing %s", name, version)
                wu = msd.get_latest_package(store_id, name, architecture=ARCH, source="soap")
                if wu["Version"] != version:
                    raise msd.StoreError("the catalog has %s but Windows Update offers %s"
                                         % (version, wu["Version"]))
                where = pathlib.Path(args.download_dir) if args.download_dir else tmp
                package = msd.download_package({"FileName": filename, "Url": wu["Url"], "Digest": digest},
                                               where)
                if sha256_b64(package) != digest:
                    raise msd.StoreError("%s does not match the catalog's SHA-256" % package)
                out = tmp / index_name
                md.write_index(str(package), str(out))
                if md.read_index(out.read_bytes())["sha256"] != digest:
                    raise msd.StoreError("the index does not name the package it was made from")
                log("%s: %s is %.1f MB", name, index_name, out.stat().st_size / 1e6)
                if not args.download_dir:
                    package.unlink()
                if args.dry_run:
                    continue
                gh("release", "upload", RELEASE, str(out))
                assets[index_name] = {"name": index_name}
            except (msd.StoreError, OSError, md.DeltaError) as e:
                log("%s: failed: %s", name, e)
                failed = True

        # Older indexes serve nobody (an updater only ever wants the newest
        # package's); a few are kept for one still on its way to the catalog.
        for name in EDITIONS:
            mine = sorted((a for a in assets if a.startswith(name + "_") and a.endswith(".idx")),
                          key=lambda a: tuple(int(x) for x in a[len(name) + 1:].split("_")[0].split(".")))
            for old in mine[:-args.keep] if args.keep > 0 else []:
                log("removing %s", old)
                if not args.dry_run:
                    gh("release", "delete-asset", RELEASE, old, "--yes")
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
