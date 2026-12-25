#!/usr/bin/env python3
"""bjorn_neural_bridge - Pure-stdlib Pi Zero W daemon synthesizing Bjorn LAN intel
with NEURAL MARAUDER (M5Stack Cardputer v1.0) Wi-Fi/BLE RF intelligence.

Transports (auto-detected, or set --device / NEURAL_DEVICE):
  - Direct USB-OTG:  /dev/ttyACM0 (POSIX termios 115200 8N1 raw, HUPCL cleared)
  - Desk TCP bridge: tcp://127.0.0.1:7777 (via Windows reverse SSH tunnel)

Provides:
  - SQLite synthesis DB:  /home/bjorn/Bjorn/data/neural_synthesis.db
  - Atomic e-ink status:  /home/bjorn/Bjorn/data/rf_status.json
  - Tactical Amber Web UI & JSON API on http://0.0.0.0:8001
"""

from __future__ import annotations

import argparse
import csv
import errno
import html
import json
import math
import os
import re
import select
import signal
import socket
import sqlite3
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Callable
from urllib.parse import urlparse

try:
    import termios
    import tty
except ImportError:
    termios = None
    tty = None

FRAME_PREFIX = "@MARAUDER:"
DATA_PREFIX = "@MARAUDER:DATA:"
END_PREFIX = "@MARAUDER:END:"
MAC_RE = re.compile(r"^[0-9A-F]{2}(?::[0-9A-F]{2}){5}$")

BUILTIN_OUIS: dict[str, str] = {
    "00:03:93": "Apple", "00:0A:95": "Apple", "00:17:F2": "Apple",
    "00:1B:63": "Apple", "00:1E:C2": "Apple", "00:25:00": "Apple",
    "04:0C:CE": "Apple", "14:7D:DA": "Apple", "28:CF:E9": "Apple",
    "3C:15:C2": "Apple", "54:26:96": "Apple", "60:03:08": "Apple",
    "70:56:81": "Apple", "88:66:5A": "Apple", "A4:83:E7": "Apple",
    "AC:BC:32": "Apple", "BC:52:B7": "Apple", "D0:E1:40": "Apple",
    "F0:18:98": "Apple",
    "18:FE:34": "Espressif", "24:0A:C4": "Espressif", "24:6F:28": "Espressif",
    "30:AE:A4": "Espressif", "34:85:18": "Espressif", "3C:71:BF": "Espressif",
    "48:27:E2": "Espressif", "58:BF:25": "Espressif", "7C:9E:BD": "Espressif",
    "84:CC:A8": "Espressif", "94:B9:7E": "Espressif", "A0:20:A6": "Espressif",
    "AC:67:B2": "Espressif", "CC:50:E3": "Espressif", "DC:54:75": "Espressif",
    "EC:62:60": "Espressif", "F4:12:FA": "Espressif",
    "00:1A:11": "Google", "3C:5A:B4": "Google", "54:60:09": "Google",
    "94:EB:2C": "Google", "F4:F5:D8": "Google", "F8:0F:F9": "Google",
    "00:12:47": "Samsung", "00:16:32": "Samsung", "24:4B:81": "Samsung",
    "50:01:BB": "Samsung", "84:25:DB": "Samsung", "BC:14:85": "Samsung",
    "CC:07:AB": "Samsung", "E4:7C:F9": "Samsung",
    "00:1E:64": "Intel", "00:1F:3B": "Intel", "3C:A9:F4": "Intel",
    "68:05:CA": "Intel", "80:86:F2": "Intel", "A4:4C:C8": "Intel",
    "DC:53:60": "Intel",
    "00:FC:8B": "Amazon", "44:65:0D": "Amazon", "68:37:E9": "Amazon",
    "74:C2:46": "Amazon", "84:D6:D0": "Amazon", "F0:27:2D": "Amazon",
    "00:15:6D": "Ubiquiti", "04:18:D6": "Ubiquiti", "18:E8:29": "Ubiquiti",
    "24:5A:4C": "Ubiquiti", "44:D9:E7": "Ubiquiti", "74:83:C2": "Ubiquiti",
    "80:2A:A8": "Ubiquiti", "F0:9F:C2": "Ubiquiti",
    "00:00:0C": "Cisco", "00:1B:D5": "Cisco", "00:26:CB": "Cisco",
    "58:AC:78": "Cisco", "F4:CF:E2": "Cisco",
    "14:CC:20": "TP-Link", "50:C7:BF": "TP-Link", "70:4F:57": "TP-Link",
    "98:DA:C4": "TP-Link", "B0:4E:26": "TP-Link", "C0:25:E9": "TP-Link",
    "E8:DE:27": "TP-Link",
    "00:14:6C": "Netgear", "20:4E:7F": "Netgear", "A0:40:A0": "Netgear",
    "C4:04:15": "Netgear",
    "B8:27:EB": "Raspberry Pi", "DC:A6:32": "Raspberry Pi",
    "E4:5F:01": "Raspberry Pi", "2C:CF:67": "Raspberry Pi",
    "80:E1:26": "Flipper Devices",
    "58:8E:81": "Flock Safety", "70:C9:4E": "Flock Safety", "EC:1B:BD": "Flock Safety",
    "00:50:F2": "Microsoft", "28:18:78": "Microsoft", "7C:1E:52": "Microsoft",
    "4C:FC:AA": "Tesla", "98:ED:5C": "Tesla",
    "00:04:1F": "Sony", "00:1D:0D": "Sony", "F8:46:1C": "Sony",
    "00:09:BF": "Nintendo", "34:AF:2C": "Nintendo", "98:B6:E9": "Nintendo",
}


def normalize_mac(raw: str) -> str:
    s = (raw or "").strip().upper().replace("-", ":")
    return s


def is_real_mac(mac: str) -> bool:
    return bool(MAC_RE.match(normalize_mac(mac)))


def lookup_oui(mac: str) -> str:
    norm = normalize_mac(mac)
    if not is_real_mac(norm):
        return "Unknown"
    prefix = norm[:8]
    if prefix in BUILTIN_OUIS:
        return BUILTIN_OUIS[prefix]
    try:
        if int(norm[:2], 16) & 0x02:
            return "Randomized (LAA)"
    except ValueError:
        pass
    return "Unknown"


def parse_frame_line(line: str) -> dict[str, Any] | None:
    s = line.strip()
    if not s.startswith(FRAME_PREFIX) or s.startswith(DATA_PREFIX) or s.startswith(END_PREFIX):
        return None
    try:
        obj = json.loads(s[len(FRAME_PREFIX) :])
        return obj if isinstance(obj, dict) else None
    except json.JSONDecodeError:
        return None


# "profile run ble" scans /ble on the SD card for a free log name before it replies;
# measured 13.7 s with ~250 files.
PROFILE_TIMEOUT_S = 45.0


class CardputerLink:
    """Thread-safe dual-transport link to NEURAL MARAUDER (USB-OTG or TCP bridge)."""

    def __init__(
        self,
        device: str = "auto",
        baud: int = 115200,
        on_event: Callable[[dict[str, Any]], None] | None = None,
    ) -> None:
        self.device_spec = device
        self.baud = baud
        self.on_event = on_event
        self._lock = threading.RLock()
        self._sock: socket.socket | None = None
        self._fd: int | None = None
        self._transport = "disconnected"
        self._rx_buf = bytearray()

    @property
    def transport(self) -> str:
        return self._transport

    @property
    def connected(self) -> bool:
        return self._sock is not None or self._fd is not None

    def close(self) -> None:
        with self._lock:
            if self._sock is not None:
                try:
                    self._sock.close()
                except OSError:
                    pass
                self._sock = None
            if self._fd is not None:
                try:
                    os.close(self._fd)
                except OSError:
                    pass
                self._fd = None
            self._transport = "disconnected"
            self._rx_buf.clear()

    def _resolve_target(self) -> str:
        if self.device_spec and self.device_spec != "auto":
            return self.device_spec
        if Path("/dev/ttyACM0").exists():
            return "/dev/ttyACM0"
        return "tcp://127.0.0.1:7777"

    def connect(self) -> bool:
        with self._lock:
            self.close()
            target = self._resolve_target()
            if target.startswith("tcp://"):
                parsed = urlparse(target)
                host = parsed.hostname or "127.0.0.1"
                port = parsed.port or 7777
                try:
                    sock = socket.create_connection((host, port), timeout=3.0)
                    sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    sock.setblocking(False)
                    self._sock = sock
                    self._transport = f"tcp://{host}:{port}"
                    return True
                except OSError:
                    self._transport = "disconnected"
                    return False

            # POSIX raw serial for direct USB-OTG (/dev/ttyACM0)
            if termios is None or tty is None:
                return False
            try:
                fd = os.open(target, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                attrs = termios.tcgetattr(fd)
                tty.setraw(fd)
                baud_const = getattr(termios, f"B{self.baud}", termios.B115200)
                attrs[4] = baud_const  # ispeed
                attrs[5] = baud_const  # ospeed
                attrs[2] |= termios.CLOCAL | termios.CREAD
                attrs[2] &= ~termios.HUPCL  # avoid reset pulse on close
                termios.tcsetattr(fd, termios.TCSANOW, attrs)
                termios.tcflush(fd, termios.TCIFLUSH)
                self._fd = fd
                self._transport = f"serial://{target}"
                return True
            except OSError:
                self._transport = "disconnected"
                return False

    def _ensure_connected(self) -> bool:
        if self.connected:
            return True
        return self.connect()

    def _drain_input(self) -> None:
        self._rx_buf.clear()
        for _ in range(16):
            chunk = self._read_available(timeout=0.01)
            if not chunk:
                break
        self._rx_buf.clear()

    def _read_available(self, timeout: float = 0.15) -> bytes:
        if self._sock is not None:
            r, _, _ = select.select([self._sock], [], [], max(0.0, timeout))
            if not r:
                return b""
            try:
                data = self._sock.recv(8192)
            except BlockingIOError:
                return b""
            except OSError as exc:
                self.close()
                raise ConnectionError(f"TCP read failed: {exc}") from exc
            if not data:
                self.close()
                raise ConnectionError("TCP bridge closed connection")
            return data

        if self._fd is not None:
            r, _, _ = select.select([self._fd], [], [], max(0.0, timeout))
            if not r:
                return b""
            try:
                data = os.read(self._fd, 8192)
            except OSError as exc:
                if exc.errno in (errno.EAGAIN, errno.EWOULDBLOCK):
                    return b""
                self.close()
                raise ConnectionError(f"Serial read failed: {exc}") from exc
            if not data:
                self.close()
                raise ConnectionError("Serial device disconnected")
            return data

        raise ConnectionError("Not connected")

    def _write_all(self, data: bytes) -> None:
        if self._sock is not None:
            try:
                view = memoryview(data)
                sent = 0
                deadline = time.time() + 3.0
                while sent < len(data):
                    if time.time() > deadline:
                        raise ConnectionError("TCP write timed out")
                    _, w, _ = select.select([], [self._sock], [], 0.2)
                    if not w:
                        continue
                    n = self._sock.send(view[sent:])
                    if n <= 0:
                        raise ConnectionError("TCP send returned 0")
                    sent += n
            except OSError as exc:
                self.close()
                raise ConnectionError(f"TCP write failed: {exc}") from exc
            return

        if self._fd is not None:
            try:
                os.write(self._fd, data)
            except OSError as exc:
                self.close()
                raise ConnectionError(f"Serial write failed: {exc}") from exc
            return

        raise ConnectionError("Not connected")

    def _emit_event(self, frame: dict[str, Any]) -> None:
        if self.on_event is not None:
            try:
                self.on_event(frame)
            except Exception:
                pass

    def command(self, cmd: str, wait: float = 1.8) -> str:
        with self._lock:
            if not self._ensure_connected():
                raise ConnectionError("Cardputer link unavailable")
            self._drain_input()
            self._write_all(cmd.encode("utf-8") + b"\r\n")
            out = bytearray()
            deadline = time.time() + wait
            while time.time() < deadline:
                chunk = self._read_available(timeout=0.15)
                if chunk:
                    out += chunk
                    deadline = time.time() + 0.3
            text = out.decode("utf-8", "replace")
            for line in text.splitlines():
                frame = parse_frame_line(line)
                if frame and "event" in frame and "command" not in frame:
                    self._emit_event(frame)
            return text

    def run_json_cmd(
        self,
        cmd: str,
        expected_command: str | None = None,
        timeout: float = 5.0,
    ) -> dict[str, Any]:
        with self._lock:
            if not self._ensure_connected():
                raise ConnectionError("Cardputer link unavailable")
            self._drain_input()
            self._write_all(cmd.encode("utf-8") + b"\r\n")
            deadline = time.time() + timeout
            while time.time() < deadline:
                chunk = self._read_available(timeout=0.2)
                if not chunk:
                    continue
                self._rx_buf += chunk
                while b"\n" in self._rx_buf:
                    idx = self._rx_buf.index(b"\n")
                    raw_line = bytes(self._rx_buf[:idx])
                    del self._rx_buf[: idx + 1]
                    line = raw_line.decode("utf-8", "replace").strip()
                    frame = parse_frame_line(line)
                    if not frame:
                        continue
                    if "event" in frame and "command" not in frame:
                        self._emit_event(frame)
                        continue
                    if expected_command and frame.get("command") != expected_command:
                        continue
                    if frame.get("status") in ("success", "error"):
                        return frame
            raise TimeoutError(f"Timed out waiting for JSON response to '{cmd}'")

    def ping(self) -> dict[str, Any]:
        return self.run_json_cmd("ping", expected_command="ping", timeout=2.5)

    def status(self) -> dict[str, Any]:
        return self.run_json_cmd("status", expected_command="status", timeout=4.0)

    def list_json(self, kind: str) -> dict[str, Any]:
        flag_map = {
            "ap": "-a", "sta": "-c", "ble": "-b",
            "probe": "-p", "airtag": "-t", "flipper": "-f",
        }
        flag = flag_map.get(kind.lower(), kind)
        return self.run_json_cmd(f"list {flag} --json", expected_command="list", timeout=6.0)


def read_bjorn_lan(data_dir: Path) -> dict[str, Any]:
    """Read Bjorn's netkb.csv and livestatus.csv safely."""
    hosts: list[dict[str, Any]] = []
    livestatus = {
        "total_open_ports": 0,
        "alive_hosts": 0,
        "known_hosts": 0,
        "vulnerabilities": 0,
    }

    live_path = data_dir / "livestatus.csv"
    if live_path.exists():
        try:
            with live_path.open("r", encoding="utf-8", errors="replace", newline="") as f:
                rows = list(csv.DictReader(f))
            if rows:
                r = rows[0]
                livestatus["total_open_ports"] = int(float(r.get("Total Open Ports") or 0))
                livestatus["alive_hosts"] = int(float(r.get("Alive Hosts Count") or 0))
                livestatus["known_hosts"] = int(float(r.get("All Known Hosts Count") or 0))
                livestatus["vulnerabilities"] = int(float(r.get("Vulnerabilities Count") or 0))
        except Exception:
            pass

    netkb_path = data_dir / "netkb.csv"
    if netkb_path.exists():
        try:
            with netkb_path.open("r", encoding="utf-8", errors="replace", newline="") as f:
                for row in csv.DictReader(f):
                    raw_mac = (row.get("MAC Address") or "").strip()
                    ip = (row.get("IPs") or "").strip()
                    if not raw_mac and not ip:
                        continue
                    if raw_mac.upper() == "STANDALONE" or ip.upper() == "STANDALONE":
                        continue
                    mac_norm = normalize_mac(raw_mac)
                    real_mac = is_real_mac(mac_norm)
                    key = mac_norm if real_mac else (raw_mac or ip)
                    hostname = (row.get("Hostnames") or "").strip()
                    alive_str = (row.get("Alive") or "0").strip()
                    alive = alive_str in ("1", "true", "True", "yes")
                    ports = (row.get("Ports") or "").strip()
                    vendor = lookup_oui(mac_norm) if real_mac else "Unknown"
                    hosts.append(
                        {
                            "host_key": key,
                            "mac": mac_norm if real_mac else "",
                            "ip": ip,
                            "hostname": hostname,
                            "alive": alive,
                            "ports": ports,
                            "vendor": vendor,
                        }
                    )
        except Exception:
            pass

    return {"hosts": hosts, "livestatus": livestatus}


class SynthesisStore:
    """SQLite synthesis database + cross-domain correlator."""

    def __init__(self, db_path: Path) -> None:
        self.db_path = db_path
        self.db_path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.RLock()
        self.conn = sqlite3.connect(str(db_path), check_same_thread=False)
        self.conn.row_factory = sqlite3.Row
        self._init_schema()

    def _init_schema(self) -> None:
        with self._lock:
            self.conn.executescript(
                """
                PRAGMA journal_mode=WAL;
                CREATE TABLE IF NOT EXISTS lan_hosts (
                    host_key TEXT PRIMARY KEY,
                    mac TEXT,
                    ip TEXT,
                    hostname TEXT,
                    alive INTEGER DEFAULT 0,
                    ports TEXT,
                    vendor TEXT,
                    updated_at INTEGER
                );
                CREATE TABLE IF NOT EXISTS rf_aps (
                    bssid TEXT PRIMARY KEY,
                    ssid TEXT,
                    vendor TEXT,
                    channel INTEGER,
                    best_rssi INTEGER,
                    seen_count INTEGER DEFAULT 1,
                    last_seen INTEGER
                );
                CREATE TABLE IF NOT EXISTS rf_probes (
                    ssid TEXT PRIMARY KEY,
                    requests INTEGER DEFAULT 0,
                    last_seen INTEGER
                );
                CREATE TABLE IF NOT EXISTS rf_ble (
                    mac TEXT PRIMARY KEY,
                    name TEXT,
                    device_type TEXT,
                    vendor TEXT,
                    best_rssi INTEGER,
                    seen_count INTEGER DEFAULT 1,
                    last_seen INTEGER
                );
                CREATE TABLE IF NOT EXISTS rf_alerts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    kind TEXT NOT NULL,
                    detail TEXT,
                    rssi INTEGER,
                    channel INTEGER,
                    seen_at INTEGER
                );
                CREATE TABLE IF NOT EXISTS correlations (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    kind TEXT NOT NULL,
                    summary TEXT NOT NULL,
                    severity TEXT NOT NULL,
                    mac TEXT,
                    vendor TEXT,
                    updated_at INTEGER,
                    UNIQUE(kind, summary)
                );
                CREATE TABLE IF NOT EXISTS brain_epochs (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    mode TEXT NOT NULL,
                    reward REAL NOT NULL,
                    xp_gained INTEGER NOT NULL,
                    aps_seen INTEGER,
                    probes_seen INTEGER,
                    ble_seen INTEGER,
                    ts INTEGER
                );
                """
            )
            self.conn.commit()

    def ingest_lan(self, hosts: list[dict[str, Any]]) -> None:
        now = int(time.time())
        with self._lock:
            for h in hosts:
                self.conn.execute(
                    """
                    INSERT INTO lan_hosts (host_key, mac, ip, hostname, alive, ports, vendor, updated_at)
                    VALUES (?, ?, ?, ?, ?, ?, ?, ?)
                    ON CONFLICT(host_key) DO UPDATE SET
                        mac = excluded.mac,
                        ip = excluded.ip,
                        hostname = excluded.hostname,
                        alive = excluded.alive,
                        ports = excluded.ports,
                        vendor = excluded.vendor,
                        updated_at = excluded.updated_at
                    """,
                    (
                        h["host_key"], h["mac"], h["ip"], h["hostname"],
                        1 if h["alive"] else 0, h["ports"], h["vendor"], now,
                    ),
                )
            self.conn.commit()

    def ingest_rf(
        self,
        aps: list[dict[str, Any]] | None = None,
        probes: list[dict[str, Any]] | None = None,
        ble: list[dict[str, Any]] | None = None,
    ) -> dict[str, int]:
        now = int(time.time())
        counts = {"aps_new": 0, "probes_new": 0, "ble_new": 0, "alerts_new": 0}
        with self._lock:
            for ap in aps or []:
                bssid = normalize_mac(str(ap.get("bssid", "")))
                if not bssid:
                    continue
                exists = self.conn.execute("SELECT 1 FROM rf_aps WHERE bssid = ?", (bssid,)).fetchone()
                if not exists:
                    counts["aps_new"] += 1
                ssid = str(ap.get("ssid", ""))
                ch = int(ap.get("ch", 0) or 0)
                rssi = ap.get("rssi")
                vendor = lookup_oui(bssid)
                self.conn.execute(
                    """
                    INSERT INTO rf_aps (bssid, ssid, vendor, channel, best_rssi, seen_count, last_seen)
                    VALUES (?, ?, ?, ?, ?, 1, ?)
                    ON CONFLICT(bssid) DO UPDATE SET
                        ssid = CASE WHEN excluded.ssid != '' THEN excluded.ssid ELSE rf_aps.ssid END,
                        channel = CASE WHEN excluded.channel > 0 THEN excluded.channel ELSE rf_aps.channel END,
                        best_rssi = CASE WHEN excluded.best_rssi IS NOT NULL AND (rf_aps.best_rssi IS NULL OR excluded.best_rssi > rf_aps.best_rssi)
                                         THEN excluded.best_rssi ELSE rf_aps.best_rssi END,
                        seen_count = rf_aps.seen_count + 1,
                        last_seen = excluded.last_seen
                    """,
                    (bssid, ssid, vendor, ch, rssi, now),
                )

            for p in probes or []:
                ssid = str(p.get("ssid", "")).strip()
                if not ssid:
                    continue
                exists = self.conn.execute("SELECT 1 FROM rf_probes WHERE ssid = ?", (ssid,)).fetchone()
                if not exists:
                    counts["probes_new"] += 1
                reqs = int(p.get("requests", 1) or 1)
                self.conn.execute(
                    """
                    INSERT INTO rf_probes (ssid, requests, last_seen)
                    VALUES (?, ?, ?)
                    ON CONFLICT(ssid) DO UPDATE SET
                        requests = MAX(rf_probes.requests, excluded.requests),
                        last_seen = excluded.last_seen
                    """,
                    (ssid, reqs, now),
                )

            for d in ble or []:
                mac = normalize_mac(str(d.get("mac", "")))
                if not mac:
                    continue
                exists = self.conn.execute("SELECT 1 FROM rf_ble WHERE mac = ?", (mac,)).fetchone()
                if not exists:
                    counts["ble_new"] += 1
                name = str(d.get("name", ""))
                dtype = str(d.get("type", "BLE"))
                rssi = d.get("rssi")
                vendor = lookup_oui(mac)
                self.conn.execute(
                    """
                    INSERT INTO rf_ble (mac, name, device_type, vendor, best_rssi, seen_count, last_seen)
                    VALUES (?, ?, ?, ?, ?, 1, ?)
                    ON CONFLICT(mac) DO UPDATE SET
                        name = CASE WHEN excluded.name != '' THEN excluded.name ELSE rf_ble.name END,
                        device_type = CASE WHEN excluded.device_type != '' THEN excluded.device_type ELSE rf_ble.device_type END,
                        best_rssi = CASE WHEN excluded.best_rssi IS NOT NULL AND (rf_ble.best_rssi IS NULL OR excluded.best_rssi > rf_ble.best_rssi)
                                         THEN excluded.best_rssi ELSE rf_ble.best_rssi END,
                        seen_count = rf_ble.seen_count + 1,
                        last_seen = excluded.last_seen
                    """,
                    (mac, name, dtype, vendor, rssi, now),
                )
                if dtype in ("AirTag", "Flipper", "Flock", "Skimmer"):
                    dup = self.conn.execute(
                        "SELECT 1 FROM rf_alerts WHERE kind = ? AND detail = ? AND seen_at >= ?",
                        (dtype.upper(), f"{mac} {name}".strip(), now - 120),
                    ).fetchone()
                    if not dup:
                        self.conn.execute(
                            "INSERT INTO rf_alerts (kind, detail, rssi, channel, seen_at) VALUES (?, ?, ?, 0, ?)",
                            (dtype.upper(), f"{mac} {name}".strip(), rssi, now),
                        )
                        counts["alerts_new"] += 1

            self.conn.commit()
        return counts

    def record_alert(self, kind: str, detail: str, rssi: int | None = None, channel: int = 0) -> None:
        now = int(time.time())
        with self._lock:
            self.conn.execute(
                "INSERT INTO rf_alerts (kind, detail, rssi, channel, seen_at) VALUES (?, ?, ?, ?, ?)",
                (kind.upper(), detail, rssi, channel, now),
            )
            self.conn.commit()

    def correlate(self) -> list[dict[str, Any]]:
        now = int(time.time())
        found: list[tuple[str, str, str, str, str]] = []
        with self._lock:
            lan_rows = list(self.conn.execute("SELECT mac, ip, hostname, vendor, ports FROM lan_hosts"))
            ap_rows = list(self.conn.execute("SELECT bssid, ssid, vendor, channel FROM rf_aps"))
            ble_rows = list(self.conn.execute("SELECT mac, name, device_type, vendor FROM rf_ble"))

            rf_mac_map: dict[str, str] = {}
            for r in ap_rows:
                rf_mac_map[normalize_mac(r["bssid"])] = f"AP '{r['ssid'] or r['bssid']}' CH{r['channel']}"
            for r in ble_rows:
                rf_mac_map[normalize_mac(r["mac"])] = f"BLE '{r['name'] or r['device_type']}'"

            # 1) Exact MAC overlap between Bjorn LAN and Cardputer RF
            for lh in lan_rows:
                lmac = normalize_mac(lh["mac"] or "")
                if lmac and lmac in rf_mac_map:
                    label = lh["hostname"] or lh["ip"]
                    summary = f"LAN {label} ({lh['ip']}) matches {rf_mac_map[lmac]}"
                    found.append(("MAC_MATCH", summary, "high", lmac, lh["vendor"] or "Unknown"))

            # 2) Shared vendor clusters across LAN & RF
            ignore = {"Unknown", "Randomized (LAA)", ""}
            lan_vendors = {r["vendor"] for r in lan_rows if r["vendor"] not in ignore}
            rf_vendors = {r["vendor"] for r in ap_rows if r["vendor"] not in ignore} | {
                r["vendor"] for r in ble_rows if r["vendor"] not in ignore
            }
            for v in sorted(lan_vendors & rf_vendors):
                summary = f"Vendor '{v}' active on both Bjorn LAN and Cardputer RF"
                found.append(("VENDOR_OVERLAP", summary, "medium", "", v))

            # 3) High-priority RF tracker / security alerts
            for r in self.conn.execute("SELECT kind, detail FROM rf_alerts ORDER BY id DESC LIMIT 10"):
                summary = f"{r['kind']}: {r['detail']}"
                found.append(("RF_ALERT", summary, "high", "", ""))

            self.conn.execute("DELETE FROM correlations")
            for kind, summary, sev, mac, vendor in found:
                self.conn.execute(
                    """
                    INSERT OR REPLACE INTO correlations (kind, summary, severity, mac, vendor, updated_at)
                    VALUES (?, ?, ?, ?, ?, ?)
                    """,
                    (kind, summary, sev, mac, vendor, now),
                )
            self.conn.commit()
            return [
                dict(row)
                for row in self.conn.execute("SELECT kind, summary, severity, mac, vendor, updated_at FROM correlations ORDER BY CASE severity WHEN 'high' THEN 0 ELSE 1 END, id DESC LIMIT 30")
            ]

    def record_epoch(self, mode: str, reward: float, xp: int, aps: int, probes: int, ble: int) -> None:
        with self._lock:
            self.conn.execute(
                "INSERT INTO brain_epochs (mode, reward, xp_gained, aps_seen, probes_seen, ble_seen, ts) VALUES (?, ?, ?, ?, ?, ?, ?)",
                (mode, reward, xp, aps, probes, ble, int(time.time())),
            )
            self.conn.commit()

    def get_totals(self) -> dict[str, Any]:
        with self._lock:
            xp = self.conn.execute("SELECT COALESCE(SUM(xp_gained), 0) FROM brain_epochs").fetchone()[0]
            epochs = self.conn.execute("SELECT COUNT(*) FROM brain_epochs").fetchone()[0]
            return {
                "aps": self.conn.execute("SELECT COUNT(*) FROM rf_aps").fetchone()[0],
                "probes": self.conn.execute("SELECT COUNT(*) FROM rf_probes").fetchone()[0],
                "ble": self.conn.execute("SELECT COUNT(*) FROM rf_ble").fetchone()[0],
                "lan_hosts": self.conn.execute("SELECT COUNT(*) FROM lan_hosts").fetchone()[0],
                "alerts": self.conn.execute("SELECT COUNT(*) FROM rf_alerts").fetchone()[0],
                "correlations": self.conn.execute("SELECT COUNT(*) FROM correlations").fetchone()[0],
                "xp": int(xp),
                "epochs": int(epochs),
            }

    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            totals = self.get_totals()
            return {
                "counts": totals,
                "correlations": [dict(r) for r in self.conn.execute("SELECT * FROM correlations ORDER BY CASE severity WHEN 'high' THEN 0 ELSE 1 END, id DESC LIMIT 20")],
                "alerts": [dict(r) for r in self.conn.execute("SELECT * FROM rf_alerts ORDER BY id DESC LIMIT 15")],
                "aps": [dict(r) for r in self.conn.execute("SELECT * FROM rf_aps ORDER BY COALESCE(best_rssi, -127) DESC LIMIT 40")],
                "probes": [dict(r) for r in self.conn.execute("SELECT * FROM rf_probes ORDER BY last_seen DESC LIMIT 25")],
                "ble": [dict(r) for r in self.conn.execute("SELECT * FROM rf_ble ORDER BY seen_count DESC, COALESCE(best_rssi, -127) DESC LIMIT 40")],
                "lan_hosts": [dict(r) for r in self.conn.execute("SELECT * FROM lan_hosts ORDER BY alive DESC, ip ASC LIMIT 50")],
                "recent_epochs": [dict(r) for r in self.conn.execute("SELECT * FROM brain_epochs ORDER BY id DESC LIMIT 10")],
            }

    def close(self) -> None:
        with self._lock:
            self.conn.close()


class SynthesisBrain:
    """Autonomous UCB1 RF brain on Bjorn driving NEURAL MARAUDER."""

    MODES = ("probe", "ble", "watchdog")

    def __init__(
        self,
        link: CardputerLink,
        store: SynthesisStore,
        bjorn_data_dir: Path,
        rf_status_path: Path,
        dwell_s: float = 12.0,
        rest_s: float = 20.0,
    ) -> None:
        self.link = link
        self.store = store
        self.bjorn_data_dir = bjorn_data_dir
        self.rf_status_path = rf_status_path
        self.dwell_s = dwell_s
        self.rest_s = rest_s

        self.stop_event = threading.Event()
        self.wake_event = threading.Event()
        self.paused = False
        self.state_lock = threading.RLock()
        self.last_status: dict[str, Any] = {}
        self.last_livestatus: dict[str, Any] = {}
        self.last_mode = "idle"
        self.last_error = ""
        self.last_cycle_ts = 0
        self._arm_pulls = {m: 0 for m in self.MODES}
        self._arm_rewards = {m: 0.0 for m in self.MODES}
        self._last_hud_push_ts = 0.0
        self._thread: threading.Thread | None = None

    def push_bjorn_hud(self) -> bool:
        """Push live Bjorn LAN/Brain synthesis telemetry to the Cardputer Bjorn HUD."""
        if not self.link.connected:
            return False
        totals = self.store.get_totals()
        alive = int(self.last_livestatus.get("alive_hosts", 0) or 0)
        ports = int(self.last_livestatus.get("total_open_ports", 0) or 0)
        alerts = int(totals.get("alerts", 0) or 0)
        note = "SYNTHESIS ACTIVE"
        try:
            corrs = self.store.snapshot().get("correlations", [])
            high = [c["summary"] for c in corrs if c.get("severity") == "high"]
            if high:
                note = high[0]
        except Exception:
            pass
        safe_note = re.sub(r"[^A-Za-z0-9:._/() -]", "", str(note)).strip()
        if not safe_note:
            safe_note = "SYNTHESIS ACTIVE"
        safe_note = safe_note[:32]
        safe_mode = re.sub(r"[^A-Za-z0-9_-]", "", str(self.last_mode or "idle"))[:12] or "idle"
        cmd = (
            f"bjorn sync {totals['lan_hosts']} {alive} {ports} {alerts} "
            f"{totals['xp']} {totals['epochs']} {safe_mode} {safe_note}"
        )
        try:
            self.link.run_json_cmd(cmd, expected_command="bjorn", timeout=4.0)
            self._last_hud_push_ts = time.time()
            return True
        except Exception:
            return False

    def on_device_event(self, frame: dict[str, Any]) -> None:
        kind = str(frame.get("event", ""))
        if kind == "alert":
            self.store.record_alert(
                str(frame.get("kind", "ALERT")),
                str(frame.get("detail", "")),
                frame.get("rssi"),
                int(frame.get("ch", 0) or 0),
            )
            self._write_rf_status(alert_override=f"ALERT {frame.get('kind')}: {frame.get('detail')}")

    def _choose_mode(self) -> str:
        total = sum(self._arm_pulls.values())
        for m in self.MODES:
            if self._arm_pulls[m] == 0:
                return m
        best_mode = "probe"
        best_score = -1e9
        for m in self.MODES:
            avg = self._arm_rewards[m] / self._arm_pulls[m]
            bonus = math.sqrt(2.0 * math.log(total + 1) / self._arm_pulls[m])
            # Slight watchdog dampening so probe/ble capture the lion's share
            bias = -0.35 if m == "watchdog" else 0.0
            score = avg + bonus + bias
            if score > best_score:
                best_score = score
                best_mode = m
        return best_mode

    def _write_rf_status(self, alert_override: str = "") -> None:
        lan = read_bjorn_lan(self.bjorn_data_dir)
        self.last_livestatus = lan["livestatus"]
        self.store.ingest_lan(lan["hosts"])
        corrs = self.store.correlate()
        totals = self.store.get_totals()

        alert_line = alert_override
        if not alert_line:
            high_alerts = [c["summary"] for c in corrs if c.get("severity") == "high"]
            if high_alerts:
                alert_line = high_alerts[0][:64]

        eink_line = (
            f"RF:{totals['aps']}AP {totals['ble']}BLE {totals['probes']}PRB "
            f"| LAN:{totals['lan_hosts']} XP:{totals['xp']}"
        )[:64]

        payload = {
            "ts": int(time.time()),
            "connected": self.link.connected,
            "transport": self.link.transport,
            "mode": self.last_mode,
            "paused": self.paused,
            "battery_pct": self.last_status.get("battery_pct", -1),
            "counts": {
                **totals,
                "open_ports": self.last_livestatus.get("total_open_ports", 0),
                "alive_hosts": self.last_livestatus.get("alive_hosts", 0),
            },
            "xp": totals["xp"],
            "epoch": totals["epochs"],
            "eink_line": eink_line,
            "alert_line": alert_line,
            "last_error": self.last_error,
        }

        self.rf_status_path.parent.mkdir(parents=True, exist_ok=True)
        tmp = self.rf_status_path.with_suffix(".json.tmp")
        tmp.write_text(json.dumps(payload, indent=2), encoding="utf-8")
        os.replace(tmp, self.rf_status_path)

    def run_cycle(self, forced_mode: str | None = None) -> dict[str, Any]:
        mode = forced_mode or self._choose_mode()
        with self.state_lock:
            self.last_mode = mode
        try:
            self.last_status = self.link.status()
            self.link.run_json_cmd(f"profile run {mode}", expected_command="profile", timeout=PROFILE_TIMEOUT_S)

            # Interruptible capture dwell
            self.wake_event.clear()
            if self.wake_event.wait(timeout=self.dwell_s):
                # Manual action interrupted dwell
                pass

            try:
                self.link.command("stopscan", wait=1.5)
            except Exception:
                pass

            self.last_status = self.link.status()
            aps_res = self.link.list_json("ap")
            prb_res = self.link.list_json("probe")
            ble_res = self.link.list_json("ble")

            aps = aps_res.get("items", []) if isinstance(aps_res, dict) else []
            probes = prb_res.get("items", []) if isinstance(prb_res, dict) else []
            ble = ble_res.get("items", []) if isinstance(ble_res, dict) else []

            delta = self.store.ingest_rf(aps=aps, probes=probes, ble=ble)
            reward = (
                delta["aps_new"] * 1.0
                + delta["probes_new"] * 1.5
                + delta["ble_new"] * 0.8
                + delta["alerts_new"] * 3.0
                + (0.1 if (aps or ble) else 0.0)
            )
            xp = max(1, int(round(reward * 10))) if (aps or probes or ble or delta["alerts_new"]) else 0

            self._arm_pulls[mode] = self._arm_pulls.get(mode, 0) + 1
            self._arm_rewards[mode] = self._arm_rewards.get(mode, 0.0) + reward
            self.store.record_epoch(mode, round(reward, 2), xp, len(aps), len(probes), len(ble))
            self.last_error = ""
            self.last_cycle_ts = int(time.time())
            self._write_rf_status()
            self.push_bjorn_hud()
            return {"ok": True, "mode": mode, "delta": delta, "reward": reward, "xp": xp}
        except Exception as exc:
            self.last_error = str(exc)
            # Count the failed attempt so one broken mode can't starve the others.
            self._arm_pulls[mode] = self._arm_pulls.get(mode, 0) + 1
            self.link.close()
            self._write_rf_status()
            return {"ok": False, "mode": mode, "error": str(exc)}

    def handle_command(self, action: str, value: str = "") -> dict[str, Any]:
        act = (action or "").strip().lower()
        if act == "brain_pause":
            self.paused = True
            self.wake_event.set()
            self._write_rf_status()
            return {"ok": True, "paused": True}
        if act == "brain_resume":
            self.paused = False
            self.wake_event.set()
            self._write_rf_status()
            return {"ok": True, "paused": False}
        if act == "cycle_now":
            self.wake_event.set()
            return self.run_cycle(value or None)
        if act == "profile":
            self.wake_event.set()
            mode = value.strip().lower()
            if mode not in ("probe", "ble", "watchdog", "wardrive", "stealth"):
                return {"ok": False, "error": f"Unknown profile: {mode}"}
            res = self.link.run_json_cmd(f"profile run {mode}", expected_command="profile", timeout=PROFILE_TIMEOUT_S)
            self.last_mode = mode
            self.last_status = self.link.status()
            self._write_rf_status()
            return {"ok": True, "result": res}
        if act == "stop":
            self.wake_event.set()
            out = self.link.command("stopscan", wait=1.5)
            self.last_mode = "idle"
            try:
                self.last_status = self.link.status()
            except Exception:
                pass
            self._write_rf_status()
            return {"ok": True, "output": out}
        if act == "audio":
            res = self.link.run_json_cmd(f"audio {value or 'beep'}", expected_command="audio", timeout=4.0)
            return {"ok": True, "result": res}
        if act == "eink_refresh":
            flag_path = self.bjorn_data_dir / "eink_refresh.flag"
            flag_path.parent.mkdir(parents=True, exist_ok=True)
            flag_path.write_text(str(int(time.time())), encoding="utf-8")
            return {"ok": True, "queued": "eink_refresh"}
        if act == "raw":
            out = self.link.command(value, wait=2.0)
            return {"ok": True, "output": out}
        return {"ok": False, "error": f"Unknown action: {act}"}

    def full_synthesis(self) -> dict[str, Any]:
        snap = self.store.snapshot()
        return {
            "ts": int(time.time()),
            "connected": self.link.connected,
            "transport": self.link.transport,
            "paused": self.paused,
            "mode": self.last_mode,
            "last_cycle_ts": self.last_cycle_ts,
            "last_error": self.last_error,
            "device": self.last_status,
            "livestatus": self.last_livestatus,
            **snap,
        }

    def start(self) -> None:
        # Initial LAN load + rf_status write immediately even before first RF cycle
        self._write_rf_status()
        self._thread = threading.Thread(target=self._loop, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self.stop_event.set()
        self.wake_event.set()
        if self._thread:
            self._thread.join(timeout=3.0)

    def _loop(self) -> None:
        while not self.stop_event.is_set():
            if not self.link.connected:
                if not self.link.connect():
                    self.last_error = "Waiting for Cardputer link..."
                    self._write_rf_status()
                    self.wake_event.wait(timeout=5.0)
                    self.wake_event.clear()
                    continue
                try:
                    self.link.ping()
                    self.last_status = self.link.status()
                    self.last_error = ""
                    self._write_rf_status()
                    self.push_bjorn_hud()
                except Exception as exc:
                    self.last_error = str(exc)
                    self.link.close()
                    self.wake_event.wait(timeout=5.0)
                    self.wake_event.clear()
                    continue

            if self.paused:
                if time.time() - self._last_hud_push_ts >= 25.0:
                    self.push_bjorn_hud()
                self.wake_event.wait(timeout=3.0)
                self.wake_event.clear()
                continue

            self.run_cycle()
            self.wake_event.wait(timeout=self.rest_s)
            if time.time() - self._last_hud_push_ts >= 25.0:
                self.push_bjorn_hud()
            self.wake_event.clear()


DASHBOARD_HTML = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>BJORN x NEURAL MARAUDER</title>
<style>
  :root { --bg:#0a0906; --panel:#14110b; --border:#4a320d; --amber:#ffa500; --gold:#ffd400; --dim:#9a7432; --red:#ff4444; --green:#2ecc71; }
  * { box-sizing:border-box; }
  body { margin:0; font-family:ui-monospace,Consolas,monospace; background:var(--bg); color:var(--amber); padding:16px; }
  header { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:center; border-bottom:1px solid var(--border); padding-bottom:10px; margin-bottom:14px; gap:8px; }
  h1 { margin:0; font-size:18px; color:var(--gold); letter-spacing:1px; }
  .pill { padding:4px 10px; border:1px solid var(--border); border-radius:4px; font-size:12px; background:var(--panel); }
  .ok { color:var(--green); border-color:#1f6f43; }
  .err { color:var(--red); border-color:#7a1f1f; }
  .kpis { display:grid; grid-template-columns:repeat(auto-fit,minmax(130px,1fr)); gap:10px; margin-bottom:14px; }
  .kpi { background:var(--panel); border:1px solid var(--border); padding:10px; border-radius:6px; }
  .kpi .lbl { color:var(--dim); font-size:11px; text-transform:uppercase; }
  .kpi .val { font-size:22px; color:var(--gold); margin-top:4px; }
  .controls { display:flex; flex-wrap:wrap; gap:8px; margin-bottom:14px; }
  button { background:#1d1508; color:var(--gold); border:1px solid var(--amber); padding:7px 12px; border-radius:4px; font-family:inherit; cursor:pointer; font-size:12px; }
  button:hover { background:#332309; }
  button.stop { border-color:var(--red); color:#ff8080; }
  .grid { display:grid; grid-template-columns:repeat(auto-fit,minmax(360px,1fr)); gap:12px; }
  .card { background:var(--panel); border:1px solid var(--border); border-radius:6px; padding:10px; overflow-x:auto; }
  .card h2 { margin:0 0 8px 0; font-size:13px; color:var(--gold); border-bottom:1px solid #2c1e08; padding-bottom:4px; }
  table { width:100%; border-collapse:collapse; font-size:12px; }
  th, td { text-align:left; padding:4px 6px; border-bottom:1px solid #241908; white-space:nowrap; }
  th { color:var(--dim); }
  .sev-high { color:#ff6b6b; font-weight:bold; }
  .muted { color:var(--dim); }
  #msg { font-size:12px; color:var(--dim); margin-left:8px; }
</style>
</head>
<body>
<header>
  <h1>BJORN x NEURAL MARAUDER // SYNTHESIS</h1>
  <div>
    <span id="linkPill" class="pill">LINK: ...</span>
    <span id="batPill" class="pill">BAT: --</span>
    <span id="brainPill" class="pill">BRAIN: --</span>
  </div>
</header>
<div class="kpis">
  <div class="kpi"><div class="lbl">Wi-Fi APs</div><div class="val" id="kAp">0</div></div>
  <div class="kpi"><div class="lbl">Probes</div><div class="val" id="kPrb">0</div></div>
  <div class="kpi"><div class="lbl">BLE Devices</div><div class="val" id="kBle">0</div></div>
  <div class="kpi"><div class="lbl">Bjorn LAN</div><div class="val" id="kLan">0</div></div>
  <div class="kpi"><div class="lbl">Open Ports</div><div class="val" id="kPorts">0</div></div>
  <div class="kpi"><div class="lbl">Alerts / Corr</div><div class="val" id="kCorr">0</div></div>
  <div class="kpi"><div class="lbl">Brain XP</div><div class="val" id="kXp">0</div></div>
</div>
<div class="controls">
  <button onclick="send('profile','probe')">Probe Sweep</button>
  <button onclick="send('profile','ble')">BLE Watch</button>
  <button onclick="send('profile','watchdog')">Deauth Watchdog</button>
  <button class="stop" onclick="send('stop','')">Stop Scan</button>
  <button onclick="send('audio','beep')">Cardputer Beep</button>
  <button onclick="send('eink_refresh','')">Clean E-Ink</button>
  <button onclick="send('brain_pause','')">Pause Brain</button>
  <button onclick="send('brain_resume','')">Resume Brain</button>
  <span id="msg"></span>
</div>
<div class="grid">
  <div class="card"><h2>CORRELATIONS & ALERTS</h2><table id="tCorr"></table></div>
  <div class="card"><h2>WI-FI ACCESS POINTS</h2><table id="tAp"></table></div>
  <div class="card"><h2>BLE DEVICES</h2><table id="tBle"></table></div>
  <div class="card"><h2>BJORN LAN HOSTS (netkb.csv)</h2><table id="tLan"></table></div>
</div>
<script>
const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
async function send(action, value) {
  document.getElementById('msg').textContent = 'Sending ' + action + '...';
  try {
    const r = await fetch('/api/command', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({action, value})});
    const j = await r.json();
    document.getElementById('msg').textContent = j.ok ? ('OK: ' + action) : ('ERR: ' + (j.error || 'failed'));
    refresh();
  } catch (e) { document.getElementById('msg').textContent = 'ERR: ' + e; }
}
function fillTable(id, headers, rows) {
  const el = document.getElementById(id);
  let h = '<tr>' + headers.map(x => '<th>' + esc(x) + '</th>').join('') + '</tr>';
  if (!rows.length) { el.innerHTML = h + '<tr><td colspan="'+headers.length+'" class="muted">No data yet</td></tr>'; return; }
  el.innerHTML = h + rows.map(r => '<tr>' + r.map(c => '<td>' + c + '</td>').join('') + '</tr>').join('');
}
async function refresh() {
  try {
    const d = await (await fetch('/api/synthesis')).json();
    const lp = document.getElementById('linkPill');
    lp.textContent = d.connected ? ('LINK: ' + d.transport) : ('LINK: OFFLINE');
    lp.className = 'pill ' + (d.connected ? 'ok' : 'err');
    const bat = d.device && d.device.battery_pct >= 0 ? d.device.battery_pct + '%' : '--';
    document.getElementById('batPill').textContent = 'BAT: ' + bat;
    document.getElementById('brainPill').textContent = 'BRAIN: ' + (d.paused ? 'PAUSED' : d.mode.toUpperCase());
    document.getElementById('kAp').textContent = d.counts.aps;
    document.getElementById('kPrb').textContent = d.counts.probes;
    document.getElementById('kBle').textContent = d.counts.ble;
    document.getElementById('kLan').textContent = d.counts.lan_hosts;
    document.getElementById('kPorts').textContent = (d.livestatus && d.livestatus.total_open_ports) || 0;
    document.getElementById('kCorr').textContent = d.counts.alerts + ' / ' + d.counts.correlations;
    document.getElementById('kXp').textContent = d.counts.xp + ' (E' + d.counts.epochs + ')';
    fillTable('tCorr', ['Type','Summary'], (d.correlations||[]).map(c => [
      '<span class="' + (c.severity==='high'?'sev-high':'muted') + '">' + esc(c.kind) + '</span>', esc(c.summary)
    ]));
    fillTable('tAp', ['SSID','BSSID','CH','RSSI','Vendor'], (d.aps||[]).slice(0,20).map(a => [
      esc(a.ssid || '<hidden>'), esc(a.bssid), esc(a.channel), esc(a.best_rssi), esc(a.vendor)
    ]));
    fillTable('tBle', ['Name','MAC','Type','RSSI','Seen'], (d.ble||[]).slice(0,20).map(b => [
      esc(b.name || '-'), esc(b.mac), esc(b.device_type), esc(b.best_rssi), esc(b.seen_count)
    ]));
    fillTable('tLan', ['IP','Host','Alive','Ports','Vendor'], (d.lan_hosts||[]).slice(0,20).map(h => [
      esc(h.ip), esc(h.hostname || '-'), h.alive ? '<span style="color:#2ecc71">UP</span>' : 'down', esc(h.ports), esc(h.vendor)
    ]));
  } catch (e) {}
}
refresh();
setInterval(refresh, 4000);
</script>
</body>
</html>
"""


def make_handler(brain: SynthesisBrain):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, _fmt: str, *_args: Any) -> None:
            return

        def _send_json(self, obj: Any, status: int = 200) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:
            if self.path == "/" or self.path.startswith("/index"):
                raw = DASHBOARD_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
                return
            if self.path == "/api/synthesis":
                self._send_json(brain.full_synthesis())
                return
            self._send_json({"error": "not found"}, status=404)

        def do_POST(self) -> None:
            if self.path != "/api/command":
                self._send_json({"error": "not found"}, status=404)
                return
            length = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(length) if length > 0 else b"{}"
            try:
                req = json.loads(body.decode("utf-8", "replace"))
            except json.JSONDecodeError:
                self._send_json({"ok": False, "error": "invalid json"}, status=400)
                return
            try:
                res = brain.handle_command(str(req.get("action", "")), str(req.get("value", "")))
            except (ConnectionError, TimeoutError) as exc:
                self._send_json({"ok": False, "error": str(exc)}, status=503)
                return
            self._send_json(res, status=200 if res.get("ok") else 400)

    return Handler


def main() -> None:
    ap = argparse.ArgumentParser(prog="bjorn_neural_bridge", description=__doc__.splitlines()[0])
    ap.add_argument("--device", default=os.environ.get("NEURAL_DEVICE", "auto"))
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--bjorn-data", default="/home/bjorn/Bjorn/data")
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=8001)
    ap.add_argument("--dwell", type=float, default=12.0)
    ap.add_argument("--rest", type=float, default=20.0)
    args = ap.parse_args()

    data_dir = Path(args.bjorn_data)
    store = SynthesisStore(data_dir / "neural_synthesis.db")
    link = CardputerLink(device=args.device, baud=args.baud)
    brain = SynthesisBrain(
        link=link,
        store=store,
        bjorn_data_dir=data_dir,
        rf_status_path=data_dir / "rf_status.json",
        dwell_s=args.dwell,
        rest_s=args.rest,
    )
    link.on_event = brain.on_device_event

    server = ThreadingHTTPServer((args.host, args.port), make_handler(brain))

    def _shutdown(_sig, _frame):
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGINT, _shutdown)
    signal.signal(signal.SIGTERM, _shutdown)

    print(f"[neural-bridge] starting on http://{args.host}:{args.port} (data={data_dir}, device={args.device})", flush=True)
    brain.start()
    try:
        server.serve_forever()
    finally:
        brain.stop()
        link.close()
        store.close()
        print("[neural-bridge] stopped", flush=True)


if __name__ == "__main__":
    main()
