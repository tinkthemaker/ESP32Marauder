#!/usr/bin/env python3
"""The Cardputer link must survive USB drops and report link-down errors cleanly."""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bjorn_neural_bridge as bnb  # noqa: E402
import marauder_tcp_bridge as mtb  # noqa: E402


class FakeSerial:
    def __init__(self, broken: bool = False) -> None:
        self.broken = broken
        self.is_open = True
        self.reads = 0

    def read(self, _n: int) -> bytes:
        if self.broken:
            raise OSError("device unplugged")
        self.reads += 1
        time.sleep(0.01)
        return b""

    def close(self) -> None:
        self.is_open = False


class LinkResilienceTests(unittest.TestCase):
    def test_command_with_link_down_returns_503_json(self) -> None:
        brain = mock.Mock()
        brain.handle_command.side_effect = ConnectionError("Cardputer link unavailable")
        server = ThreadingHTTPServer(("127.0.0.1", 0), bnb.make_handler(brain))
        server.handle_error = lambda *_a: None
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            req = urllib.request.Request(
                f"http://127.0.0.1:{server.server_port}/api/command",
                data=b'{"action":"audio","value":"beep"}',
            )
            with self.assertRaises(urllib.error.HTTPError) as ctx:
                urllib.request.urlopen(req, timeout=5)
            self.assertEqual(ctx.exception.code, 503)
            body = json.loads(ctx.exception.read())
            ctx.exception.close()
            self.assertEqual(body, {"ok": False, "error": "Cardputer link unavailable"})
        finally:
            server.shutdown()
            server.server_close()

    def test_relay_reopens_serial_after_usb_drop(self) -> None:
        dead, alive = FakeSerial(broken=True), FakeSerial()
        opens = [dead, OSError("not enumerated yet"), alive]
        with mock.patch.object(mtb.maractl, "_open_serial_no_reset", side_effect=opens), \
                mock.patch.object(mtb, "SERIAL_RETRY_S", 0.01, create=True):
            relay = mtb.SerialTcpBridge("COMX", 115200, "127.0.0.1", 0)
            t = threading.Thread(target=relay._serial_to_tcp, daemon=True)
            t.start()
            try:
                deadline = time.time() + 2
                while not alive.reads and time.time() < deadline:
                    time.sleep(0.01)
                self.assertGreater(alive.reads, 0)
                self.assertFalse(dead.is_open)
                self.assertIs(relay.ser, alive)
            finally:
                relay.stop_event.set()
                t.join(2)
                relay.server_sock.close()

    def _brain(self, link):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        data = Path(td.name)
        store = bnb.SynthesisStore(data / "s.db")
        self.addCleanup(store.close)
        return bnb.SynthesisBrain(link, store, data, data / "rf_status.json", 0.01, 0.01)

    def test_failing_mode_does_not_starve_the_others(self) -> None:
        link = mock.Mock(connected=True, transport="fake")
        link.status.return_value = {}
        link.run_json_cmd.side_effect = TimeoutError("no reply")
        brain = self._brain(link)
        modes = [brain.run_cycle()["mode"] for _ in brain.MODES]
        self.assertEqual(sorted(modes), sorted(brain.MODES))

    def test_profile_start_allows_for_slow_ble_log_creation(self) -> None:
        # Measured 13.7 s on a Cardputer with ~250 files in /ble.
        link = mock.Mock(connected=True, transport="fake")
        link.status.return_value = {}
        link.run_json_cmd.return_value = {"status": "success"}
        self._brain(link).handle_command("profile", "ble")
        self.assertGreaterEqual(link.run_json_cmd.call_args.kwargs["timeout"], 30)


if __name__ == "__main__":
    unittest.main()
