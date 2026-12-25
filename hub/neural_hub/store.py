"""History on the Pi: permission records, scans, what they found, and reports."""

from __future__ import annotations

import json
import os
import sqlite3
import threading
import time
from dataclasses import asdict, replace
from pathlib import Path
from typing import Any

from .permission import NetworkRecord

SCHEMA = """
CREATE TABLE IF NOT EXISTS networks (
  id INTEGER PRIMARY KEY, ssid TEXT NOT NULL, router_mac TEXT NOT NULL,
  record TEXT NOT NULL, closed INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS scans (
  id INTEGER PRIMARY KEY, network_id INTEGER NOT NULL REFERENCES networks(id) ON DELETE CASCADE,
  profile TEXT NOT NULL, targets TEXT NOT NULL, exclude TEXT NOT NULL,
  started INTEGER NOT NULL, ended INTEGER, outcome TEXT NOT NULL DEFAULT 'running',
  hosts TEXT NOT NULL DEFAULT '[]', vulns TEXT, report TEXT
);
CREATE TABLE IF NOT EXISTS usage (
  at INTEGER NOT NULL, model TEXT NOT NULL, tokens_in INTEGER NOT NULL, tokens_out INTEGER NOT NULL
);
"""


class Store:
    def __init__(self, path: str | Path) -> None:
        if str(path) != ":memory:":
            Path(path).parent.mkdir(parents=True, exist_ok=True)
            os.close(os.open(path, os.O_CREAT | os.O_RDWR, 0o600))
        self._lock = threading.RLock()
        self._db = sqlite3.connect(path, check_same_thread=False)
        self._db.row_factory = sqlite3.Row
        self._db.execute("PRAGMA foreign_keys = ON")
        self._db.execute("PRAGMA journal_mode = WAL")
        self._db.execute("PRAGMA synchronous = FULL")  # The power bank can go at any time
        self._db.execute("PRAGMA secure_delete = ON")  # Deleting a visit removes its data
        self._db.executescript(SCHEMA)
        # Power lost mid-scan: keep what was saved, but never call it complete
        self._write("UPDATE scans SET outcome = 'interrupted', ended = started WHERE outcome = 'running'")

    def close(self) -> None:
        with self._lock:
            self._db.close()

    def _write(self, sql: str, values: tuple = ()) -> int:
        with self._lock, self._db:
            return self._db.execute(sql, values).lastrowid or 0

    def _rows(self, sql: str, values: tuple = ()) -> list[sqlite3.Row]:
        with self._lock:
            return self._db.execute(sql, values).fetchall()

    # Permission records

    def add_network(self, record: NetworkRecord) -> NetworkRecord:
        """Saving a network again replaces its permission; its history stays with the old record."""
        with self._lock:
            for old in self.networks():
                if (old.ssid, old.router_mac) == (record.ssid, record.router_mac):
                    self.close_network(old.id or 0)
            values = asdict(replace(record, id=None))
            row = self._write(
                "INSERT INTO networks (ssid, router_mac, record) VALUES (?, ?, ?)",
                (record.ssid, record.router_mac, json.dumps(values)),
            )
        return replace(record, id=row)

    @staticmethod
    def _record(row: sqlite3.Row) -> NetworkRecord:
        values = json.loads(row["record"])
        values["exclude"] = tuple(values["exclude"])
        return NetworkRecord(**{**values, "id": row["id"]})

    def networks(self) -> list[NetworkRecord]:
        return [self._record(r) for r in self._rows("SELECT * FROM networks WHERE closed = 0 ORDER BY id")]

    def network(self, record_id: int) -> NetworkRecord | None:
        rows = self._rows("SELECT * FROM networks WHERE id = ? AND closed = 0", (record_id,))
        return self._record(rows[0]) if rows else None

    def find_network(self, ssid: str, router_mac: str) -> NetworkRecord | None:
        return next((r for r in self.networks() if (r.ssid, r.router_mac) == (ssid, router_mac)), None)

    def close_network(self, record_id: int) -> None:
        self._write("UPDATE networks SET closed = 1 WHERE id = ?", (record_id,))

    def delete_network(self, record_id: int) -> None:
        """Permission, scans and reports of one network, gone in one step."""
        row = self._rows("SELECT ssid, router_mac FROM networks WHERE id = ?", (record_id,))
        if row:
            self._write("DELETE FROM networks WHERE ssid = ? AND router_mac = ?", tuple(row[0]))
            with self._lock:
                self._db.execute("PRAGMA wal_checkpoint(TRUNCATE)")

    # Scans

    def start_scan(self, network_id: int, profile: str, targets: str, exclude: tuple[str, ...]) -> int:
        return self._write(
            "INSERT INTO scans (network_id, profile, targets, exclude, started) VALUES (?, ?, ?, ?, ?)",
            (network_id, profile, targets, json.dumps(exclude), int(time.time())),
        )

    def save_hosts(self, scan_id: int, hosts: list[dict[str, Any]]) -> None:
        self._write("UPDATE scans SET hosts = ? WHERE id = ?", (json.dumps(hosts), scan_id))

    def end_scan(self, scan_id: int, outcome: str) -> None:
        self._write("UPDATE scans SET outcome = ?, ended = ? WHERE id = ?", (outcome, int(time.time()), scan_id))

    def save_vulns(self, scan_id: int, vulns: dict[str, list[dict]]) -> None:
        self._write("UPDATE scans SET vulns = ? WHERE id = ?", (json.dumps(vulns), scan_id))

    def save_report(self, scan_id: int, report: dict[str, Any]) -> None:
        self._write("UPDATE scans SET report = ? WHERE id = ?", (json.dumps(report), scan_id))

    @staticmethod
    def _scan(row: sqlite3.Row) -> dict[str, Any]:
        scan = dict(row)
        for key in ("exclude", "hosts", "vulns", "report"):
            scan[key] = json.loads(scan[key]) if scan[key] else None
        return scan

    def scan(self, scan_id: int) -> dict[str, Any] | None:
        rows = self._rows(
            "SELECT scans.*, ssid FROM scans JOIN networks ON networks.id = network_id WHERE scans.id = ?", (scan_id,)
        )
        return self._scan(rows[0]) if rows else None

    def scans(self, ssid: str = "", router_mac: str = "", limit: int = 20) -> list[dict[str, Any]]:
        """Newest first. A network's scans are found across renewed permission records."""
        return [self._scan(r) for r in self._rows(
            "SELECT scans.*, ssid FROM scans JOIN networks ON networks.id = network_id "
            "WHERE (? = '' OR (ssid = ? AND router_mac = ?)) ORDER BY scans.id DESC LIMIT ?",
            (ssid, ssid, router_mac, limit),
        )]

    def unfinished_reports(self) -> list[int]:
        return [r["id"] for r in self._rows(
            "SELECT id FROM scans WHERE report IS NULL AND outcome != 'running' AND hosts != '[]' ORDER BY id"
        )]

    def add_usage(self, model: str, tokens_in: int, tokens_out: int) -> None:
        self._write("INSERT INTO usage VALUES (?, ?, ?, ?)", (int(time.time()), model, tokens_in, tokens_out))
