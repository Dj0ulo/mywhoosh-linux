# Tests for `patch_windows_connectivity_dll.py`

Run from the repo root:

```sh
python3 -m unittest discover -s patch/tests
```

No third-party dependencies (stdlib `unittest`).

## Fixtures

`fixtures/` holds the real `WindowsConnectivity.dll` from three MyWhoosh releases:

| File                            | MyWhoosh | `IsBluetoothEnabled` body offset |
|---------------------------------|----------|----------------------------------|
| `WindowsConnectivity_5.7.2.dll` | 5.7.2    | `0xc50`                          |
| `WindowsConnectivity_5.8.2.dll` | 5.8.2    | `0xc70`                          |
| `WindowsConnectivity_6.4.1.dll` | 6.4.1    | `0xc9c`                          |

The differing offsets are the reason the patcher resolves the method by name
instead of a hardcoded offset; the tests assert the patch lands correctly on
all of them.

CI also checks the WinRT stubs in `winmd/` against the newest fixture (by
version sort), so add the DLL from each new MyWhoosh release here.
