# mywhoosh-linux

Runs MyWhoosh under Wine and answers its own WinRT Bluetooth calls from BlueZ.
`ENGINEERING.md` maps the repo and rules; `bleshim/` and `exportshim/` each have
an `ENGINEERING.md` — read them only when working there.

- **Never modify a file in the game's directory.** The game hashes
  `WindowsConnectivity.dll` and silently stops loading it on any byte change.
  Work only by adding files to the prefix or writing our own process memory.
- **Mono is not the CLR.** wine-mono has no WinRT projection, different BCL
  assembly splits, stricter marshalling, and treats Unix paths as Windows ones.
  Test in the prefix, not on the host.
- **Nothing may throw across a native boundary** — it crashes the process.
  Entry points catch, log, and return something harmless.
- **Read the IL before deciding:** `tools/ildump.sh` (what the game does),
  `winmd/members.py` (what it references).
- **No `"Bonjour Service"` may run in the prefix**, or the game takes the Bonjour
  COM path wine-mono can't handle. See `bleshim/ENGINEERING.md`.
