# bleshim — engineering notes

Reference for changing this code. `README.md` is the orientation; this is the
part that is expensive to rediscover.

## The constraint everything obeys

MyWhoosh hashes `WindowsConnectivity.dll` and silently declines to load it if a
single byte differs — including bytes in the DOS stub, which mean nothing to any
loader. The game then carries on to the UI as if the DLL were not there. So no
approach that edits a game file is available, and none is used: everything here
is either a file we add to the prefix, or memory we write inside our own
process. `../winmd/README.md` has the measurements.

## Why this design and not another

**Wine's own Bluetooth stack is not reachable from here, twice over.**

Mono has no WinRT projection at all — no `RoGetActivationFactory`, no WinMD type
resolution, no runtime-callable wrapper for `IAsyncOperation`. So even a
finished `windows.devices.bluetooth` in Wine would be invisible to the game's
managed code. That fact is what makes "substitute a managed assembly" the
approach rather than one option among several.

Wine's Win32 GATT API is real but incomplete, measured by inspecting the shipped
binaries:

| | wine 10.0 | wine 11.0 |
|---|---|---|
| `winebth.so` knows `org.bluez.GattCharacteristic1` | no | yes |
| Device discovery (`StartDiscovery`) | no | yes |
| Read a characteristic | no | no |
| Write a characteristic | no | no |
| Notifications | no | no |
| Advertisement scanning | no | no |

Upstream is slightly ahead — `BluetoothGATTGetCharacteristicValue` (read) landed
in early 2026 — but `BluetoothGATTSetCharacteristicValue` and
`BluetoothGATTRegisterEvent` are still `@ stub`, and there is no advertisement
watcher. Write and notify are how a trainer takes ERG commands and reports
power; scanning is how it is found at all.

This is why `src/Backend.cs` is the *only* file that knows how hardware is
reached. If Wine's stack catches up, or if someone contributes to it, the
backend moves and nothing above it changes.

## What the game actually calls

Read out of the game's IL with `../tools/ildump.sh`, not from WinRT
documentation. `../winmd/members.py` reports 34 types and 61 members
referenced, with their signatures; most are plumbing (`DataReader`, `IBuffer`
and `CryptographicBuffer` are `byte[]` wrappers, `IAsyncOperation<T>` is a
`Task<T>`). The real surface is about fifteen operations, each one BlueZ call
wide:

| The game calls | BlueZ |
|---|---|
| `BluetoothLEAdvertisementWatcher.Start` / `Stop` | `Adapter1.StartDiscovery` (`Transport=le`, `DuplicateData=true`) |
| `…Received` → `BluetoothAddress`, `Advertisement.LocalName` / `.ServiceUuids` | `Device1` `Address` / `Name` / `UUIDs` / `RSSI`, via `InterfacesAdded` + `PropertiesChanged` |
| `BluetoothLEDevice.FromBluetoothAddressAsync(ulong)` | uint64 ↔ MAC, then the `Device1` object |
| `get_Name`, `get_ConnectionStatus`, `ConnectionStatusChanged` | `Device1.Name` / `.Connected` + `PropertiesChanged` |
| `GetGattServicesAsync` | `Device1.Connect()`, wait for `ServicesResolved`, enumerate `GattService1` |
| `GetCharacteristicsAsync`, `get_Uuid`, `get_CharacteristicProperties` | `GattCharacteristic1` `UUID` + `Flags` |
| `ReadValueAsync` | `ReadValue` |
| `WriteValueAsync` / `WriteValueWithResultAsync` | `WriteValue`, `type=command` / `type=request` |
| `WriteClientCharacteristicConfigurationDescriptorAsync`, `ValueChanged` | `StartNotify` + `PropertiesChanged` on `Value` |
| `Radio.GetRadiosAsync` | `Adapter1.Powered` |

Four behaviours in the game's IL that are easy to get wrong:

- **An advertisement with no service UUIDs is discarded.**
  `BluetoothProgram::Advertisement_Received` returns immediately when
  `args.Advertisement.ServiceUuids` is empty, and otherwise classifies the
  device by comparing them against `GattServiceUuids.CyclingPower` (`1818`),
  `CyclingSpeedAndCadence` (`1816`), `HeartRate` (`180d`),
  `RunningSpeedAndCadence` (`1814`), FTMS
  (`00001826-0000-1000-8000-00805f9b34fb`) and Wahoo's
  `ce060000-43e5-11e4-916c-0800200c9a66`. A scan reporting names and addresses
  but no UUIDs produces an empty list in the game and nothing in any log to say
  why.
- **A missing name is fine.** With an empty `LocalName` the game builds a
  placeholder from the address (`GenerateTempName`, `"X12"`-formatted). The shim
  must not invent one.
- **The game fills its own slots.** `BluetoothProgram::GetAllScannedDevices`
  offers a sensor for the controllable, cadence and heart-rate slots according
  to `SensorBase::features` (`hasControllable`, `hasCadence`, `hasHeart`), which
  it derives after connecting. Nothing in the shim needs to filter by slot, and
  nothing here should start: each sensor is its own device with its own
  connection.
- **The last control point wins.** `BluetoothSensor::DidDiscoverServicesAsync`
  walks every characteristic of every service and sets `writeCharacteristic`
  for each one it can control through. MyWhoosh 6.3 counts Nordic UART's RX
  (`6e400002-…`) among them, after FTMS's `2ad9`, so a trainer listing NUS
  (`6e400001-b5a3-f393-e0a9-e50e24dcca9e`) after FTMS — the Van Rysel D500V2
  does, for its own app — gets every ERG, grade and shift written to NUS,
  empty, and no ERG toggle (`CheckERGMode` wants `2ad9`). So `services()`
  leaves NUS out of any device that also has FTMS, and says so once per
  device. The game only reaches characteristics through their service, so
  that is enough. Issue #25. The rule is FTMS-only on purpose: NUS beside
  another control channel (a vendor service, say) is untouched until a trainer
  shows the same symptom with it.

## wine-mono traps

Each of these cost real time. They share a shape: the code is correct on the
host and wrong in the prefix, or wrong only at runtime.

**Signatures must match the game's metadata exactly, not just by name.**
`BluetoothLEAdvertisement.ServiceUuids` returning `IReadOnlyList<Guid>` compiles
and then throws `MissingMethodException` on every advertisement — the game's
metadata says `IList<Guid>`, because WinRT's `IVector<T>` projects as
`IList<T>`. The failure surfaces inside the game's event handler with no device
ever appearing, which looks exactly like "the scan found nothing".

`members.py --check` decodes both sides' signature blobs and compares them, so
this one is caught at build time rather than in a ride. Run it after every
change to `src/Windows.cs`:

```sh
../winmd/members.py <prefix>/…/WindowsConnectivity.dll --check --build-dir build
```

**BCL types live in different assemblies than on the host.**
`System.Collections.Generic.Queue<T>` is in `System.dll` on wine-mono's
framework and in `mscorlib` on the host Mono. An assembly built against the
wrong one loads fine outside Wine and throws `TypeLoadException` in the prefix.
`Backend.Events` is a `List<BackendEvent>` used as a FIFO for that reason. This
is why `TestBle.exe` must be run under *both* runtimes before believing a
change.

**There is no JSON in the framework**, hence `src/Json.cs`.

**Unix paths are not paths.** wine-mono reads `/tmp/x` as `C:\tmp\x`, which does
not exist, so `MYWHOOSH_SHIM_LOG=/tmp/…` silently logged nothing at all — the
one moment the log mattered. `Backend.OpenLog` now tries `Z:\tmp\…` first (`Z:`
is Wine's mapping of the Linux root) and falls back to stderr rather than going
quiet.

**Nothing may escape into a native-to-managed thunk.** The game calls this code
through mono wrappers where an escaping exception is a process crash, not a
caught error. Every entry point catches. `Loader.Kick()` in particular is called
from static constructors, where a throw would take the whole type — and with it
the BLE path — down.

## Two rules inside the shim

**Only the radios operation completes inline.** `BluetoothProgram::IsBluetoothEnabled`
awaits `GetRadiosAsync` and then `Task.Wait()`s it on the same thread — the
game's only Bluetooth sync-over-async wait (dozens of `await`s in its IL, one
`Task::Wait`), asked several times a second through `BT_GetModuleState`. An
answer that actually defers deadlocks the game at startup. So radios is built
from a completed value, the helper answers it from an in-memory cache, and
`Backend` bounds the wait at 2.5 s, falling back to its last snapshot for at
most 10 s so a helper blip does not flash "Bluetooth off".

**Everything else must not.** Connect, GATT walks, reads, writes and
subscriptions run inside the game's async-void chains
(`ExtensionMethods::Await` is built on `AsyncVoidMethodBuilder`). Completed
inline, they ran the whole BlueZ wait — up to thirty seconds for a connect — on
whichever thread called them, which was the game's UI thread: that was the
freeze. They now produce their task with `Backend.Run` (`Task.Factory.StartNew`,
which wine-mono's BCL has) and end in an explicit failure shape instead of
letting an exception cross: a null device, `GattCommunicationStatus.Unreachable`,
or an empty list.

**Events arrive on the shim's dispatcher thread**, which is not a thread the
game created. This was the risk named before any of it was written and it turns
out to be fine in practice, but it is the kind of thing that surfaces as a hang
rather than an exception, so it is worth remembering when one appears.

## The helper protocol

Newline-delimited JSON on `127.0.0.1:27019`, one client at a time.

- Requests carry `id` and `op`: `radios`, `scan`, `connect`, `disconnect`,
  `services`, `chars`, `read`, `write`, `notify`, `browse`. Replies carry the
  same `id`.
- Unsolicited events carry `event`: `advert`, `value`, `connection`, and for
  `browse`, `service` and `service_lost`.
- The shim connects lazily and retries every 5 s, so starting the helper after
  the game still works.

Deliberately dumb and transport-agnostic: the helper can later move in-process,
or be replaced by Wine's own API, without `src/Windows.cs` noticing.

Inside `blehelper.py`, two threads:

- **Main loop** (GLib). Owns the socket and answers what is instant: radios from
  an in-memory cache kept fresh by BlueZ signals, scan toggling, advertisements.
  It is also the only thread that writes to the client, draining an outbox the
  worker fills.
- **Worker.** Runs the ops that can block on hardware — `connect`, `disconnect`,
  `services`, `chars`, `read`, `write`, `notify` — one at a time, in arrival
  order, inside a catch-all so one bad request cannot strand the rest. Before
  this split, one `Device1.Connect()` stalled radio polls, scans and
  notifications for its whole duration.

Both threads use the same `dbus.SystemBus()` connection (dbus-python shares
it). That is also what lets either thread stop a discovery the other started:
BlueZ ties a discovery to the D-Bus client that began it. Whether one is running
is a single flag, `Server.scanning`, behind a lock; the `Bluez` methods keep no
scan state of their own.

**Retries rest.** The game retries a failed device every 5 s for as long as
Bluetooth is on (`BluetoothSensor::DidFailToCreateBluetoothDevice`:
`Task::Delay(5000)` then `Connect` again). Each retry cost BlueZ a full connect
attempt and could raise a pairing prompt on a phone. So a failed connect makes
its address rest 10 s, then 20, 40, up to 120; a success or a disconnect clears
it. The main loop refuses a resting address before it reaches the worker.

**Subscriptions outlive their client, briefly.** The game subscribes once and
never asks again, so a socket that drops mid-ride must not take the readings
with it. When the client goes, the scan stops but subscriptions stay for 30 s;
a client back in time finds them standing, and otherwise they are stopped. A
restarted helper picks up whatever BlueZ still reports as `Notifying`, under the
same grace. While a client is connected, the worker checks every 10 s for a
subscription whose `Notifying` fell on a connected device, and subscribes it again.

`fakehelper.py` speaks the same protocol over two virtual sensors, with per-op
`--slow`/`--fail` injection; `TestBle.cs` drives the shim against it.
BlueZ's real timing is only visible with hardware.

## The Bonjour gate

This stack needs no Bonjour COM server and no patched wine-mono, and the reason
is one branch in the game's own IL rather than anything the shim does.

`OpenBikeManager::GetNetworkState` and `WahooProgram::GetNetworkState` are the
same method twice: walk `ServiceController.GetServices()`, look for a service
named exactly `"Bonjour Service"`, return true only if its `Status` is `4`
(`Running`). Each constructor stores that in `isBonjourEnabled`, and the two
places that touch COM branch over themselves when it is false:

```
OpenBikeManager::OBM_Initialize   IL_0001 ldfld isBonjourEnabled
                                  IL_0006 brfalse IL_0100      <- the ret
WahooProgram::.ctor               IL_0063 ldfld isBonjourEnabled
                                  IL_0068 brfalse.s IL_0070    <- past WFTNP_Init
```

Those two are the whole of it. Across all 126 types in
`WindowsConnectivity.dll` there are exactly four `Marshal::GetTypeFromCLSID`
call sites and twelve `ComAwareEventInfo::.ctor` sites, and every one of them is
inside `OBM_Initialize`, `WFTNP_Init` or `WFTNP_Dispose` — all three behind the
gate. Nothing else in the assembly reaches Bonjour at all.

So with no `"Bonjour Service"` running:

- `CoCreateInstance` is never called, so the `COMException` out of
  `OBM_Initialize` cannot happen and no COM server has to exist;
- `ComAwareEventInfo` is never constructed, so it does not matter that wine-mono
  leaves all of it as `NotImplementedException`;
- `WD_GetDirconServiceAvailability` returns false and the game simply does not
  offer Direct Connect. (`../exportshim` now answers it true, because both
  network paths are served without Bonjour; see the two sections below.)

A fresh prefix has no such service, so this costs nothing. A prefix that has had
Apple's Bonjour installed into it — by iTunes, or deliberately — makes the
Bluetooth path appear to require a COM server and a patched runtime, and that
appearance is entirely an artefact of the service. `./install.sh --verify`
reports the gate state; the service is not ours and the script never removes it.

## The OpenBike path, without Bonjour

The gate also shuts the game's OpenBike path: network controllers such as
BikeControl, which speak the OpenBikeControl protocol over TCP. That path
needs much less from Bonjour than it looks. Read out of the IL:

```
MyWhoosh::OBC_Initialize(cb)   new OpenBikeManager; OBM_Initialize();
                               DelegateCallbacks.OpenBikeDataCallback = cb
MyWhoosh::OBC_StartScan()      OBM_StartScan(): Browse("_openbikecontrol._tcp.")
OpenBikeManager::ServiceFound  Resolve, once per name (services.ContainsKey)
OpenBikeManager::ServiceResolved
                               FOpenBikeDataStruct { ipAddress, port, hostName }
                               -> OpenBikeDataCallback.Invoke
```

The callback is the engine's native code, and it opens the connection to the
controller with its own winsock, which works under Wine. So Bonjour is only
ever asked to browse and resolve one service type. And because `OBC_Initialize`
stores the callback *after* `OBM_Initialize` returns at its gate check, with
the gate shut the callback is still there, waiting for someone to call it.

So that is all that is done, and none of it touches Bonjour:

- `blehelper.py`'s `browse` op runs an Avahi `ServiceBrowser` for the type and
  sends each resolved instance as a `service` event (name, host, IPv4 address,
  port, TXT), and `service_lost` once it is gone from every interface. Avahi is
  on the same system bus as BlueZ, so nothing new is needed.
- `src/OpenBike.cs` asks for that browse and, for each `service`, builds the
  `FOpenBikeDataStruct` `ServiceResolved` would have built and invokes the
  game's own `OpenBikeDataCallback` with it, once per name per scan, as the
  game does. The call goes out on a thread-pool thread, not Backend's event
  dispatcher, because the engine may dial the controller before it returns and
  the trainer's values travel through that dispatcher too.
- The game asks for its scan once per screen, but the helper forgets a browse
  when its client goes away, and a helper started after the game never got the
  request. So OpenBike keeps the browse in step on a 5 s timer: while the game
  wants a scan and the browse was not set up on the current connection
  (`Backend.Generation`), it asks again. A helper that refuses (no
  avahi-daemon) is asked again every 30 s rather than every 5.
- `../exportshim` points the `OBC_StartScan` and `OBC_StopScan` slots at
  `OpenBike.StartScan` and `StopScan`. The shim is started from the Bluetooth
  path's first types, possibly after the game has already asked for its scan
  through the original exports, so `OpenBike.Attach` starts the scan if the
  callback is already set.

- The controller button asks `WD_GetDirconServiceAvailability` (is the
  Bonjour service installed?) and, on false, offers to run the game's own
  `bonjoursdksetup.exe` ("Dircon Service Unavailable") instead of calling
  `OBC_StartScan`. `WD_GetNetworkState` (`WahooProgram.isBonjourEnabled`) is
  asked at startup. Both were false on the first rides, and BikeControl was
  only found because `Attach` had started a scan at launch. `../exportshim`
  points both slots at `OpenBike`, which answers true once the two OBC slots
  are ours. The field itself is untouched, so every Wahoo path inside the
  assembly still sees false.

The gate stays shut, and must: `WahooProgram` is behind it too, and so is the
`COMException` that sent this project here in the first place.

## Wahoo Direct Connect, without Bonjour

Direct Connect (DIRCON) is a Wahoo trainer — a KICKR or KICKR CORE on Wi-Fi or
Ethernet — advertising `_wahoo-fitness-tnp._tcp` and speaking its GATT-over-TCP
protocol. In the game that is `WahooDirconManager.WahooProgram`, one instance
in `FunctionsManager.MyWhoosh::dirconManager`, and unlike OpenBike it is all
managed code:

```
WahooProgram::StartScan(type)  scanDeviceType = type; StartScanningAll:
                               scannedList.Clear; services.Clear; WFTNP_StartScan
WahooProgram::WFTNP_StartScan  if (!isBonjourEnabled) return;  Browse(...)
WahooProgram::ServiceFound     services[serviceName] = ResolveData; Resolve
WahooProgram::ServiceResolved  TXT "mac-address", "serial-number", then
                                 auto-connect the saved power device, or
                                 scannedList[host] = "serial:x:name:x:domain:x:type:x:host:x:port"
WahooProgram::GetAllScannedDevices
                               scannedList -> rows, hardwareProtocolType 3
DirconSensor::WFTNP_Connect    Dns.GetHostAddressesAsync(host); TcpClient
```

Only the browse and resolve need Bonjour; `DirconSensor` resolves the host
with `System.Net.Dns` and talks over a `TcpClient`, both fine under wine-mono.
`isBonjourEnabled` is false behind the gate, so `WFTNP_StartScan` returns
before browsing, and nothing ever reaches `ServiceFound`. `src/Dircon.cs` is
the browser:

- **When to browse** is read off the game's own fields every 2 s, because no
  export is involved: a pairing scan is running (`scanDeviceType` is non-zero;
  `StopScan` zeroes it), or the pair widget has opened with a saved DIRCON
  power device to auto-connect — `OnPairWidgetOpen`'s own test. Otherwise the
  helper is not asked, so a player with no network trainer browses nothing
  outside the pairing screen. The browse is kept per `Backend.Generation`, as
  OpenBike's is.
- **Once per scan**: an instance is handed over when its name is not in
  `services`. `StartScanningAll` clears `services`, and Bonjour resolves each
  instance once per browse, so that is exactly when Bonjour would deliver it.
- **What `ServiceResolved` does is done here**, through reflection on the
  game's fields and with its own `DirconSensor` and `SendConnectCallback`,
  following the IL step by step (labels are in the source). Calling
  `ServiceResolved` itself would be better, and does not work: its first and
  last parameters are Bonjour's `DNSSDService` and `TXTRecord`, which it
  dereferences, and those are embedded interop interfaces with vtable-gap
  placeholders (`_VtblGap1_4` stands for four slots). mono refuses any managed
  class implementing one — measured in the prefix: `TypeLoadException: Type X
  has invalid vtable method slot 5` for a compiled class, a native crash for
  the same class emitted at run time.
- **The host handed over** is the `.local` name when it resolves inside Wine to
  exactly the address Avahi found, and the address otherwise. `DirconSensor`
  resolves it with the host's resolver, which knows `.local` only with
  nss-mdns, and with several addresses keeps only one containing `192.168`. The
  game saves whatever it was given with the pairing, and auto-connects to the
  saved host, so a name survives a DHCP change and an address may not.
- **The game's connect runs on a thread of its own.** `DirconSensor.Connect`
  starts an async connection whose first `await` is that DNS lookup; for an
  address it completes at once and the socket, the handshake and the read
  loop all run on the caller's thread for the life of the connection. Called
  from the timer, it did not return (measured).

Measured in the prefix against the game's own DLL, with a stand-in helper and
a TCP listener for the trainer: nothing browsed while idle; a pairing scan
browsed, listed the trainer as a network row, and stopped browsing with the
scan; picking the row (`ConnectDevice`, as `WD_ConnectToDevice` calls it) and
a saved trainer's auto-connect both dialled the listener.

### Heart rate through the trainer

A KICKR with a strap paired to its built-in bridge passes the strap on as the
Heart Rate service, over Bluetooth and over Direct Connect. The game's
`DirconSensor` reads it (`180D` is kept by `WFTNP_DiscoverServices`, `2A37` is
subscribed and lands in `SensorBase.Heart`), `PairDevice` can pair the paired
trainer as heart rate (`deviceType` 4 under its `pairedList[1]` branch), and
`GetHeart` reads `pairedList[4]`. But `GetAllScannedDevices` never lists the
row to pick: it offers the paired trainer as controllable or cadence, and as
heart rate only from a cadence pairing during a *cadence* scan — a slip, by
the look of its neighbours. That is the game's code, so it is the same on
Windows.

`Dircon.HeartRows` builds that row during a heart-rate scan, with the game's
own `GetSensorDescription().GetDeviceInformation(4)`, when the trainer is
paired as power, connected, not yet paired as heart rate, and lists `180D` in
`WFTNP_Services`; it logs the services it saw when it does not. `../exportshim`
appends it to what `WD_GetScannedDevicesList` returns. Measured in the prefix
against the game's DLL with a stand-in sensor: the row appears only then,
picking it through `ConnectDevice` pairs the trainer as heart rate and calls the
engine's `ConnectCallback`, and `GetHeart` returns the sensor's value. Not
seen: whether a real KICKR lists `180D` over Direct Connect.

## Open

**Direct Connect has not met a real trainer.** Everything up to the TCP
connection is measured (above); the DIRCON protocol on that connection is the
game's own code and is not exercised by any test here. Also unseen: a trainer
on another subnet than `192.168.*` with several addresses for its name.

**The OpenBike path has been ridden once, on one setup:** MyWhoosh HD under
GE-Proton 11-11 through Lutris, BikeControl on Android and a Zwift Ride. The
engine does call `OBC_StartScan` with the gate shut, dials what it is handed,
and shifted on the Ride's buttons once "Virtual Shifting HUD" was on in the
game's settings. Not yet seen: the standard edition, a controller other than
BikeControl, and a helper restarted mid-ride (the re-browse is exercised only
by reading the code).

**Only the pieces have been verified on a clean install, not the whole.** The
Lutris installer's file steps were dry-run through Lutris' own `CommandsMixin`
against a scratch prefix, and the session script exercised for
start/stop/already-running/missing-helper. What has not been done is `lutris -i`
on a machine with no prefix, all the way to a ride. Two things only that shows:

- that `MONO_PATH` reaches the game through Lutris for every runner people
  actually use. It is how the installer finds the shim now, because current
  runners (GE-Proton, wine-ge 8) put no wine-mono tree in the prefix at all
  (issue #9). Measured with a probe assembly under GE-Proton10-4's wine: found
  on the runner's shared mono, and ahead of a copy in an in-prefix tree; a Unix
  path is read as `C:\...` and finds nothing. The game itself has not been
  launched that way through Lutris. `mywhoosh-ble.sh start` warns when neither
  `MONO_PATH` nor a real in-prefix tree would find it;
- whether the game, freshly installed and never patched, reaches the sensor
  screen.

**The Flatpak path is reasoned, not ridden.** Flatpak Lutris gets no
`--socket=system-bus` and no `--system-talk-name=org.bluez`, so
`../lutris/mywhoosh-ble.sh` routes the probes and the helper through
`flatpak-spawn --host` when `/.flatpak-info` exists, and starts the helper with
`--watch-bus` so killing the `flatpak-spawn` in the pidfile takes the host
process with it. That was exercised against a stand-in `flatpak-spawn`, which
proves the plumbing and the argument quoting but not the two things only a real
sandbox shows: whether `--watch-bus` really reaps the helper on `stop`, and
whether the portal's idea of the game directory matches the sandbox's.

**Users install a release, not this tree.** `../dist.sh` builds `src/` and
`../exportshim/`, packs them with `blehelper.py` and `../lutris/mywhoosh-ble.sh`
into one archive, and `--release <tag>` publishes it; the installers fetch that
tag. So a change here reaches nobody until a release is cut, and the helper can
never be a different build from the shim it talks to over loopback. `MANIFEST`,
inside the archive and left in the prefix, records the commit each build came
from, which is the only way to tell afterwards what a prefix has.
