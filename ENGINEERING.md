# Engineering Overview

This document is the technical reference for developers and AI agents working
on `mywhoosh-linux`.

## How it works

MyWhoosh talks to fitness sensors through Windows' WinRT Bluetooth APIs, which
Wine does not implement. The game's own Bluetooth code is fine — it is simply
calling an API that is missing under Wine.

Rather than patching the game, this repository supplies the missing piece:

1. The game loads a .NET assembly named `Windows`. We provide our own `Windows`
   assembly (`bleshim/`) via `MONO_PATH` inside the Wine prefix.
2. That assembly forwards Bluetooth operations over loopback (`127.0.0.1:27019`)
   to a Linux-side Python helper (`blehelper.py`) that talks to BlueZ over D-Bus.
3. A small native/managed shim (`exportshim/`) replaces four game entry points
   in memory that wine-mono cannot marshal correctly.
4. A native DLL (`storeshim/`) answers the game's Microsoft Store calls as a
   Store with nothing for sale. It is registered as a WinRT class in the
   prefix's registry at each launch.
5. **No file in the game's directory is ever modified.** MyWhoosh hashes
   `WindowsConnectivity.dll` and silently stops loading it if even a single byte
   differs.

## Repository layout

| Path | What it is |
|---|---|
| [`container/`](container/README.md) | Container image (runtime only; the game lives in a volume), entrypoint, and host launcher (`mywhoosh`) |
| [`lutris/`](lutris/README.md) | Lutris installers (`mywhoosh.yml`, `mywhoosh-hd.yml`), pre/post-launch helper script (`mywhoosh-ble.sh`), and Microsoft Store updater (`mywhoosh-update.py`, with its differential download `msixdelta.py`) |
| [`bleshim/`](bleshim/README.md) | Bluetooth stack: .NET assembly loaded by the game, plus the Linux BlueZ helper (`blehelper.py`) |
| [`exportshim/`](exportshim/README.md) | In-memory replacements for game entry points that wine-mono marshals wrongly |
| [`storeshim/`](storeshim/README.md) | Native `Windows.Services.Store.StoreContext` stub (MyWhoosh 6.4+ crashes at startup without it) and the script that registers it in the prefix |
| [`antbridge/`](antbridge/README.md) | The ANT+ support: a `libusb0.dll` that connects the game's ANT library to a USB stick's Linux serial device |
| [`winmd/`](winmd/README.md) | Declaration-only WinRT stubs needed just to start the game (the "Bluetooth off" fallback) and metadata inspection scripts |
| [`tools/`](tools/README.md) | Small tools for inspecting the game's IL and metadata |
| [`patch/`](patch/README.md) | Older launch-only binary patch approach, kept for reference and no longer installed |
| `.github/` | CI, the container image build, and `store-index.yml`, which publishes the chunk indexes that make game updates small (`store-index.py`) |
| `dist.sh` | Builds and packs the release archive (`mywhoosh-bleshim-<tag>.tar.gz`) and publishes GitHub releases, signed |
| `allowed_signers` | The public key releases are signed with; installs accept updates signed by it |

Each directory has a `README.md` for orientation. `bleshim/`, `exportshim/`,
and `container/` also have their own `ENGINEERING.md` with deep technical
detail.

## Rules that apply everywhere

- **Never modify a file in the game's directory.** MyWhoosh hashes
  `WindowsConnectivity.dll` and silently stops loading it if a single byte
  differs — including bytes that mean nothing, like the DOS stub. A "successful"
  patch usually means the game stopped loading its connectivity DLL entirely
  (see [`winmd/README.md`](winmd/README.md) for measurements). Work only by
  adding files to the Wine prefix or writing our own process memory.
- **Mono is not the CLR.** The game runs on wine-mono inside the prefix, which
  has no WinRT projection, splits BCL types across different assemblies than
  host Mono, rejects some marshalling shapes the CLR supports, and treats Unix
  paths as Windows paths. Code that works on the host often fails in the prefix.
  Always test in the prefix.
- **Nothing may throw across a native boundary.** Much of this code runs inside
  Mono's native-to-managed wrappers, where an escaping exception crashes the
  process. Entry points must catch, log, and return something harmless.
- **Read the IL before deciding.** Use `tools/ildump.sh` to see what the game
  actually does and `winmd/members.py` to see what it references.
- **No `"Bonjour Service"` may run in the prefix.** The game enters Apple
  Bonjour's COM path — and hits `ComAwareEventInfo`, which wine-mono does not
  implement — only when the SCM reports a running service named exactly
  `"Bonjour Service"`. Without it, only the Bluetooth path runs. See
  [`bleshim/ENGINEERING.md`](bleshim/ENGINEERING.md).

## Where to read next

- Bluetooth implementation & open items: [`bleshim/README.md`](bleshim/README.md),
  then [`bleshim/ENGINEERING.md`](bleshim/ENGINEERING.md)
- Entry point marshalling shim: [`exportshim/README.md`](exportshim/README.md),
  then [`exportshim/ENGINEERING.md`](exportshim/ENGINEERING.md)
- Container runtime & launcher details: [`container/README.md`](container/README.md),
  then [`container/ENGINEERING.md`](container/ENGINEERING.md)
- Lutris installers, Flatpak handling & updater: [`lutris/README.md`](lutris/README.md)
