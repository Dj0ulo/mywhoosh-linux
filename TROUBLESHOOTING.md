# Troubleshooting

## What is likely to work

- **Bluetooth:** If `bluetoothctl scan on` shows your trainer when you pedal,
  Bluetooth should work. Connecting multiple sensors at once (such as a trainer
  and a heart-rate strap) is supported. Connecting can take up to a minute.
- **Container (Podman or Docker):** Tested on X11 with NVIDIA GPUs. With an
  NVIDIA GPU you need
  [nvidia-container-toolkit](https://docs.nvidia.com/datacenter/cloud-native/container-toolkit/latest/install-guide.html)
  and **Podman 5+** or **Docker** (older Podman 4.x cannot use NVIDIA CDI).
  AMD GPUs, native Wayland, and SELinux (Fedora) are supported by the launcher
  but less tested.
- **Flatpak Lutris:** The Flatpak sandbox cannot access Bluetooth directly, so
  the Bluetooth helper runs on your host system instead. Your host needs two
  Python packages (distro packages of Lutris already include them):
  - **Debian / Ubuntu:** `python3-dbus` and `python3-gi`
  - **Fedora:** `python3-dbus` and `python3-gobject`
  - **Arch:** `python-dbus` and `python-gobject`

## Sensor does not show up

Work through these steps in order.

### 1. Wake the sensor

A sleeping trainer or strap does not advertise itself. Pedal a turn or touch
the strap, then check again.

### 2. Test Bluetooth outside the game

Quit MyWhoosh, wake the sensor, and scan from Linux directly:

```sh
bluetoothctl scan on
```

Stop with Ctrl-C after ~20 seconds.

- **Your sensor appears:** Linux Bluetooth is working. Go to step 3.
- **It does not appear:** The game cannot see what Linux cannot see. Go to
  step 4.

### 3. Check `session.log`

All Bluetooth components log to one file (the previous run is saved as
`session.log.prev`):

- **Lutris:** `<game directory>/bleshim/session.log`
- **Container:** `/data/prefix/bleshim/session.log` inside the container
  (inspect with `mywhoosh --shell`)

| Symptom | Cause / Fix |
|---|---|
| No log or empty log | The helper is not running, or the game has not opened the device screen yet |
| `scanning`, but sensor never appears | Sensor is asleep (step 1) or Linux cannot see it (step 2) |
| Phone or watch shows in `bluetoothctl` but not in-game | Normal — MyWhoosh only lists fitness devices |
| `is being retried too soon` | A recent connection attempt failed; retry backs off up to 2 minutes. Wake the sensor and wait |
| Game says Bluetooth is off | Adapter is powered off (`bluetoothctl power on`) or the helper is not reachable |
| Flatpak Lutris sees no adapter | Install the host Python packages listed above |
| `hiding Nordic UART from the game` | Normal — avoids a duplicate control channel that breaks ERG/slopes ([#25](https://github.com/Dj0ulo/mywhoosh-linux/issues/25)) |
| `avahi-daemon is not running` | Network devices (BikeControl, a KICKR on Direct Connect) require `avahi-daemon` on the host — see [Network device does not show up](#network-device-does-not-show-up) ([#23](https://github.com/Dj0ulo/mywhoosh-linux/issues/23)) |
| Wrong Bluetooth adapter selected | Set `MYWHOOSH_BLE_ADAPTER=hci1` (or your adapter name) in the environment |

Attach `session.log` when opening an issue.

### 4. Linux cannot scan either

Check the kernel log for Bluetooth errors (`sudo` may be required):

```sh
journalctl -k --since '-5 min' | grep -Ei 'bluetooth|hci[0-9]|btusb'
```

Power-cycling the adapter often clears a stuck scan or hung dongle:

```sh
bluetoothctl power off
bluetoothctl power on
```

- **USB timeouts or resets:** Often caused by USB autosuspend (especially on
  Realtek dongles). Disable USB autosuspend for your adapter (via your distro's
  power manager or TLP).
- **Adapter renumbered (`hci0` → `hci1`):** Close and relaunch MyWhoosh so it
  picks up the new adapter name.
- **`bluetoothd` restarted:** MyWhoosh will briefly show Bluetooth as off and
  recover automatically; reconnect your sensors from the pairing screen.

## Network device does not show up

Network controllers such as **BikeControl** and other OpenBikeControl devices,
and Wahoo trainers on **Direct Connect** (a KICKR or KICKR CORE on Wi-Fi or
Ethernet), are discovered over mDNS through `avahi-daemon` on your host system
(Bluetooth sensors are unaffected). On some systems — including **SteamOS / Steam Deck** —
`avahi-daemon` is installed but disabled by default, which logs
`avahi-daemon is not running, so no _openbikecontrol._tcp can be found` (or
`_wahoo-fitness-tnp._tcp` for a trainer) in `session.log` ([#23](https://github.com/Dj0ulo/mywhoosh-linux/issues/23)).

Enable and start `avahi-daemon` on the **host** (even when using the container
install, since the container talks to the host's `avahi-daemon` over D-Bus):

```sh
sudo systemctl enable --now avahi-daemon
```

- **Steam Deck:** Open Desktop Mode (Konsole). If you have never set a `sudo`
  password, run `passwd` first before running the command above.
- **Minimal Linux installs:** If the unit is not found, install your distro's
  `avahi` / `avahi-daemon` package first, then enable it.
- **KICKR on Direct Connect:** Close any other app connected to it (Wahoo app,
  MyWhoosh Link). A heart-rate strap paired to the KICKR's bridge is offered in
  the heart-rate slot once the KICKR is connected as your trainer.

## Skipping automatic updates

MyWhoosh requires the latest version to start, so each launch checks for updates
automatically. If you want to skip the update check, set
`MYWHOOSH_AUTO_UPDATE=0` in the environment (for Lutris: *Configure → System
options → Environment variables*).

## ANT+ USB stick

A Garmin or Dynastream ANT+ stick works too: pick ANT+ on the game's device
screen. Linux makes the stick a serial device that only `root` and the
`dialout` group may open, so the game cannot use it until your user can. One
udev rule gives the logged-in user access:

```sh
echo 'SUBSYSTEM=="tty", ATTRS{idVendor}=="0fcf", ATTRS{idProduct}=="1008|1009", TAG+="uaccess"' \
  | sudo tee /etc/udev/rules.d/70-ant-usb.rules
sudo udevadm control --reload
```

Unplug the stick and plug it back in. `getfacl /dev/ttyUSB0` should now list
your user.

In the container install, plug the stick in before launching `mywhoosh`: the
launcher passes in only a stick that is there at launch. Under docker the rule
is not needed; under podman it is.

If ANT+ stays grey in the game, look for `[antbridge]` lines in `session.log`.
`cannot open the ANT stick, Windows error 5` means the rule is not in effect
yet. No `[antbridge]` line at all means the game never found the stick: check
that `ls /dev/serial/by-id/` shows a `Dynastream` entry. The game also turns
its *Enable ANT+* setting off after a launch where ANT+ failed, so switch it
back on once the stick works.
