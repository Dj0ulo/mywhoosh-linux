#!/usr/bin/env python3
"""Register MyWhooshStore.dll as Windows.Services.Store.StoreContext in a prefix.

    register-store.py <prefix> <path to MyWhooshStore.dll>

combase finds an activatable class through
HKLM\\Software\\Microsoft\\WindowsRuntime\\ActivatableClassId\\<class>\\DllPath, and
Wine has nothing there for StoreContext -- which MyWhoosh 6.4 activates at
startup and dies without.  This writes that one key straight into the prefix's
system.reg, the way Wine itself stores its own classes (DllPath alone), so it
needs no Wine: it runs the same from Lutris (Flatpak or not), Proton/umu or the
container, before the game starts.

Wine keeps the registry in memory while a wineserver serves the prefix and
saves it when that exits, so an edit made under a running wineserver is not
seen by it.  Lutris runs regedit itself just before the pre-launch script, and
the wineserver it leaves lingers a few seconds; so wait for it to go first.

Idempotent: nothing is written when the key already names this DLL.  Never
fails the launch -- it says what went wrong and exits 0.
"""

import os
import sys
import tempfile
import time

CLASS = "Windows.Services.Store.StoreContext"
SECTION = "[Software\\\\Microsoft\\\\WindowsRuntime\\\\ActivatableClassId\\\\" + CLASS + "]"
WAIT_FOR_WINESERVER = 15  # seconds


def say(msg):
    print("[mywhoosh-ble] " + msg, flush=True)


def reg_string(text):
    """A REG_SZ as system.reg spells it: \\ and " escaped, anything outside
    printable ASCII as \\x with four hex digits (Wine's parser reads up to
    four, so fewer could swallow a hex digit that follows)."""
    out = []
    for ch in text:
        if ch in '\\"':
            out.append("\\" + ch)
        elif " " <= ch <= "~":
            out.append(ch)
        else:
            data = ch.encode("utf-16-le")
            for i in range(0, len(data), 2):
                out.append("\\x%04x" % int.from_bytes(data[i:i + 2], "little"))
    return "".join(out)


def windows_path(unix_path):
    """Z: is Wine's mapping of the Linux root."""
    return "Z:" + os.path.abspath(unix_path).replace("/", "\\")


def wineserver_running(prefix):
    """Is a wineserver serving this prefix?  It runs in a directory named after
    the prefix's device and inode (server-<dev>-<ino>, in hex), so look for a
    process whose working directory is that."""
    st = os.stat(prefix)
    name = "server-%x-%x" % (st.st_dev, st.st_ino)
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            if os.path.basename(os.readlink("/proc/%s/cwd" % pid)) == name:
                return True
        except OSError:
            continue
    return False


def without_section(lines):
    """system.reg's lines minus our class's section (header to blank line)."""
    out, skipping = [], False
    for line in lines:
        if line.startswith(SECTION):
            skipping = True
            continue
        if skipping:
            if line.strip() == "":
                skipping = False
            continue
        out.append(line)
    return out


def main():
    if len(sys.argv) != 3:
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 0
    prefix, dll = sys.argv[1], sys.argv[2]
    reg = os.path.join(prefix, "system.reg")
    if not os.path.isfile(dll):
        say("no %s -- the game will crash at startup (StoreContext)" % dll)
        return 0
    if not os.path.isfile(reg):
        say("no Wine prefix at %s yet -- StoreContext not registered" % prefix)
        return 0

    value = '"DllPath"="%s"' % reg_string(windows_path(dll))
    with open(reg, encoding="utf-8", errors="surrogateescape", newline="") as f:
        lines = f.read().splitlines(keepends=True)

    in_section = False
    for line in lines:
        if line.startswith(SECTION):
            in_section = True
        elif in_section and line.strip() == "":
            break
        elif in_section and line.rstrip("\r\n") == value:
            return 0  # already registered, to this DLL

    deadline = time.monotonic() + WAIT_FOR_WINESERVER
    while wineserver_running(prefix):
        if time.monotonic() > deadline:
            say("a wineserver is still running for this prefix; StoreContext is "
                "registered from the next launch (or stop Wine and launch again)")
            break
        time.sleep(0.25)

    lines = without_section(lines)
    if lines and not lines[-1].endswith("\n"):
        lines[-1] += "\n"
    if lines and lines[-1].strip() != "":
        lines.append("\n")
    now = time.time()
    filetime = int(now * 10_000_000) + 116444736000000000
    lines += [
        "%s %d\n" % (SECTION, int(now)),
        "#time=%x\n" % filetime,
        value + "\n",
        "\n",
    ]

    fd, tmp = tempfile.mkstemp(dir=prefix, prefix=".system.reg.")
    try:
        with os.fdopen(fd, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
            f.writelines(lines)
        os.chmod(tmp, os.stat(reg).st_mode & 0o7777)
        os.replace(tmp, reg)
    except OSError as e:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        say("could not register StoreContext in %s: %s" % (reg, e))
        return 0
    say("registered StoreContext (%s) in the prefix" % os.path.basename(dll))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as e:  # a launch is never worth failing over this
        say("could not register StoreContext: %r" % (e,))
        sys.exit(0)
