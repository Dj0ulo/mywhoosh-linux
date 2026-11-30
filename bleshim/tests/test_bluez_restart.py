"""Bluetooth keeps working when bluetoothd restarts under the helper (#22)."""
import unittest
from unittest.mock import Mock

from fakebluez import ADAPTER, FakeBluez, helper

ADDR = "AA:BB:CC:DD:EE:01"


class Base(unittest.TestCase):
    def setUp(self):
        self.fake = FakeBluez()
        self.dev = self.fake.device(ADDR, Connected=True)
        self.bz = helper.Bluez(self.fake, "hci0")
        self.s = helper.Server(self.bz, 0)
        self.s.send = Mock()
        self.s.refresh_radios()
        self.s.remember_paths()

    def scan(self, rid=1):
        self.s.handle(b'{"id":%d,"op":"scan","enable":true}' % rid)
        return self.s.send.call_args.args[0]


class FollowTests(Base):
    def test_fake_breaks_a_proxy_bound_to_the_old_owner(self):
        pinned = helper.dbus.Interface(self.fake.get_object(helper.BLUEZ, "/"), helper.OM_IFACE)
        self.fake.restart()
        with self.assertRaises(helper.dbus.exceptions.DBusException):
            pinned.GetManagedObjects()

    def test_calls_reach_the_new_bluetoothd(self):
        self.fake.restart()
        self.assertIn(ADAPTER, self.bz.objects())
        self.bz.start_scan()
        self.assertIn((ADAPTER, "StartDiscovery"), self.fake.calls)


class OwnerChangeTests(Base):
    def test_going_away_forgets_the_session_and_reads_as_off(self):
        self.s.scanning = True
        self.s.connected[ADDR] = True
        self.s.subscribed.add((ADDR, "x"))
        self.s.on_bluez_owner_changed(helper.BLUEZ, self.fake.owner, "")
        self.s.drain_outbox()
        self.assertFalse(self.s.scanning)
        self.assertFalse(self.s.subscribed)
        self.assertFalse(self.s.path_addr)
        self.assertEqual(self.s.cached_radios()[0]["powered"], False)
        self.s.send.assert_called_once_with({"ev": "connection", "addr": ADDR, "connected": False})

    def test_coming_back_restores_radios_paths_and_scanning(self):
        self.assertEqual(self.scan(1), {"id": 1, "ok": True})
        old, new = self.fake.restart()
        self.s.on_bluez_owner_changed(helper.BLUEZ, old, "")
        self.s.on_bluez_owner_changed(helper.BLUEZ, "", new)
        self.assertEqual(self.s.cached_radios()[0]["powered"], True)
        self.assertEqual(self.s.path_addr, {self.dev: ADDR})
        self.fake.calls.clear()
        self.assertEqual(self.scan(2), {"id": 2, "ok": True})
        self.assertIn((ADAPTER, "StartDiscovery"), self.fake.calls)

    def test_other_names_are_ignored(self):
        self.s.scanning = True
        self.s.on_bluez_owner_changed("org.example", ":1.9", "")
        self.assertTrue(self.s.scanning)

    def test_radios_poll_while_down_with_empty_cache_does_not_call_bluez(self):
        self.s.radios_cache = []
        old = self.fake.owner
        self.fake.owner = None
        self.s.on_bluez_owner_changed(helper.BLUEZ, old, "")
        self.fake.calls.clear()
        self.s.handle(b'{"id":3,"op":"radios"}')
        self.assertEqual(self.s.send.call_args.args[0], {"id": 3, "ok": True, "radios": []})
        self.assertEqual(self.fake.calls, [])

    def test_quiescence_is_cleared_when_bluetoothd_leaves_and_returns(self):
        self.s.quiescence.penalize(ADDR)
        self.assertGreater(self.s.quiescence.remaining(ADDR), 0)
        old, new = self.fake.restart()
        self.s.on_bluez_owner_changed(helper.BLUEZ, old, "")
        self.assertEqual(self.s.quiescence.remaining(ADDR), 0)
        self.s.quiescence.penalize(ADDR)
        self.assertGreater(self.s.quiescence.remaining(ADDR), 0)
        self.s.on_bluez_owner_changed(helper.BLUEZ, "", new)
        self.assertEqual(self.s.quiescence.remaining(ADDR), 0)


class StuckAdapterTests(Base):
    def setUp(self):
        super().setUp()
        self.fake.stuck = True

    def test_in_progress_with_nothing_running_fails_the_scan(self):
        reply = self.scan()
        self.assertFalse(reply["ok"])
        self.assertIn("power Bluetooth off and on", reply["error"])
        self.assertFalse(self.s.scanning)

    def test_in_progress_from_another_scanner_is_success(self):
        self.fake.props(ADAPTER, helper.ADAPTER_IFACE)["Discovering"] = True
        self.assertEqual(self.scan(), {"id": 1, "ok": True})
        self.assertTrue(self.s.scanning)


if __name__ == "__main__":
    unittest.main()
