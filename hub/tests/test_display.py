import json
import os
import tempfile
import time
import unittest
from dataclasses import replace
from pathlib import Path

from neural_hub import display, epaper
from neural_hub.display import NO_HUB, NOT_YET, RESTARTING, SAFE, STARTING, Page, Screen, draw, final, page, read_status
from neural_hub.status import StatusFile, last_check

from .fake_claude import text, tool
from .test_brain import finding
from .test_permission import HOME
from .test_scanner import FakeNmap
from . import test_service

try:
    from PIL import Image
except ImportError:
    Image = None

READY = {"phase": "ready", "step": "", "cardputer": True, "network": "HomeNet", "permission": "mine", "ends": None,
         "waiting": 0, "check": None}
CHECKED = {"at": 1_800_000_000, "complete": True, "devices": 12, "open_ports": 4, "ranked": None}
MOUNTS = "/dev/mmcblk0p2 / ext4 ro,noatime 0 0\nproc /proc proc rw 0 0\ntmpfs /run tmpfs rw 0 0\n"


class PageTests(unittest.TestCase):
    def test_every_state_has_its_own_title(self):
        titles = [page(READY | changes).title for changes in (
            {}, {"phase": "checking"}, {"phase": "approval"}, {"network": ""})]
        self.assertEqual(titles, ["Ready", "Checking", "Needs your OK", "No Wi-Fi"])
        self.assertEqual((page(None, True), page(None)), (STARTING, NO_HUB))

    def test_ready_shows_permission_and_results(self):
        self.assertEqual(page(READY).lines, ("HomeNet", "Your network", "Not checked yet"))
        self.assertIn("No permission to check it", page(READY | {"permission": ""}).lines)
        self.assertIn("12 devices, 4 open ports", page(READY | {"check": CHECKED}).lines[2])
        ranked = CHECKED | {"complete": False, "ranked": {"fix_first": 1, "fix_soon": 1, "check": 3, "ok": 2}}
        lines = page(READY | {"check": ranked, "waiting": 1, "cardputer": False}).lines
        self.assertIn("(partial): 2 to fix, 3 to look at", lines[2])
        self.assertEqual((lines[3], len(lines)), ("1 report waiting for internet", 4))

    def test_it_only_says_safe_once_no_disk_can_be_written(self):
        self.assertEqual(final("poweroff", MOUNTS), SAFE)
        self.assertEqual(final("poweroff", MOUNTS + "/dev/mmcblk0p1 /boot/firmware vfat rw,relatime 0 0\n"), NOT_YET)
        self.assertEqual(final("reboot", MOUNTS), RESTARTING)

    def test_an_old_or_broken_file_means_the_hub_is_gone(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder, "status.json")
            self.assertIsNone(read_status(path))
            path.write_text(json.dumps(READY))
            self.assertEqual(read_status(path), READY)
            os.utime(path, (time.time() - 600,) * 2)
            self.assertIsNone(read_status(path))
            path.write_text("{")
            self.assertIsNone(read_status(path))


@unittest.skipUnless(Image, "Pillow isn't installed")
class ScreenTests(unittest.TestCase):
    def setUp(self):
        self.now, self.status, self.drawn = 1000.0, None, []
        self.screen = Screen(lambda: self.status, self.drawn.append, lambda: self.now)

    def after(self, seconds, **changes):
        self.now += seconds
        self.status = (self.status or READY) | changes
        return self.screen.step()

    def test_refreshes_are_kept_rare(self):
        self.assertTrue(self.screen.step())  # Starting
        self.assertFalse(self.after(5))
        self.assertTrue(self.after(10))
        self.assertTrue(self.after(20, phase="checking", step="1-8 of 30"))
        self.assertFalse(self.after(20, step="9-16 of 30"))
        self.assertTrue(self.after(160))
        self.assertTrue(self.after(20, phase="approval"))
        self.assertTrue(self.after(20, phase="ready"))
        self.assertFalse(self.after(3600))
        self.assertTrue(self.after(24 * 3600))

    def test_a_hub_that_stops_is_not_called_starting(self):
        self.after(0)
        self.status, self.now = None, self.now + 20
        self.assertTrue(self.screen.step())
        self.assertEqual(self.screen._shown, NO_HUB)

    def test_long_names_stay_on_the_screen(self):
        image = draw(Page("Ready", ("W" * 32,) * 4), 0)
        self.assertEqual(image.size, (250, 122))
        self.assertEqual(image.crop((245, 32, 250, 122)).getextrema(), (1, 1))


@unittest.skipUnless(Image, "Pillow isn't installed")
class PanelTests(unittest.TestCase):
    class Pins:
        def __init__(self, stuck=False):
            self.stuck, self.data, self.sent, self.closed = stuck, 0, [], False

        def set(self, pin, level):
            if pin == epaper.DATA:
                self.data = level

        def busy(self):
            return self.stuck

        def write(self, data):
            self.sent.append((self.data, data))

        def close(self):
            self.closed = True

    def test_a_dot_lands_in_the_right_bit(self):
        image = Image.new("1", (250, 122), 1)
        image.putpixel((3, 10), 0)
        data = epaper.pack(image)
        self.assertEqual((len(data), data[3 * 16 + 1]), (4000, 0xFF & ~(0x80 >> 2)))
        self.assertEqual(sum(b != 0xFF for b in data), 1)

    def test_it_draws_once_and_always_sleeps(self):
        pins = self.Pins()
        epaper.show(Image.new("1", (250, 122), 1), pins, lambda s: None)
        commands = [d[0] for is_data, d in pins.sent if not is_data]
        self.assertEqual((commands[0], commands[-4:]), (0x12, [0x24, 0x22, 0x20, 0x10]))
        self.assertEqual(len(epaper.WAVEFORM), 70)
        self.assertTrue(pins.closed)

    def test_a_missing_panel_is_an_error_and_not_a_hang(self):
        pins = self.Pins(stuck=True)
        with self.assertRaisesRegex(RuntimeError, "doesn't answer"):
            epaper.show(Image.new("1", (250, 122), 1), pins, lambda s: None)
        self.assertTrue(pins.closed)


class StatusTests(unittest.TestCase):
    """The real hub, writing what the screen reads."""

    _base = test_service.ServiceTests
    setUp, begin, look_up, allow = _base.setUp, _base.begin, _base.look_up, _base.allow

    def status(self):
        with tempfile.TemporaryDirectory() as folder:
            file = StatusFile(Path(folder, "status.json"), self.service)
            file.update()
            self.assertEqual(file.path.stat().st_mode & 0o777, 0o644)
            return read_status(file.path)

    def test_a_check_from_start_to_ranked_results(self):
        self.begin(text(json.dumps({"findings": [finding(level="fix_first")]})))
        self.assertEqual((self.status()["phase"], self.status()["permission"]), ("ready", ""))
        self.allow()
        self.device.press("check", profile="services")
        self.device.wait("report")
        self.device.wait("idle")
        status = self.status()
        self.assertEqual((status["permission"], status["check"]["ranked"]["fix_first"]), ("mine", 1))
        self.assertIn("1 to fix, 0 to look at", page(status).lines[2])

    def test_a_running_check_and_a_request(self):
        self.begin(tool("check_network", **test_service.CHECK), text("OK."), nmap=FakeNmap(hang=True))
        self.allow()
        self.device.press("ask", text="who is here?")
        prompt = self.device.wait("approve")
        self.assertEqual(self.status()["phase"], "approval")
        self.device.press("approve", id=prompt["id"])
        self.assertTrue(self.nmap.started.wait(5))
        status = self.status()
        self.assertEqual((page(status).title, page(status).lines[0]), ("Checking", "HomeNet"))
        self.device.press("cancel")
        self.device.wait("idle")

    def test_nothing_private_is_in_the_file(self):
        self.begin(text(json.dumps({"findings": [finding()]})))
        self.here = replace(HOME, ssid="Home\nNet")
        self.assertEqual(self.status()["network"], "Home Net")
        dumped = json.dumps(self.status())
        for secret in (self.service.key, HOME.router_mac, HOME.router_mac[-5:], "192.168"):
            self.assertNotIn(secret, dumped)
        self.assertIsNone(last_check(None))
        self.assertTrue(display.STATUS.is_absolute())


if __name__ == "__main__":
    unittest.main()
