import base64
import json
import threading
import time
import unittest

from neural_hub.link import Link, LinkDown
from neural_hub.protocol import FRAME_LIMIT, encode, parse_line
from neural_hub.simulator import SimulatedCardputer


def eventually(check, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if check():
            return True
        time.sleep(0.02)
    return False


class LinkTests(unittest.TestCase):
    def setUp(self):
        self.device = SimulatedCardputer()
        self.addCleanup(self.device.close)
        self.messages = []
        self.link = Link(self.device.device, self.messages.append)
        self.link.start()
        self.addCleanup(self.link.close)
        self.assertTrue(eventually(lambda: self.link.connected))

    def test_commands_get_their_own_reply(self):
        self.assertEqual(self.link.request("status")["battery_pct"], 84)
        self.assertEqual(self.link.request("list -a --json")["kind"], "ap")

    def test_a_question_typed_while_a_command_waits_is_kept(self):
        write = self.device.write
        def slow(line):
            if '"command": "status"' in line:
                self.device.write = write
                self.device.press("ask", text="hello")
            write(line)
        self.device.write = slow
        self.link.request("status")
        self.assertTrue(eventually(lambda: self.messages))
        self.assertEqual(self.messages[0]["text"], "hello")

    def test_long_messages_arrive_whole_in_short_frames(self):
        text = 'It said "hi". ' * 200
        self.link.send({"t": "answer", "text": text})
        self.assertEqual(self.device.wait("answer")["text"], text)
        self.assertLessEqual(self.device.longest, FRAME_LIMIT)

    def test_junk_is_ignored(self):
        for junk in ("@MARAUDER:{broken", "@MARAUDER:[1]", "@MARAUDER:DATA:AAAA", "[3] CoffeeShop -70",
                     "@MARAUDER:" + "[" * 5000, "\x00\xff"):
            self.device.write(junk)
        self.assertEqual(self.link.request("ping")["status"], "success")
        self.assertEqual(self.messages, [])

    def test_only_listed_commands_can_be_sent(self):
        for bad in ("attack -t deauth", "settings", "reboot", "rm /x", "status\nattack -t deauth", "watchlist " + "x" * 300):
            with self.assertRaises(ValueError, msg=bad):
                self.link.request(bad)
        self.assertEqual(self.device.commands, [])

    def test_todays_firmware_has_no_ask_screen(self):
        self.device.ask_screen = False
        started = time.monotonic()
        with self.assertRaises(LinkDown):
            self.link.send({"t": "state"})
        self.assertLess(time.monotonic() - started, 4)
        self.assertEqual(self.link.request("ping")["status"], "success")

    def test_unplugging_fails_at_once_and_plugging_in_again_works(self):
        self.device.ask_screen = False  # So the command below is left waiting
        errors = []
        def ask():
            try:
                self.link.request("hub 1 0 1 e30=", timeout=30)
            except LinkDown as exc:
                errors.append(exc)
        waiting = threading.Thread(target=ask)
        waiting.start()
        eventually(lambda: self.device.commands)
        first, self.device = self.device, SimulatedCardputer()
        self.addCleanup(self.device.close)
        self.link.device = self.device.device
        first.close()
        waiting.join(5)
        self.assertEqual(len(errors), 1)
        self.assertTrue(eventually(lambda: self.link.connected and self._pings()))

    def _pings(self):
        try:
            return self.link.request("ping", timeout=1)["status"] == "success"
        except LinkDown:
            return False


class ProtocolTests(unittest.TestCase):
    def test_frames(self):
        lines = encode({"t": "x", "s": "y" * 400}, 7)
        self.assertGreater(len(lines), 1)
        joined = "".join(line.split()[4] for line in lines)
        self.assertEqual(json.loads(base64.b64decode(joined))["s"], "y" * 400)
        with self.assertRaises(ValueError):
            encode({"s": "x" * 9000}, 1)
        self.assertIsNone(parse_line("hello"))


if __name__ == "__main__":
    unittest.main()
