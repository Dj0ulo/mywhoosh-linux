#!/usr/bin/env python3
"""Inhibit the session's idle (screen lock) and suspend through the XDG portal.

Calls org.freedesktop.portal.Inhibit on org.freedesktop.portal.Desktop with
flags idle|suspend, and keeps the D-Bus connection open for as long as this
process runs: run.sh starts it just before the game and SIGTERMs it from its
cleanup trap, which closes the portal session (newer portals) or releases it
with the connection.

The Inhibit signature differs by portal version -- (s u a{sv}) up to interface
version 3, then a single a{sv} options dict -- so it is introspected.  Nothing
here may throw: every failure is logged to the session log and the script exits
0, because lacking the portal must never keep the game from starting."""
import os
import signal
import xml.etree.ElementTree as ET

BUS = "org.freedesktop.portal.Desktop"
PATH = "/org/freedesktop/portal/desktop"
IFACE = "org.freedesktop.portal.Inhibit"
REQUEST_IFACE = "org.freedesktop.portal.Request"
SESSION_IFACE = "org.freedesktop.portal.Session"
FLAGS = 8 | 4          # 8 = idle (screen lock), 4 = suspend
REASON = "Indoor cycling session"
LOG = os.environ.get("MYWHOOSH_SHIM_LOG")


def say(*a):
    msg = "[mywhoosh] inhibit: " + " ".join(str(x) for x in a)
    print(msg, flush=True)
    if LOG:
        try:
            with open(LOG, "a") as f:
                f.write(msg + "\n")
        except OSError:
            pass


def inhibit_in_signature(xml):
    """The input signature of the Inhibit method, or None."""
    try:
        root = ET.fromstring(xml)
    except ET.ParseError:
        return None
    for node in root:
        if node.get("name") != IFACE:
            continue
        for m in node:
            if m.tag == "method" and m.get("name") == "Inhibit":
                return "".join(a.get("type") for a in m if a.get("direction") == "in")
    return None


def main():
    try:
        import dbus
        import dbus.mainloop.glib
        import gi
        gi.require_version("GLibUnix", "2.0")
        from gi.repository import GLib, GLibUnix
    except Exception as e:
        say("no dbus-python/PyGObject (%s) -- not inhibiting" % e)
        return

    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    loop = GLib.MainLoop()
    state = {"o": None, "confirmed": False}   # o = portal session handle
    # The handle_token becomes part of a D-Bus object path, which allows only
    # [A-Za-z0-9_]: a hyphen here crashes the KDE backend.  No separator.
    token = "mywhoosh%d" % os.getpid()

    def shutdown():
        # Close the session explicitly where the portal has one; on older
        # portals (no session handle) the closing connection releases it.
        if state["o"]:
            try:
                sobj = bus.get_object(BUS, state["o"])
                dbus.Interface(sobj, SESSION_IFACE).Close()
            except Exception:
                pass
        loop.quit()

    def on_term(*_args):
        shutdown()
        return False

    try:
        bus = dbus.SessionBus()
        if not bus.name_has_owner(BUS):
            say("no %s on the session bus -- screen lock and suspend are not inhibited" % BUS)
            return

        portal = bus.get_object(BUS, PATH)
        xml = portal.Introspect(dbus_interface="org.freedesktop.DBus.Introspectable")
        sig = inhibit_in_signature(xml)
        iface = dbus.Interface(portal, IFACE)

        if sig == "a{sv}":
            options = dbus.Dictionary({
                "handle_token": token,
                "reason": REASON,
                "flags": dbus.UInt32(FLAGS),
            }, signature="sv")
            handle = iface.Inhibit(options)
        elif sig == "sua{sv}":
            options = dbus.Dictionary({
                "handle_token": token,
                "reason": REASON,
            }, signature="sv")
            handle = iface.Inhibit("", dbus.UInt32(FLAGS), options)
        else:
            say("unexpected Inhibit signature %r -- not inhibiting" % sig)
            return

        def on_response(code, results):
            if code != 0:
                say("the portal refused the inhibit (code %s)" % code)
                loop.quit()
                return
            state["confirmed"] = True
            state["o"] = results.get("session_handle")
            say("screen lock and suspend inhibited")

        req = bus.get_object(BUS, handle)
        req.connect_to_signal("Response", on_response, dbus_interface=REQUEST_IFACE)

        # GLib.unix_signal_add is deprecated in the newer GLib the Flatpak's
        # runtime ships; GLibUnix.signal_add is its replacement.
        GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, on_term)
        GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, on_term)
        # One-shot warning only: the response normally arrives in milliseconds.
        # Do not quit on it -- holding on is harmless, SIGTERM ends it either way.
        def late():
            if not state["confirmed"]:
                say("no response from the portal -- still holding, but the lock may not be inhibited")
            return False
        GLib.timeout_add_seconds(30, late)

        loop.run()
    except Exception as e:
        say("could not inhibit (%s: %s)" % (type(e).__name__, e))


if __name__ == "__main__":
    main()
