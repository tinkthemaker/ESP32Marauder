"""The whole hub against a simulated Cardputer, a local stand-in for Claude and a fake nmap."""

import json
import tempfile
import time
import unittest
from dataclasses import replace
from pathlib import Path

from neural_hub.config import Config
from neural_hub.link import Link
from neural_hub.lookup import LookupUnavailable
from neural_hub.scanner import Scanner
from neural_hub.service import Service
from neural_hub.simulator import SimulatedCardputer
from neural_hub.store import Store

from .fake_claude import FakeClaude, text, tool
from .test_brain import finding
from .test_permission import HOME
from .test_scanner import SSH, FakeNmap, host, xml

FOUND = (xml(host("192.168.1.10")), xml(host("192.168.1.10", SSH)), xml(host("192.168.1.10", SSH)))
CHECK = {"profile": "devices", "why": "To see who is here"}


class ServiceTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.store = Store(Path(folder.name) / "hub.db")
        self.addCleanup(self.store.close)
        self.device = SimulatedCardputer()
        self.addCleanup(self.device.close)
        self.here, self.online, self.lookups = HOME, True, []

    def begin(self, *replies, nmap=None, approval_s=10.0):
        self.claude = FakeClaude(*replies)
        self.addCleanup(self.claude.close)
        self.nmap = nmap or FakeNmap(*FOUND)
        link = Link(self.device.device)
        scanner = Scanner(self.store, lambda: self.here, popen=self.nmap, recheck_s=0)
        self.service = Service(Config(), self.store, link, scanner, self.claude.client, link.send, self.look_up, approval_s)
        link.on_message, link.on_connect = self.service.handle, self.service.greet
        self.service.start()
        link.start()
        self.addCleanup(link.close)
        return self.device.wait("state")

    def look_up(self, url):
        self.lookups.append(url)
        if not self.online:
            raise LookupUnavailable("offline")
        return b'{"result":"OK","data":{"search":[{"_source":{"id":"CVE-2018-15473","cvss":{"score":5.3}}}]}}'

    def allow(self, **values):
        self.device.press("allow", **{"network": "HomeNet", "mine": True} | values)
        return self.device.wait("state")

    def test_greeting_shows_the_network_and_its_permission(self):
        state = self.begin()
        self.assertEqual((state["network"], state["permission"]), ("HomeNet", ""))
        state = self.allow(mine=False, by="Sam", how="text", hours=3)
        self.assertEqual(state["permission"], "visit")
        self.assertTrue(state["ends"])
        self.device.press("forget")
        self.assertEqual(self.device.wait("state")["permission"], "")

    def test_allow_refuses_an_incomplete_or_outdated_form(self):
        self.begin()
        for values in ({"mine": False}, {"mine": "yes"}, {"network": "Elsewhere"}, {"range": "8.8.8.0/24"},
                       {"mine": False, "by": "Sam", "how": "text", "hours": 99999}):
            self.device.press("allow", **{"network": "HomeNet", "mine": True} | values)
            self.device.wait("error")
        self.assertEqual(self.store.networks(), [])

    def test_ask_and_answer(self):
        self.begin(tool("alerts"), text("An AirTag is near."))
        self.device.press("ask", text="is anything following me?", screen="Home")
        self.assertEqual(self.device.wait("answer")["text"], "An AirTag is near.")
        self.device.wait("idle")

    def test_claude_checks_the_network_only_after_enter(self):
        self.begin(tool("check_network", **CHECK), text("One device."))
        self.allow()
        self.device.press("ask", text="who is on my network?")
        prompt = self.device.wait("approve")
        self.assertEqual(prompt["title"], "Find devices")
        self.assertEqual(prompt["lines"][:2], ['On "HomeNet" 192.168.1.0/24', "Your network"])
        time.sleep(0.2)
        self.assertEqual(self.nmap.calls, [])
        self.device.press("approve", id=prompt["id"])
        self.assertEqual(self.device.wait("answer")["text"], "One device.")
        self.assertEqual(len(self.nmap.calls), 1)
        self.assertEqual(self.store.unfinished_reports(), [])

    def test_old_forged_or_missing_answers_do_not_approve(self):
        self.begin(tool("check_network", **CHECK), text("OK."), tool("check_network", **CHECK), text("OK."), approval_s=1.0)
        self.allow()
        self.device.press("ask", text="check")
        first = self.device.wait("approve")
        self.device.press("deny", id=first["id"])
        self.device.wait("answer")
        self.device.wait("idle")  # Until then the hub turns a new question away
        self.device.press("ask", text="check again")
        second = self.device.wait("approve")
        self.assertNotEqual(first["id"], second["id"])
        self.device.press("approve", id=first["id"])
        # A crafted device name that looks like a key press, but without the session key
        self.device.write(self.device.frame(event="hub", op="approve", id=second["id"]))
        self.device.wait("expired")
        self.device.wait("answer")
        self.device.press("approve", id=second["id"])
        time.sleep(0.2)
        self.assertEqual(self.nmap.calls, [])

    def test_a_name_cannot_grant_permission(self):
        self.begin()
        self.device.write(self.device.frame(event="hub", op="allow", network="HomeNet", mine=True, k="guess"))
        self.device.press("hello")
        self.assertEqual(self.device.wait("state")["permission"], "")

    def test_a_check_from_the_menu_is_ranked_and_explained(self):
        self.begin(text(json.dumps({"findings": [finding(explanation="Verify CVE-2018-15473.")]})))
        self.allow()
        self.device.press("check", profile="services")
        report = self.device.wait("report")
        self.assertEqual((report["devices"], report["by"], report["waiting"]), (1, "Claude", False))
        self.assertEqual(report["items"][0]["title"], "SSH is open")
        self.device.press("item", n=0)
        self.assertEqual(self.device.wait("item")["text"], "Verify CVE-2018-15473.")

    def test_no_internet_now_finish_later_elsewhere(self):
        self.begin(text(json.dumps({"findings": [finding()]})))
        self.allow(mine=False, by="Sam", how="text")
        self.online, self.claude.status = False, 503
        self.device.press("check", profile="services")
        report = self.device.wait("report")
        self.assertEqual((report["by"], report["waiting"]), ("hub", True))
        self.device.wait("idle")
        self.device.press("item", n=0)
        self.assertIn("22 ssh OpenSSH 7.4", self.device.wait("item")["text"])
        self.device.press("forget")
        self.device.wait("state")

        # Later, on the phone's hotspot, which has no permission record
        self.here = replace(HOME, ssid="My phone", router_mac="02:00:00:00:00:77")
        self.online, self.claude.status = True, 200
        scans = len(self.nmap.calls)
        self.device.press("finish")
        report = self.device.wait("report")
        self.assertEqual((report["by"], report["network"], report["waiting"]), ("Claude", "HomeNet", False))
        self.assertEqual(len(self.nmap.calls), scans)
        self.assertEqual(self.store.unfinished_reports(), [])
        self.device.wait("idle")
        self.device.press("check", profile="devices")
        self.assertIn("no permission", self.device.wait("error")["text"])

    def test_stop_ends_a_running_check(self):
        self.begin(nmap=FakeNmap(hang=True))
        self.allow()
        self.device.press("check", profile="devices")
        self.assertTrue(self.nmap.started.wait(5))
        self.device.press("ask", text="hello?")
        self.assertIn("Still working", self.device.wait("error")["text"])
        self.device.press("cancel")
        self.assertIn("Incomplete", self.device.wait("report")["note"])
        self.assertEqual(self.nmap.returncode, -15)
        self.assertEqual(self.claude.requests, [])

    def test_stop_while_waiting_for_approval(self):
        self.begin(tool("check_network", **CHECK), text("Never shown."))
        self.allow()
        self.device.press("ask", text="check")
        self.device.wait("approve")
        self.device.press("cancel")
        self.assertEqual(self.device.wait("error")["text"], "Stopped.")
        self.assertEqual(self.nmap.calls, [])

    def test_erasing_a_network_removes_its_results(self):
        self.begin(text(json.dumps({"findings": []})))
        self.allow()
        self.device.press("check", profile="devices")
        self.device.wait("idle")
        self.device.press("erase")
        self.device.wait("state")
        self.assertEqual((self.store.networks(), self.store.scans()), ([], []))


if __name__ == "__main__":
    unittest.main()
