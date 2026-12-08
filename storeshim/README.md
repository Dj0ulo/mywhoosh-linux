# storeshim

`Windows.Services.Store.StoreContext` for a Wine prefix, which has no Microsoft
Store. MyWhoosh 6.4 and later crash at startup without it
([#38](https://github.com/Dj0ulo/mywhoosh-linux/issues/38),
[#40](https://github.com/Dj0ulo/mywhoosh-linux/issues/40)).

| File | What it is |
|---|---|
| `storecontext.c` | The activatable class, as a native DLL (`MyWhooshStore.dll`) |
| `build.sh` | Builds it with clang + lld, or MinGW-w64, whichever is installed; no Windows SDK either way |
| `test.c`, `test.sh` | Activates the class through Wine's combase in a scratch prefix and makes the game's calls, no game needed |
| `register-store.py` | Points the prefix's registry at the DLL; `mywhoosh-ble.sh start` runs it at every launch |

## Why the game crashes

The game's in-app-purchase code (C++/WinRT, in `MyWhoosh-Win64-Shipping.exe`)
runs `StoreContext::GetDefault()` while the engine starts. Wine's
`RoGetActivationFactory` finds no library for the class:

    err:combase:RoGetActivationFactory Failed to find library for L"Windows.Services.Store.StoreContext"

C++/WinRT turns that into an `hresult_error`. Nothing catches it, so Unreal's
crash reporter opens before the first frame.

## What the stub answers

Read from the 6.4.1.0 disassembly. Every call the game makes here throws in the
game if it fails, so each call it uses succeeds and puts the failure in a status
field:

| Call | When | Answer |
|---|---|---|
| `IStoreContextStatics::GetDefault` | startup | a `StoreContext` |
| `GetAppLicenseAsync` | startup, on a task thread | completes with a null license, which the game checks for |
| QI `IInitializeWithWindow`, `Initialize` | before a purchase | supported, `S_OK` (a failed QI would throw) |
| `RequestPurchaseAsync` | buying something | `StorePurchaseResult`, status `NetworkError` |
| `ReportConsumableFulfillmentAsync` | consuming a purchase | `StoreConsumableResult`, status `NetworkError` |

The other `IStoreContext` methods return `E_NOTIMPL` and log their name to
`session.log`. A future build that starts calling one shows up there.
Async operations are created already `Completed`, so `.get()` never blocks.

## Registration

combase looks for the class first in the process's activation context, which
comes from the exe's manifest and so would mean touching the game directory.
Then it looks in `HKLM\Software\Microsoft\WindowsRuntime\ActivatableClassId\<class>`,
value `DllPath`. `register-store.py` writes that key straight into
`<prefix>/system.reg`, with `DllPath = Z:<bleshim dir>\MyWhooshStore.dll`. It
doesn't run Wine, so it works the same under Lutris (including Flatpak), Proton
or umu, and in the container. It waits up to 15 s for any wineserver still
serving the prefix to exit, because a running wineserver keeps the registry in
memory and wouldn't see the edit. The value is rewritten whenever the path has
changed.

## Checking a new game build

The IIDs used here are confirmed against the game. Each
`AsyncOperationCompletedHandler<T>` IID derived from them appears as a constant
in the exe. To see which `IStoreContext` slots a new build calls, find the code
that references the class-name string and follow the C++/WinRT factory-cache
call. `vtable + 0x58` is slot 11, `GetAppLicenseAsync`.
