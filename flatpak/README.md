# flatpak — MyWhoosh as a Flatpak

Two Flatpaks that run MyWhoosh under a self-built Wine Staging, with Bluetooth
from BlueZ, exactly as the container and Lutris installs do.

| File | What it is |
|---|---|
| `de.kastenklicker.MyWhoosh.BaseApp.yml` | The base app: wine-staging 11.20, wine-mono and DXVK — built once, shared by both editions |
| `de.kastenklicker.MyWhoosh.yml` | The standard edition (builds on the base app): the Bluetooth stack and `run.sh` |
| `de.kastenklicker.MyWhoosh.HD.yml` | MyWhoosh HD (builds on the base app): a different store id, plus vkd3d-proton for its Direct3D 12 rendering |
| `run.sh` | The entry point (adaptation of `container/entrypoint.sh`): creates the prefix, installs the game from the Microsoft Store on first launch, runs `mywhoosh-ble.sh start`, the game, `stop` |
| `*.desktop`, `*.metainfo.xml`, `*.svg` | Desktop integration (two entries: MyWhoosh and MyWhoosh HD) and the app icon |
| `inhibit.py` | Inhibits screen lock and suspend through the XDG portal while the game runs |
| `build.sh` | `flatpak-builder` wrapper: `./build.sh [standard\|hd] [--bundle]` |

## Build and run

```sh
cd flatpak
./build.sh            # build and install both editions (--user)
flatpak run de.kastenklicker.MyWhoosh      # MyWhoosh
flatpak run de.kastenklicker.MyWhoosh.HD   # MyWhoosh HD
```

The first launch downloads the game (about 2 GB, 4.5 GB for HD) into the app's
own data directory and keeps it up to date at each launch, as the container
does.

## Why Wine is built from source

The game's launcher runs the bundled VC++ redistributable on first launch. The
Flathub Wine (`org.winehq.Wine`) is stable **11.0**, whose WiX bootstrapper
fails under Wine with "Invalid handle" — a pop-up that stops the game. The
container and Lutris installs run **wine-staging 11.20**, which does not. So the
base app builds wine-staging 11.20 from source (wine 11.20 + the staging
patchset, multiarch WOW64 via the `mingw-w64` SDK extension) and pins wine-mono
11.3.0, matching `container/Dockerfile` exactly. Samba, krb5, ODBC and OpenCL are
omitted — the game needs none of them.

## Sandbox

The finish-args are the minimum the game needs:

- `--socket=wayland`, `--socket=fallback-x11` — display (Wine's Wayland driver
  on Wayland sessions, X11/XWayland otherwise)
- `--socket=pulseaudio`, `--device=dri` — sound and the GPU (DXVK needs Vulkan,
  which the GL driver extension supplies)
- `--share=network`, `--share=ipc` — the Store download and X11 shared memory
- `--system-talk-name=org.bluez` and `--system-talk-name=org.freedesktop.Avahi`
  — the helper talks to BlueZ (Bluetooth sensors) and Avahi (BikeControl, Wahoo
  Direct Connect) on the system bus **in-sandbox**; no `flatpak-spawn --host`
- `--talk-name=org.freedesktop.Notifications` — the updater's progress messages

Everything else — the prefix, the game, the logs — lives under the app's own
data directory, never on the host filesystem.

**Known limitation:** ANT+ USB sticks do not work in the Flatpak. The bridge
opens `/dev/serial/by-id/…`, and Flatpak has no fine-grained device-node grant;
Bluetooth and network devices are unaffected.

## Notes for maintainers

- The app icon (`de.kastenklicker.MyWhoosh.svg`) is **original artwork** — not
  MyWhoosh's logo — deliberately, to avoid shipping their trademark. Keep it
  that way.
- The versions pinned in the base-app manifest: wine-staging 11.20, wine-mono
  11.3.0, DXVK 2.6.2, and (in the HD manifest) vkd3d-proton 3.0.1, plus the
  `mywhoosh-bleshim` release archive (v0.3.1). Bump them together, in step with
  a `../dist.sh` release.
- `run.sh` sets `MYWHOOSH_NO_FLATPAK_SPAWN=1` and `MYWHOOSH_PYTHONPATH` so
  `mywhoosh-ble.sh` and the helper run in-sandbox against BlueZ instead of
  escaping to the host (see `../lutris/mywhoosh-ble.sh`).
- The two manifests overlay `../lutris/mywhoosh-ble.sh` and
  `../lutris/mywhoosh-update.py` from the checkout onto the pinned release
  archive, so the Flatpak-aware changes are included without a release.
- `MYWHOOSH_SELF_UPDATE=0`: the Flatpak's own update replaces the Bluetooth
  stack, so `mywhoosh-ble.sh` must not.
- Wine lives in the base app, so it is compiled once; the editions only rebuild
  the Bluetooth stack, the helper's Python and the launcher, which is fast.
