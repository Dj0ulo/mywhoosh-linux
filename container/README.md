# MyWhoosh Container (Podman or Docker)

Run MyWhoosh without Lutris using a small `mywhoosh` host launcher and a
container image.

## What is included

- **Inside the container image:** the runtime only — Wine (`wine-staging`),
  `wine-mono`, DXVK, vkd3d-proton (for HD), the Bluetooth shim and BlueZ helper,
  and the Microsoft Store updater.
- **Outside the image (in a volume):** the Wine prefix and the game itself.
  Each edition gets its own persistent volume (`mywhoosh-standard` or
  `mywhoosh-hd`, followed by your user id under Docker). The first launch downloads the game from the Microsoft Store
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
podman volume rm mywhoosh-standard             # use mywhoosh-hd for HD
docker volume rm "mywhoosh-standard-$(id -u)"  # the same, under Docker
```

Under Docker, a volume created by v0.3.1 or older has no user id in its name, and
its owner keeps using it. `mywhoosh --dry-run` shows the name of yours.

## Several users on one PC

Each Linux user gets their own MyWhoosh login, settings and copy of the game.
Every user runs the install command once from their own account, then `mywhoosh`.

- **Docker:** all users share one copy of the image. Each must be allowed to use
  Docker: `sudo usermod -aG docker <user>`, then log out and back in. That group
  is as good as root, so its members can read each other's volumes: this keeps
  logins apart, but does not protect them from each other.
- **Podman:** images and volumes are private to each user, so each downloads the
  image too.

Two users can have the game open at once, but they share the Bluetooth adapter
and any ANT+ stick, so only one should be riding.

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
