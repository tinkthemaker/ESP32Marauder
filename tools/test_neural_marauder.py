#!/usr/bin/env python3
"""Unit tests for NEURAL MARAUDER firmware contracts, maractl, ingest, and MCP server."""

from __future__ import annotations

import json
import re
import sqlite3
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import maractl  # noqa: E402
import marauder_ingest  # noqa: E402
import marauder_mcp  # noqa: E402


def _make_pcap(packets: list[bytes], linktype: int = 105) -> bytes:
    gh = struct.pack("<IHHIIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, linktype)
    body = bytearray(gh)
    for i, pkt in enumerate(packets):
        body += struct.pack("<IIII", 1700000000 + i, 0, len(pkt), len(pkt))
        body += pkt
    return bytes(body)


def _radiotap_hdr(freq_mhz: int = 2437, rssi: int = -55) -> bytes:
    # version=0, pad=0, len=14, present=0x28 (bit3 Channel + bit5 dBm Signal)
    return struct.pack("<BBHIHHbB", 0, 0, 14, (1 << 3) | (1 << 5), freq_mhz, 0x0080, rssi, 0)


def _mgmt_frame(subtype: int, addr1: bytes, addr2: bytes, addr3: bytes, body: bytes) -> bytes:
    fc = (subtype << 4) | 0x00  # type 0 (mgmt)
    hdr = struct.pack("<HH6s6s6sH", fc, 0, addr1, addr2, addr3, 0)
    return hdr + body


class NeuralMarauderTests(unittest.TestCase):
    def test_configs_cardputer_hardware_contract(self) -> None:
        configs = (ROOT / "esp32_marauder" / "configs.h").read_text(encoding="utf-8")
        self.assertIn('#define NEURAL_BRAND     "NEURAL MARAUDER"', configs)
        block = configs.split(
            "#if defined(MARAUDER_CARDPUTER) || defined(MARAUDER_CARDPUTER_ADV)", 1
        )[1].split("#ifdef MARAUDER_MINI", 1)[0]
        self.assertIn("#define HAS_BATTERY", block)
        self.assertIn("#define BATTERY_ADC_PIN 10", block)
        self.assertIn("#define HAS_NEOPIXEL_LED", block)
        self.assertRegex(configs, re.compile(r"#elif defined\(MARAUDER_CARDPUTER\) \|\| defined\(MARAUDER_CARDPUTER_ADV\)\s+#define PIN 21"))

    def test_maractl_parse_frame_line(self) -> None:
        self.assertIsNone(maractl.parse_frame_line("plain text output"))
        self.assertIsNone(maractl.parse_frame_line("@MARAUDER:DATA:AAAA"))
        self.assertIsNone(maractl.parse_frame_line("@MARAUDER:END:deadbeef"))
        parsed = maractl.parse_frame_line('@MARAUDER:{"protocol":1,"command":"ping","status":"success","uptime_ms":123}')
        self.assertIsNotNone(parsed)
        self.assertEqual(parsed["command"], "ping")
        self.assertEqual(parsed["uptime_ms"], 123)

    def test_ingest_pcap_beacon_probe_deauth_and_idempotency(self) -> None:
        bssid = bytes.fromhex("240ac4112233")  # Espressif OUI
        client = bytes.fromhex("a483e7445566")  # Apple OUI
        bcast = bytes.fromhex("ffffffffffff")

        beacon_body = b"\x00" * 12 + bytes([0, 9]) + b"CyberLab1" + bytes([3, 1, 6])
        beacon = _radiotap_hdr(2437, -48) + _mgmt_frame(8, bcast, bssid, bssid, beacon_body)

        probe_body = bytes([0, 11]) + b"HomeNetwork"
        probe = _radiotap_hdr(2412, -62) + _mgmt_frame(4, bcast, client, bcast, probe_body)

        deauth_body = struct.pack("<H", 7)
        deauth = _radiotap_hdr(2437, -40) + _mgmt_frame(12, client, bssid, bssid, deauth_body)

        raw_pcap = _make_pcap([beacon, probe, deauth], linktype=127)

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            pcap_file = td_path / "test_cap.pcap"
            pcap_file.write_bytes(raw_pcap)

            ble_file = td_path / "ble_0.jsonl"
            ble_file.write_text(
                json.dumps({"ts": 1000, "mac": "80:E1:26:01:02:03", "rssi": -50, "name": "FlipperTest", "type": "Flipper", "mfg": "0x0fba", "svc": ""})
                + "\n"
                + json.dumps({"ts": 1005, "mac": "58:8E:81:AA:BB:CC", "rssi": -66, "name": "FlockCam", "type": "Flock", "mfg": "0x0000", "svc": "fe2c"})
                + "\n",
                encoding="utf-8",
            )

            db_path = td_path / "nm.db"
            res1 = marauder_ingest.ingest_path(td_path, db_path)
            self.assertEqual(res1["files_ingested"], 2)
            self.assertEqual(res1["files_skipped"], 0)

            # Second pass must skip both files by SHA-256
            res2 = marauder_ingest.ingest_path(td_path, db_path)
            self.assertEqual(res2["files_ingested"], 0)
            self.assertEqual(res2["files_skipped"], 2)

            summary = marauder_ingest.db_summary(db_path)
            self.assertEqual(summary["counts"]["wifi_aps"], 1)
            self.assertEqual(summary["counts"]["wifi_probes"], 1)
            self.assertEqual(summary["counts"]["wifi_deauths"], 1)
            self.assertEqual(summary["counts"]["ble_devices"], 2)
            self.assertEqual(summary["counts"]["alerts"], 2)

            srch = marauder_ingest.db_search(db_path, "HomeNetwork")
            self.assertEqual(len(srch["wifi_probes"]), 1)
            self.assertEqual(srch["wifi_probes"][0]["vendor"], "Apple")

            conn = sqlite3.connect(db_path)
            ap_row = conn.execute("SELECT ssid, vendor, channel, best_rssi FROM wifi_aps").fetchone()
            conn.close()
            self.assertEqual(ap_row, ("CyberLab1", "Espressif", 6, -48))

    def test_mcp_server_jsonrpc_dispatch(self) -> None:
        class FakeDevice:
            def __init__(self) -> None:
                self.cmds: list[str] = []

            def status(self):
                return {"protocol": 1, "command": "status", "status": "success", "battery_pct": 88}

            def run_json_cmd(self, cmd: str, expected_command: str | None = None, timeout: float = 5.0):
                self.cmds.append(cmd)
                return {"protocol": 1, "command": expected_command or "ok", "status": "success", "cmd": cmd}

            def list_json(self, kind: str):
                return {"protocol": 1, "command": "list", "kind": kind, "status": "success", "items": []}

            def ls_json(self, path: str):
                return {"protocol": 1, "command": "ls", "path": path, "status": "success", "entries": []}

            def set_clock(self):
                pass

            def close(self):
                pass

        fake = FakeDevice()
        with tempfile.TemporaryDirectory() as td:
            srv = marauder_mcp.MarauderMCPServer(
                port="COM99",
                db_path=Path(td) / "test.db",
                device_factory=lambda _p: fake,
            )

            init_resp = srv.handle_request({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
            self.assertEqual(init_resp["result"]["serverInfo"]["name"], "neural-marauder-mcp")

            list_resp = srv.handle_request({"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
            tool_names = {t["name"] for t in list_resp["result"]["tools"]}
            self.assertIn("marauder_status", tool_names)
            self.assertIn("marauder_sync", tool_names)
            self.assertIn("marauder_hardware", tool_names)

            call_resp = srv.handle_request({
                "jsonrpc": "2.0",
                "id": 3,
                "method": "tools/call",
                "params": {"name": "marauder_status", "arguments": {}},
            })
            payload = json.loads(call_resp["result"]["content"][0]["text"])
            self.assertEqual(payload["battery_pct"], 88)

            hw_resp = srv.handle_request({
                "jsonrpc": "2.0",
                "id": 4,
                "method": "tools/call",
                "params": {"name": "marauder_hardware", "arguments": {"subsystem": "audio", "action": "beep"}},
            })
            self.assertFalse(hw_resp["result"]["isError"])
            self.assertIn("audio beep", fake.cmds)


if __name__ == "__main__":
    unittest.main()
