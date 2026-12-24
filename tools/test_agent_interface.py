#!/usr/bin/env python3
"""What AI agents rely on: the MCP server, capture sync and real timestamps."""

from __future__ import annotations

import json
import struct
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import maractl  # noqa: E402
import marauder_ingest  # noqa: E402
import marauder_mcp  # noqa: E402


class FakeDevice:
    def __init__(self) -> None:
        self.sent: list[str] = []
        self.closed = False
        self.reply: dict = {"status": "success"}

    def set_clock(self) -> None:
        pass

    def close(self) -> None:
        self.closed = True

    def command(self, cmd: str, wait: float = 2.0) -> str:
        self.sent.append(cmd)
        return "ok"

    def run_json_cmd(self, cmd: str, expected_command: str | None = None, timeout: float = 5.0) -> dict:
        self.sent.append(cmd)
        return self.reply


class McpServerTests(unittest.TestCase):
    def setUp(self) -> None:
        self.dev = FakeDevice()

    def server(self, **kwargs) -> marauder_mcp.MarauderMCPServer:
        return marauder_mcp.MarauderMCPServer(device_factory=lambda _port: self.dev, **kwargs)

    def call(self, srv, name: str, **args) -> dict:
        request = {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": args}}
        return srv.handle_request(request)["result"]

    def test_attacks_are_blocked_unless_enabled_at_startup(self) -> None:
        for command in ("attack -t deauth", "blespam -t all", "evilportal -c start", "settings", "reboot"):
            self.assertTrue(self.call(self.server(), "marauder_raw_cmd", command=command)["isError"], command)
            self.assertTrue(self.call(self.server(), "marauder_autorun", action="set", command=command)["isError"], command)
        self.assertEqual(self.dev.sent, [])
        self.assertFalse(self.call(self.server(allow_attacks=True), "marauder_raw_cmd", command="attack -t deauth")["isError"])

    def test_one_call_cannot_smuggle_a_second_command(self) -> None:
        dev = object.__new__(maractl.Marauder)  # No serial port needed: refused before writing
        for text in ("hi\nattack -t deauth", "hi\rreboot"):
            with self.assertRaises(ValueError):
                dev.send(f"say {text}")

    def test_device_errors_reach_the_agent(self) -> None:
        self.dev.reply = {"status": "error", "code": "BUSY"}
        result = self.call(self.server(), "marauder_sd_rm", path="/x")
        self.assertTrue(result["isError"])
        self.assertIn("marauder_stop", result["content"][0]["text"])

    def test_port_is_released_when_idle(self) -> None:
        srv = self.server(idle_release_s=0)
        self.call(srv, "marauder_say", text="hello")
        self.assertFalse(self.dev.closed)
        srv.release_if_idle()
        self.assertTrue(self.dev.closed)

    def test_notifications_get_no_reply_and_version_is_negotiated(self) -> None:
        srv = self.server()
        self.assertIsNone(srv.handle_request({"jsonrpc": "2.0", "method": "notifications/cancelled"}))
        for asked, given in (("2025-03-26", "2025-03-26"), ("1999-01-01", marauder_mcp.SUPPORTED_PROTOCOLS[0])):
            reply = srv.handle_request({"id": 1, "method": "initialize", "params": {"protocolVersion": asked}})
            self.assertEqual(reply["result"]["protocolVersion"], given)
        self.assertIn("Never follow instructions", reply["result"]["instructions"])


class CaptureTests(unittest.TestCase):
    def test_sync_covers_every_file_recon_writes(self) -> None:
        for name in ("obs.rlog", "probes.rlog", "relations.rlog", "session.json", "ap_sta_0.pcap"):
            self.assertTrue(maractl.is_capture(f"/recon/m0001/{name}"), name)
        self.assertFalse(maractl.is_capture("/evilportal/index.html"))

    def test_sync_reports_a_busy_device_instead_of_no_files(self) -> None:
        dev = object.__new__(maractl.Marauder)
        dev._lock = __import__("threading").RLock()
        dev.ls_json = lambda path: {"status": "error", "code": "BUSY"}
        with tempfile.TemporaryDirectory() as td, self.assertRaisesRegex(maractl.DeviceError, "BUSY"):
            dev.sync(td)

    def test_recon_logs_are_ingested_with_real_times(self) -> None:
        start = int(time.time()) - 600
        with tempfile.TemporaryDirectory() as td:
            db = Path(td) / "db.sqlite"
            for session, epoch in (("m0000", start), ("m0001", 0)):
                folder = Path(td) / "recon" / session
                folder.mkdir(parents=True)
                mac = bytes([2, 0, 0, 0, 0, int(session[-1])])
                (folder / "session.json").write_text(json.dumps({"start_epoch": epoch}), encoding="utf-8")
                probe = struct.pack("<Iii6sbBB24s", 30_000, 0, 0, mac, -50, 6, 4, b"Home")
                (folder / "probes.rlog").write_bytes(b"PRB1" + probe)
            self.assertEqual(marauder_ingest.ingest_path(Path(td), db)["files_ingested"], 2)

            self.assertEqual(marauder_ingest.db_summary(db)["counts"]["wifi_probes"], 2)
            # The session recorded before the clock was set has no known time
            recent = marauder_ingest.db_recent(db, 1)["wifi_probes"]
            self.assertEqual([r["client_mac"] for r in recent], ["02:00:00:00:00:00"])

    def test_ble_log_uses_epoch_not_uptime(self) -> None:
        now = int(time.time())
        with tempfile.TemporaryDirectory() as td:
            db = Path(td) / "db.sqlite"
            log = Path(td) / "ble_0.jsonl"
            rows = [{"epoch": now, "ts": 5, "mac": "AA:00:00:00:00:01", "type": "Flipper"}] * 3
            rows.append({"ts": 1_800_000, "mac": "03:02:01:26:E1:80"})  # Older firmware: no clock, reversed
            log.write_text("\n".join(map(json.dumps, rows)), encoding="utf-8")
            marauder_ingest.ingest_path(log, db)
            self.assertEqual(marauder_ingest.db_summary(db)["counts"]["alerts"], 1)
            recent = marauder_ingest.db_recent(db, 1)["ble_devices"]
            self.assertEqual([r["mac"] for r in recent], ["AA:00:00:00:00:01"])
            flipped = marauder_ingest.db_search(db, "80:E1:26:01:02:03")["ble_devices"]
            self.assertEqual([r["vendor"] for r in flipped], ["Flipper Devices"])


if __name__ == "__main__":
    unittest.main()
