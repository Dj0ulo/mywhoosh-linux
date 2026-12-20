# MyWhoosh Container (Podman or Docker)

Run MyWhoosh without Lutris using a small `mywhoosh` host launcher and a
container image.

## What is included

- **Inside the container image:** the runtime only — Wine (`wine-staging`),
  `wine-mono`, DXVK, vkd3d-proton (for HD), the Bluetooth shim and BlueZ helper,
  and the Microsoft Store updater.
- **Outside the image (in a volume):** the Wine prefix and the game itself.
  Each edition gets its own persistent volume (`mywhoosh-standard` or
  `mywhoosh-hd`). The first launch downloads the game from the Microsoft Store
  into the volume, and each launch checks for game updates automatically.
- **On the host:** the `mywhoosh` launcher (installed in `~/.local/bin`), which
  picks Podman or Docker and forwards your display, audio, GPU, Bluetooth
  (D-Bus) and an ANT+ USB stick into the container. Each launch checks for
  launcher and image updates automatically. This needs `ssh-keygen` (the
  `openssh-client` package) to check their signatures. If you installed v0.2.2
  or older, run the install command once more to get this.

## Usage

```bash
mywhoosh          # Launch MyWhoosh
mywhoosh --hd     # Launch MyWhoosh HD
mywhoosh --pull   # Pull the container image without launching
mywhoosh --shell  # Open a shell inside the container
mywhoosh --dry-run
```

To reset an edition and start fresh, remove its volume:

```bash
podman volume rm mywhoosh-standard   # or docker volume rm (use mywhoosh-hd for HD)
```

## Tweaking the install and launch

### Installer options

Pass environment variables to `install.sh` to customize the installation:

| Variable | Description |
|---|---|
| `MYWHOOSH_BIN_DIR` | Directory where `mywhoosh` is installed (default: `~/.local/bin`) |
| `MYWHOOSH_NO_PULL=1` | Skip pulling the container image during install (pulled on first launch instead) |

Example:

```bash
curl -fsSL https://github.com/Dj0ulo/mywhoosh-linux/releases/latest/download/install.sh | MYWHOOSH_BIN_DIR=~/bin sh
```

### Launch options

Pass environment variables before `mywhoosh` to override defaults:

| Variable | Description |
|---|---|
| `MYWHOOSH_CONTAINER_TOOL` | Force `podman` or `docker` instead of auto-detecting |
| `MYWHOOSH_AUTO_UPDATE=0` | Skip checking for game updates at launch (does not skip the first install) |
| `MYWHOOSH_SELF_UPDATE=0` | Skip checking for launcher and image updates at launch |
| `MYWHOOSH_BLE_ADAPTER` | Use a specific Bluetooth adapter, e.g. `hci1` (default: `auto`) |
| `MYWHOOSH_DELTA_INDEX` | Where game updates fetch the chunk index that makes them far smaller (default: this project's `store-index` release; empty for none; see [`lutris/README.md`](../lutris/README.md#updating-the-game)). A host directory is not visible inside the container |
| `MYWHOOSH_WAYLAND=1` | Use Wine's native Wayland driver instead of X11/XWayland |
| `MYWHOOSH_KEEP_AWAKE=0` | Let the screen dim and lock, and the PC suspend, while the game runs (by default they are held off until it exits) |
| `MYWHOOSH_NVIDIA=0` | Launch even if an NVIDIA GPU is not reachable by the container runtime |
| `MYWHOOSH_IMAGE` | Use a different container image (for example, a local build) |
| `MYWHOOSH_CONTAINER_ARGS` | Extra arguments passed to `podman run` / `docker run` |

Example:

```bash
MYWHOOSH_CONTAINER_TOOL=docker MYWHOOSH_AUTO_UPDATE=0 mywhoosh
```

## Technical details

For image design, volume layout, host pass-through (BlueZ, GPU, AppArmor,
SELinux), and the test matrix, see [`ENGINEERING.md`](ENGINEERING.md).
