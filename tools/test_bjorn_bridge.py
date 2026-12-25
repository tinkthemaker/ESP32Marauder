#!/usr/bin/env python3
"""Unit tests for bjorn_neural_bridge.py."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bjorn_neural_bridge as bnb  # noqa: E402


class FakeLink:
    def __init__(self) -> None:
        self.connected = True
        self.transport = "tcp://127.0.0.1:7777"
        self.cmds: list[str] = []

    def ping(self):
        return {"protocol": 1, "command": "ping", "status": "success"}

    def status(self):
        return {"protocol": 1, "command": "status", "status": "success", "battery_pct": 95, "brand": "NEURAL MARAUDER"}

    def run_json_cmd(self, cmd: str, expected_command: str | None = None, timeout: float = 5.0):
        self.cmds.append(cmd)
        return {"protocol": 1, "command": expected_command or "ok", "status": "success"}

    def command(self, cmd: str, wait: float = 1.5):
        self.cmds.append(cmd)
        return "ok"

    def list_json(self, kind: str):
        if kind == "ap":
            return {
                "status": "success",
                "items": [
                    {"bssid": "24:0A:C4:11:22:33", "ssid": "LabAP", "ch": 6, "rssi": -45},
                    {"bssid": "02:00:00:00:00:01", "ssid": "TP-LINK_TEST", "ch": 1, "rssi": -55},
                ],
            }
        if kind == "probe":
            return {"status": "success", "items": [{"ssid": "CorpWiFi", "requests": 3}]}
        if kind == "ble":
            return {
                "status": "success",
                "items": [
                    {"mac": "80:E1:26:01:02:03", "name": "FlipTest", "type": "Flipper", "rssi": -51},
                ],
            }
        return {"status": "success", "items": []}

    def close(self) -> None:
        self.connected = False


class BjornBridgeTests(unittest.TestCase):
    def test_synthesis_correlation_and_rf_status(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            data_dir = Path(td)
            (data_dir / "livestatus.csv").write_text(
                "Total Open Ports,Alive Hosts Count,All Known Hosts Count,Vulnerabilities Count\n"
                "12,3,4,0\n",
                encoding="utf-8",
            )
            (data_dir / "netkb.csv").write_text(
                "MAC Address,IPs,Hostnames,Alive,Ports\n"
                "STANDALONE,STANDALONE,STANDALONE,0,0\n"
                "24:0a:c4:11:22:33,192.168.1.50,esp-node,1,80;443\n"
                "70:4f:57:aa:bb:cc,192.168.1.1,router,1,53;80\n"
                "172.20.2.1_NoHostname,172.20.2.1,,1,22\n",
                encoding="utf-8",
            )

            lan = bnb.read_bjorn_lan(data_dir)
            self.assertEqual(len(lan["hosts"]), 3)
            self.assertEqual(lan["livestatus"]["total_open_ports"], 12)

            store = bnb.SynthesisStore(data_dir / "neural_synthesis.db")
            fake = FakeLink()
            brain = bnb.SynthesisBrain(
                link=fake,
                store=store,
                bjorn_data_dir=data_dir,
                rf_status_path=data_dir / "rf_status.json",
                dwell_s=0.05,
                rest_s=0.05,
            )

            try:
                res = brain.run_cycle(forced_mode="probe")
                self.assertTrue(res["ok"])
                self.assertEqual(res["delta"]["aps_new"], 2)
                self.assertEqual(res["delta"]["probes_new"], 1)
                self.assertEqual(res["delta"]["ble_new"], 1)
                self.assertEqual(res["delta"]["alerts_new"], 1)

                rf_status = json.loads((data_dir / "rf_status.json").read_text(encoding="utf-8"))
                self.assertTrue(rf_status["connected"])
                self.assertEqual(rf_status["battery_pct"], 95)
                self.assertIn("RF:2AP 1BLE 1PRB", rf_status["eink_line"])
                self.assertLessEqual(len(rf_status["eink_line"]), 64)

                snap = brain.full_synthesis()
                corr_kinds = {c["kind"] for c in snap["correlations"]}
                self.assertIn("MAC_MATCH", corr_kinds)
                self.assertIn("VENDOR_OVERLAP", corr_kinds)
                self.assertIn("RF_ALERT", corr_kinds)
                self.assertEqual(snap["counts"]["lan_hosts"], 3)
                self.assertEqual(snap["counts"]["aps"], 2)
                self.assertEqual(snap["counts"]["alerts"], 1)
                self.assertTrue(any(c.startswith("bjorn sync 3 3 12 1 ") for c in fake.cmds))

                refresh_res = brain.handle_command("eink_refresh", "")
                self.assertTrue(refresh_res["ok"])
                self.assertTrue((data_dir / "eink_refresh.flag").exists())
            finally:
                store.close()


if __name__ == "__main__":
    unittest.main()
