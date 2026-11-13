# MyWhoosh on Linux

Run [MyWhoosh](https://www.mywhoosh.com/) on Linux with Bluetooth support for
your smart trainer and sensors.

## Prerequisites

- A 64-bit Linux PC
- [Podman](https://podman.io/) or [Docker](https://www.docker.com/) (for the
  container install), **or** [Lutris](https://lutris.net/downloads/) (for the
  Lutris install)
- Bluetooth on your PC (or the **MyWhoosh Link** app on your phone)

## Install and Run

### Option 1: Container (Podman or Docker)

Install the `mywhoosh` launcher:

```bash
curl -fsSL https://github.com/Dj0ulo/mywhoosh-linux/releases/latest/download/install.sh | sh
```

Run MyWhoosh:

```bash
mywhoosh
```

Or run MyWhoosh HD:

```bash
mywhoosh --hd
```

The first launch downloads the game automatically, and each launch checks for
game and launcher updates. See [`container/README.md`](container/README.md) for
what is included and how to tweak the install or launch options.

### Option 2: Lutris

> **Note:** The online installer listed on Lutris is not always up to date. Use
> the commands below from this repository to get the latest version of the
> patch.

Pick your edition and run one command:

**MyWhoosh:**

```bash
lutris -i https://github.com/Dj0ulo/mywhoosh-linux/releases/latest/download/mywhoosh.yml
```

**MyWhoosh HD:**

```bash
lutris -i https://github.com/Dj0ulo/mywhoosh-linux/releases/latest/download/mywhoosh-hd.yml
```

Once installed, launch MyWhoosh from Lutris like any other game. Game and patch
updates are downloaded automatically when you start it.

## Connecting Your Sensors

Pair your trainer and sensors from MyWhoosh's device screen just like on
Windows.

**ANT+ USB sticks** (Garmin, Dynastream) work too. They need one udev rule
first, so your user can open the stick; see
[`TROUBLESHOOTING.md`](TROUBLESHOOTING.md#ant-usb-stick).

You can also bridge your sensors with the **MyWhoosh Link** companion app:

- **Android:** [MyWhoosh Link on Google Play](https://play.google.com/store/apps/details?id=com.whoosh.companion)
- **iOS:** [MyWhoosh Link on the App Store](https://apps.apple.com/be/app/mywhoosh-link/id1561724525)

## Troubleshooting

Having trouble with Bluetooth, graphics, Flatpak Lutris, or wondering what
setups are expected to work? See [`TROUBLESHOOTING.md`](TROUBLESHOOTING.md).

## Contributing & Technical Details

- Want to report an issue or contribute? Read [`CONTRIBUTING.md`](CONTRIBUTING.md).
- Looking for how it works under the hood? Read [`ENGINEERING.md`](ENGINEERING.md).

## Star History

<a href="https://www.star-history.com/?repos=dj0ulo%2Fmywhoosh-linux&type=date&legend=top-left">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/image?repos=dj0ulo/mywhoosh-linux&type=date&theme=dark&legend=top-left" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/image?repos=dj0ulo/mywhoosh-linux&type=date&legend=top-left" />
   <img alt="Star History Chart" src="https://api.star-history.com/image?repos=dj0ulo/mywhoosh-linux&type=date&legend=top-left" />
 </picture>
</a>
