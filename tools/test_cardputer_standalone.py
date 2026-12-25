#!/usr/bin/env python3
"""Source contracts behind standalone Cardputer use: scan stops, stealth, missions, flashing."""

from __future__ import annotations

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIRMWARE = ROOT / "esp32_marauder"


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def body(source: str, signature: str) -> str:
    """A top-level function: from its signature to the closing brace in column 0."""
    return source.split(signature, 1)[1].split("\n}", 1)[0]


class CardputerStandaloneTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.core = read(FIRMWARE / "NeuralCore.cpp")
        cls.scan = read(FIRMWARE / "WiFiScan.cpp")
        cls.cli = read(FIRMWARE / "CommandLine.cpp")
        cls.flash = read(ROOT / "tools" / "flash_cardputer.sh")

    def test_ble_scans_only_stop_through_the_safe_paths(self) -> None:
        # stop() frees results a NimBLE callback may still be using
        helper = body(self.scan, "void WiFiScan::stopBleScan() {")
        shutdown = body(self.scan, "bool WiFiScan::shutdownBLE() {")
        for safe in (helper, shutdown):
            self.assertLess(safe.index("setMaxResults(0xFF)"), safe.index("pBLEScan->stop()"))
            self.assertLess(safe.index("bt_cb_busy &&"), safe.index("clearResults()"))
        self.assertEqual(self.scan.count("pBLEScan->stop()"), 2)

    def test_stealth_never_saves_settings(self) -> None:
        branch = self.core.split('if (name == "stealth") {', 1)[1].split("return true;", 1)[0]
        self.assertIn("setStealth(true)", branch)
        self.assertNotIn("saveSetting", branch + body(self.core, "void NeuralCore::setStealth("))

    def test_mission_survives_its_own_step_change(self) -> None:
        self.assertIn("if (!neural_obj.isMissionStepping()) neural_obj.stopMission();", self.cli)

    def test_mission_step_timer_uses_a_fresh_clock(self) -> None:
        # The loop timestamp can predate mission_step_start_ms, and the unsigned
        # difference then expires the first step at once.
        self.assertIn("now = millis();", body(self.core, "void NeuralCore::updateMission("))

    def test_patrol_only_uses_known_profiles(self) -> None:
        spec = re.search(r'#define NM_PATROL_SPEC\s+"([^"]+)"', read(FIRMWARE / "NeuralCore.h"))
        for step in spec.group(1).split(","):
            name, seconds = step.split(":")
            self.assertIn(f'if (name == "{name}")', self.core)
            self.assertGreater(int(seconds), 0)

    def test_default_flash_never_writes_the_settings_partition(self) -> None:
        default = self.flash.rsplit("else", 1)[1]
        self.assertIn('flash 0xe000 "$OTADATA" 0x10000 "$IMG"', default)
        self.assertNotIn("flash 0x0", default)


if __name__ == "__main__":
    unittest.main()
