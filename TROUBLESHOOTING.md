# When a sensor does not show up

Work through these in order. Most problems are solved by the first one.

## 1. Wake the sensor

A trainer or strap that is asleep does not advertise itself, so nothing can find
it. Pedal a turn, or touch the strap, then look again.

## 2. Check Bluetooth without the game

Quit MyWhoosh, wake the sensor, and scan from Linux directly:

```sh
bluetoothctl scan on
```

Stop it with Ctrl-C after twenty seconds or so.

- **Your trainer appears:** Bluetooth is fine, and the problem is between the
  game and the helper. Go to step 3.
- **It does not appear:** the game cannot see what Linux cannot see. Nothing in
  this repository will help until this works; see step 4.

## 3. Read the log

Every part of the Bluetooth support writes to one file, each line tagged with
the part that wrote it — `[blehelper]`, `[bleshim]`, `[exportshim]`:

```
<game directory>/bleshim/session.log
```

The previous run is kept beside it as `session.log.prev`.

| What you see | What it usually is |
|---|---|
| No log, or nothing in it | The helper is not running, or the game has not reached its device screen |
| `scanning`, but your trainer never appears | It is asleep (step 1), or Linux cannot see it either (step 2) |
| A phone or watch shows in `bluetoothctl` but not in the game | Normal. The game only lists devices advertising a fitness service |
| `is being retried too soon` | The sensor failed to connect a moment ago. To avoid waking it over and over, the next try waits a little longer each time, up to two minutes. Wake the sensor and give it that time |
| The game says Bluetooth is off | The helper is not reachable, or the adapter is off: `bluetoothctl power on` |
| Lutris is a Flatpak and there is no adapter | The host needs two Python packages; see the Flatpak note in the [README](README.md#before-you-start) |
| `hiding Nordic UART from the game` | Normal. The trainer has a second control channel besides FTMS that the game would otherwise send its commands to, with no ERG, slopes or shifting as a result ([#25](https://github.com/Dj0ulo/mywhoosh-linux/issues/25)) |
| The wrong adapter is used, with more than one | The default is the only powered adapter, or `hci0` if several are. Set `MYWHOOSH_BLE_ADAPTER` (for example `hci1`); see [`lutris/README.md`](lutris/README.md) |

When opening an issue, attach `session.log`.

## 4. When Linux cannot scan either

This is a problem with the computer's Bluetooth, not with MyWhoosh, and the fix
belongs to your system. The kernel log usually says what is going on:

```sh
journalctl -k --since '-5 min' | grep -Ei 'bluetooth|hci[0-9]|btusb'
```

(`sudo` may be needed to read it.)

**Command timeouts or repeated USB resets during a scan** point at the adapter
or its driver. One known cause is USB autosuspend: Linux puts the adapter to
sleep when it looks idle, and some dongles — Realtek ones in particular — do not
always wake up properly. Turning Bluetooth off and on again often gets scanning
back for a while:

```sh
bluetoothctl power off
bluetoothctl power on
```

A reset can bring the adapter back under a new name (`hci0` becoming `hci1`,
say; `bluetoothctl list` shows it). The helper keeps using an adapter that
returns under the same name, but a renamed one needs the game closed and
relaunched, which picks the powered adapter again.

To keep the adapter awake permanently, disable USB autosuspend for it. How to do
that depends on your distribution and on any power-management tool you run (TLP,
for example, has its own setting). The kernel documents the mechanism under
[USB power management](https://docs.kernel.org/driver-api/usb/power-management.html),
and your distribution's Bluetooth documentation is the place to look for the
specifics.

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

If ANT+ stays grey in the game, look for `[antbridge]` lines in `session.log`.
`cannot open the ANT stick, Windows error 5` means the rule is not in effect
yet. No `[antbridge]` line at all means the game never found the stick: check
that `ls /dev/serial/by-id/` shows a `Dynastream` entry. The game also turns
its *Enable ANT+* setting off after a launch where ANT+ failed, so switch it
back on once the stick works.
