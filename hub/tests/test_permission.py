import json
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

from neural_hub.netinfo import current_network
from neural_hub.permission import DAY_S, CurrentNetwork, NotPermitted, check, new_record, targets
from neural_hub.store import Store
from neural_hub.text import clean, for_screen, hide_macs, short_mac

NOW = 1_800_000_000
HOME = CurrentNetwork("HomeNet", "02:00:00:00:00:01", "192.168.1.0/24", "192.168.1.50", "wlan0")


def visit(**changes):
    values = {"mine": False, "now": NOW, "granted_by": "Sam", "granted_how": "text message"} | changes
    return new_record(HOME, **values)


class RecordTests(unittest.TestCase):
    def test_own_network_has_no_end_date(self):
        record = new_record(HOME, mine=True, now=NOW)
        self.assertIsNone(record.ends)
        check(record, HOME, "services", NOW + 400 * DAY_S)

    def test_someone_elses_network_needs_a_giver_and_lasts_a_day(self):
        self.assertEqual(visit().ends, NOW + DAY_S)
        for changes in ({"granted_by": ""}, {"granted_how": " "}, {"ends": NOW - 1}, {"ends": NOW + 91 * DAY_S}):
            with self.assertRaises(NotPermitted, msg=changes):
                visit(**changes)

    def test_only_small_private_ranges_inside_the_joined_network(self):
        self.assertEqual(visit(address_range="192.168.1.0/26").range, "192.168.1.0/26")
        for bad in ("8.8.8.0/24", "192.168.2.0/24", "192.168.0.0/16", "169.254.0.0/24", "127.0.0.0/24",
                    "100.64.0.0/24", "0.0.0.0/0", "-iL /etc/passwd"):
            with self.assertRaises(NotPermitted, msg=bad):
                visit(address_range=bad)
        big = replace(HOME, subnet="10.0.0.0/8", own_ip="10.0.0.5")
        with self.assertRaisesRegex(NotPermitted, "1024"):
            new_record(big, mine=True, now=NOW)

    def test_bad_exclusions_are_refused_not_ignored(self):
        with self.assertRaises(NotPermitted):
            visit(exclude=("192.168.1.x",))


class CheckTests(unittest.TestCase):
    def assertRefused(self, reason, record=None, current=HOME, profile="devices", now=NOW):
        with self.assertRaisesRegex(NotPermitted, reason):
            check(record or visit(), current, profile, now)

    def test_reasons_to_refuse(self):
        self.assertRefused("different router", current=replace(HOME, router_mac="02:00:00:00:00:99"))
        self.assertRefused("different network", current=replace(HOME, ssid="CoffeeShop"))
        self.assertRefused("has ended", now=NOW + DAY_S)
        self.assertRefused("clock is wrong", now=NOW - 1)
        self.assertRefused("didn't agree", record=visit(max_profile="ports"), profile="services")
        self.assertRefused("Unknown check", profile="exploit")
        self.assertRefused("incomplete", record=replace(visit(), ends=None))
        with self.assertRaisesRegex(NotPermitted, "isn't on a Wi-Fi"):
            check(visit(), None, "devices", NOW)
        with self.assertRaisesRegex(NotPermitted, "no permission record"):
            check(None, HOME, "devices", NOW)

    def test_targets_skip_exclusions_and_the_pi(self):
        found = targets(visit(exclude=("192.168.1.9",)), HOME)
        self.assertEqual((found.cidr, found.exclude), ("192.168.1.0/24", ("192.168.1.9", "192.168.1.50")))
        self.assertTrue(found.contains("192.168.1.10"))
        for outside in ("192.168.1.9", "192.168.2.1", "8.8.8.8", "nonsense"):
            self.assertFalse(found.contains(outside), outside)

    def test_range_must_still_fit_the_joined_subnet(self):
        with self.assertRaises(NotPermitted):
            targets(visit(), replace(HOME, subnet="10.1.1.0/24", own_ip="10.1.1.5"))


class NetinfoTests(unittest.TestCase):
    def fake(self, ssid="HomeNet", neighbours=(["02:00:00:00:00:01"],), addresses=None):
        lookups = list(neighbours)

        def runner(argv):
            if "route" in argv:
                return json.dumps([{"gateway": "192.168.1.1", "dev": "wlan0", "metric": 600}])
            if argv[0] == "iw":
                return f"Connected to 02:00:00:00:00:02 (on wlan0)\n\tSSID: {ssid}\n" if ssid else "Not connected."
            if "addr" in argv:
                return json.dumps([{"addr_info": addresses or [
                    {"local": "192.168.1.50", "prefixlen": 24, "scope": "global"}]}])
            if "neigh" in argv:
                return json.dumps([{"lladdr": m} for m in (lookups.pop(0) if lookups else [])])
            return ""
        return runner

    def test_reads_the_joined_network(self):
        self.assertEqual(current_network(self.fake()), HOME)

    def test_looks_for_the_router_when_it_is_not_known_yet(self):
        self.assertEqual(current_network(self.fake(neighbours=([], ["02:00:00:00:00:01"]))), HOME)

    def test_unknown_when_anything_is_missing(self):
        self.assertIsNone(current_network(self.fake(ssid="")))
        self.assertIsNone(current_network(self.fake(neighbours=())))
        self.assertIsNone(current_network(lambda argv: ""))
        self.assertIsNone(current_network(lambda argv: "not json"))


class StoreTests(unittest.TestCase):
    def test_saving_again_replaces_permission_and_keeps_history(self):
        store = Store(":memory:")
        self.addCleanup(store.close)
        first = store.add_network(visit())
        scan = store.start_scan(first.id, "devices", "192.168.1.0/24", ())
        store.end_scan(scan, "complete")
        second = store.add_network(visit(granted_by="Alex"))
        self.assertIsNone(store.network(first.id))
        self.assertEqual(store.find_network("HomeNet", HOME.router_mac), second)
        self.assertEqual([s["id"] for s in store.scans("HomeNet", HOME.router_mac)], [scan])
        store.delete_network(second.id)
        self.assertEqual((store.networks(), store.scans()), ([], []))

    def test_power_loss_keeps_results_but_not_as_complete(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "hub.db"
            store = Store(path)
            scan = store.start_scan(store.add_network(visit()).id, "ports", "192.168.1.0/24", ())
            store.save_hosts(scan, [{"ip": "192.168.1.9"}])
            store.close()
            store = Store(path)
            self.assertEqual(store.scan(scan)["outcome"], "interrupted")
            self.assertEqual(store.unfinished_reports(), [scan])
            self.assertEqual(path.stat().st_mode & 0o077, 0)
            store.close()


class TextTests(unittest.TestCase):
    def test_stranger_text_is_one_short_line(self):
        self.assertEqual(clean("a\n\x1b[2J b\u202e\u200bc"), "a [2J bc")
        self.assertEqual(len(clean("x" * 500)), 48)

    def test_hardware_addresses_are_shortened(self):
        self.assertEqual(short_mac("aa-bb-cc-dd-ee-ff"), "AA:BB:CC:..:FF")
        self.assertNotIn("DD:EE", hide_macs("seen AA:BB:CC:DD:EE:FF today"))

    def test_screen_text_is_ascii(self):
        self.assertEqual(for_screen("Caf\u00e9 \u201cok\u201d \U0001f600\nnext"), 'Cafe "ok" \nnext')


if __name__ == "__main__":
    unittest.main()
