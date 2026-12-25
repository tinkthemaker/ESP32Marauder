"""What the hub is doing, kept in a small file for an optional screen to read.

The screen runs as its own service and can't ask the hub for anything. The file holds
only what the screen may show, because anyone nearby can read an e-paper display.
"""

from __future__ import annotations

import json
import logging
import os
import threading
import time
from pathlib import Path
from typing import Any, Callable

from .report import LEVELS
from .text import clean, for_screen

log = logging.getLogger("neural_hub")
POLL_S = 2.0
NETWORK_S = 30.0  # Looking up the network starts several programs, which is slow on a Pi Zero
REWRITE_S = 60.0  # Tells the screen that the hub is still alive


def last_check(scan: dict[str, Any] | None) -> dict[str, Any] | None:
    if scan is None or scan["outcome"] == "running":
        return None
    hosts, report = scan["hosts"] or [], scan["report"]
    levels = [f["level"] for f in report["findings"]] if report else []
    return {
        "at": scan["started"], "complete": scan["outcome"] == "complete", "devices": len(hosts),
        "open_ports": sum(len(h["ports"]) for h in hosts),
        # None until the model has ranked the results
        "ranked": {level: levels.count(level) for level in LEVELS} if report and report["by"] != "hub" else None,
    }


class StatusFile:
    def __init__(self, path: Path, service: Any, clock: Callable[[], float] = time.monotonic) -> None:
        self.path, self.service, self._clock = path, service, clock
        self._network: Any = None
        self._looked = self._written = float("-inf")
        self._last = ""

    def start(self) -> None:
        threading.Thread(target=self._run, name="status", daemon=True).start()

    def _run(self) -> None:
        while True:
            try:
                self.update()
            except Exception:
                log.exception("status not written")
            time.sleep(POLL_S)

    def read(self) -> dict[str, Any]:
        service, now = self.service, self._clock()
        if now - self._looked >= NETWORK_S:
            self._network, self._looked = service.scanner.network(), now
        current = self._network
        record = service.store.find_network(current.ssid, current.router_mac) if current else None
        scans = service.store.scans(current.ssid, current.router_mac, 2) if current else []
        finished = next((s for s in scans if s["outcome"] != "running"), None)
        return {
            "phase": "approval" if service.waiting_for_approval else "checking" if service.scanner.running else "ready",
            "step": service.last_step, "cardputer": service.link.connected,
            "network": for_screen(clean(current.ssid, 32)) if current else "",
            "permission": "" if record is None else "mine" if record.mine else "visit",
            "ends": record.ends if record else None,
            "waiting": len(service.store.unfinished_reports()), "check": last_check(finished),
        }

    def update(self) -> None:
        text, now = json.dumps(self.read()), self._clock()
        if text == self._last and now - self._written < REWRITE_S:
            return
        new = self.path.with_suffix(".new")
        new.write_text(text, encoding="utf-8")
        os.chmod(new, 0o644)
        new.replace(self.path)  # The screen never sees half a file
        self._last, self._written = text, now
