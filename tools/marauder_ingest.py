#!/usr/bin/env python3
"""marauder_ingest - SQLite capture & OSINT enrichment pipeline for NEURAL MARAUDER.

Ingests:
  - .pcap captures (LINKTYPE_IEEE802_11=105 & LINKTYPE_IEEE802_11_RADIOTAP=127)
  - BLE inventory JSONL logs (/ble/ble_*.jsonl)
  - Recon mission directories (RCN1 / PRB1 / REL1 binary logs)

Pure Python stdlib (sqlite3, struct, json, hashlib).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sqlite3
import struct
import time
from datetime import datetime
from pathlib import Path
from typing import Any

# Compact OUI vendor prefix table (uppercase colon-separated 3-byte prefixes)
BUILTIN_OUIS: dict[str, str] = {
    "00:03:93": "Apple", "00:0A:95": "Apple", "00:17:F2": "Apple",
    "00:1E:C2": "Apple", "00:25:00": "Apple", "04:0C:CE": "Apple",
    "14:7D:DA": "Apple", "28:CF:E9": "Apple", "3C:15:C2": "Apple",
    "54:26:96": "Apple", "60:03:08": "Apple", "70:56:81": "Apple",
    "88:66:5A": "Apple", "A4:83:E7": "Apple", "AC:BC:32": "Apple",
    "BC:52:B7": "Apple", "D0:E1:40": "Apple", "F0:18:98": "Apple",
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
    "00:1B:63": "Apple", "00:1E:64": "Intel", "00:1F:3B": "Intel",
    "3C:A9:F4": "Intel", "68:05:CA": "Intel", "80:86:F2": "Intel",
    "A4:4C:C8": "Intel", "DC:53:60": "Intel",
    "00:FC:8B": "Amazon", "44:65:0D": "Amazon", "68:37:E9": "Amazon",
    "74:C2:46": "Amazon", "84:D6:D0": "Amazon", "F0:27:2D": "Amazon",
    "00:15:6D": "Ubiquiti", "04:18:D6": "Ubiquiti", "18:E8:29": "Ubiquiti",
    "24:5A:4C": "Ubiquiti", "44:D9:E7": "Ubiquiti", "74:83:C2": "Ubiquiti",
    "80:2A:A8": "Ubiquiti", "F0:9F:C2": "Ubiquiti",
    "00:00:0C": "Cisco", "00:1B:D5": "Cisco", "00:26:CB": "Cisco",
    "58:AC:78": "Cisco", "F4:CF:E2": "Cisco",
    "14:CC:20": "TP-Link", "50:C7:BF": "TP-Link", "98:DA:C4": "TP-Link",
    "B0:4E:26": "TP-Link", "C0:25:E9": "TP-Link", "E8:DE:27": "TP-Link",
    "00:14:6C": "Netgear", "20:4E:7F": "Netgear", "A0:40:A0": "Netgear",
    "C4:04:15": "Netgear",
    "B8:27:EB": "Raspberry Pi", "DC:A6:32": "Raspberry Pi", "E4:5F:01": "Raspberry Pi",
    "2C:CF:67": "Raspberry Pi",
    "80:E1:26": "Flipper Devices",
    "58:8E:81": "Flock Safety", "70:C9:4E": "Flock Safety", "EC:1B:BD": "Flock Safety",
    "00:50:F2": "Microsoft", "28:18:78": "Microsoft", "7C:1E:52": "Microsoft",
    "4C:FC:AA": "Tesla", "98:ED:5C": "Tesla",
    "00:04:1F": "Sony", "00:1D:0D": "Sony", "F8:46:1C": "Sony",
    "00:09:BF": "Nintendo", "34:AF:2C": "Nintendo", "98:B6:E9": "Nintendo",
}

# Bluetooth SIG company identifiers. Phones and trackers randomize their address,
# so this is often the only sign of who made them.
BLE_COMPANIES: dict[str, str] = {
    "0x0006": "Microsoft", "0x004c": "Apple", "0x0075": "Samsung",
    "0x0087": "Garmin", "0x00e0": "Google", "0x02e5": "Espressif",
    "0x0fba": "Flipper Devices",
}
UNKNOWN_VENDORS = ("", "Unknown", "Randomized (LAA)")
MAX_ROWS = 50  # Per list in search and recent results

RCN_MAGIC = b"RCN1"
RCN_RECORD = struct.Struct("<Iii6sbBc")
PRB_MAGIC = b"PRB1"
PRB_RECORD = struct.Struct("<Iii6sbBB24s")
REL_MAGIC = b"REL1"
REL_RECORD = struct.Struct("<6s6s")


def lookup_oui(mac: str, extra_ouis: dict[str, str] | None = None) -> str:
    norm = mac.strip().upper().replace("-", ":")
    prefix = norm[:8]
    if extra_ouis and prefix in extra_ouis:
        return extra_ouis[prefix]
    if prefix in BUILTIN_OUIS:
        return BUILTIN_OUIS[prefix]
    # Check locally administered bit (bit 1 of first octet)
    try:
        first_byte = int(norm[:2], 16)
        if first_byte & 0x02:
            return "Randomized (LAA)"
    except ValueError:
        pass
    return "Unknown"


def wall_time(ts: Any) -> int | None:
    """A Unix time, or None for time-since-boot values logged before the clock was set."""
    try:
        value = int(ts)
    except (TypeError, ValueError):
        return None
    return value if value >= 1_700_000_000 else None


def source_name(path: Path) -> str:
    """Every recon session holds an obs.rlog, so keep the folder to tell them apart."""
    return f"{path.parent.name}/{path.name}"


def readable(row: sqlite3.Row) -> dict[str, Any]:
    """Row as a dict with times as ISO 8601 text; unknown times become None."""
    out = dict(row)
    if out.get("vendor") in UNKNOWN_VENDORS:
        out["vendor"] = BLE_COMPANIES.get(str(out.get("mfg_id") or "").lower(), out["vendor"])
    for key in ("first_seen", "last_seen", "seen_at"):
        if key in out:
            ts = wall_time(out[key])
            out[key] = datetime.fromtimestamp(ts).astimezone().isoformat() if ts else None
    return out


def flip_mac(mac: str) -> str:
    """Undo the byte-reversed BLE addresses written by firmware that had no clock."""
    return ":".join(reversed(mac.split(":")))


def fmt_mac(raw: bytes) -> str:
    return ":".join(f"{b:02X}" for b in raw)


def freq_to_channel(freq_mhz: int) -> int:
    if freq_mhz == 2484:
        return 14
    if 2412 <= freq_mhz <= 2472:
        return (freq_mhz - 2407) // 5
    if 5180 <= freq_mhz <= 5885:
        return (freq_mhz - 5000) // 5
    return 0


def init_db(conn: sqlite3.Connection) -> None:
    conn.executescript(
        """
        PRAGMA journal_mode=WAL;
        CREATE TABLE IF NOT EXISTS files (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            path TEXT NOT NULL,
            sha256 TEXT NOT NULL UNIQUE,
            kind TEXT NOT NULL,
            size_bytes INTEGER NOT NULL,
            ingested_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS wifi_aps (
            bssid TEXT PRIMARY KEY,
            ssid TEXT,
            vendor TEXT,
            channel INTEGER,
            best_rssi INTEGER,
            beacons INTEGER DEFAULT 0,
            last_seen INTEGER
        );
        CREATE TABLE IF NOT EXISTS wifi_probes (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            client_mac TEXT NOT NULL,
            vendor TEXT,
            ssid TEXT NOT NULL,
            channel INTEGER,
            rssi INTEGER,
            source_file TEXT,
            seen_at INTEGER,
            UNIQUE(client_mac, ssid, source_file)
        );
        CREATE TABLE IF NOT EXISTS wifi_deauths (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            src_mac TEXT NOT NULL,
            dst_mac TEXT NOT NULL,
            bssid TEXT,
            reason INTEGER,
            channel INTEGER,
            rssi INTEGER,
            count INTEGER DEFAULT 1,
            source_file TEXT,
            UNIQUE(src_mac, dst_mac, bssid, reason, source_file)
        );
        CREATE TABLE IF NOT EXISTS wifi_links (
            station_mac TEXT NOT NULL,
            bssid TEXT NOT NULL,
            station_vendor TEXT,
            source_file TEXT,
            PRIMARY KEY (station_mac, bssid)
        );
        CREATE TABLE IF NOT EXISTS ble_devices (
            mac TEXT PRIMARY KEY,
            name TEXT,
            device_type TEXT,
            vendor TEXT,
            mfg_id TEXT,
            service_uuid TEXT,
            best_rssi INTEGER,
            seen_count INTEGER DEFAULT 1,
            first_seen INTEGER,
            last_seen INTEGER
        );
        CREATE TABLE IF NOT EXISTS alerts (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            kind TEXT NOT NULL,
            detail TEXT,
            rssi INTEGER,
            channel INTEGER,
            source_file TEXT,
            seen_at INTEGER
        );
        """
    )
    conn.commit()


def _parse_radiotap(pkt: bytes) -> tuple[int, int, int | None]:
    """Return (dot11_offset, channel, rssi)."""
    if len(pkt) < 8:
        return len(pkt), 0, None
    _ver, _pad, it_len, it_present = struct.unpack_from("<BBHI", pkt, 0)
    if it_len > len(pkt) or it_len < 8:
        return len(pkt), 0, None

    # Walk extended present bitmasks if bit 31 is set
    pos = 8
    presents = [it_present]
    cur = it_present
    while cur & 0x80000000 and pos + 4 <= it_len:
        (cur,) = struct.unpack_from("<I", pkt, pos)
        presents.append(cur)
        pos += 4

    p0 = presents[0]
    channel = 0
    rssi = None

    def align(offset: int, a: int) -> int:
        return (offset + a - 1) & ~(a - 1)

    if p0 & (1 << 0):  # TSFT
        pos = align(pos, 8) + 8
    if p0 & (1 << 1):  # Flags
        pos += 1
    if p0 & (1 << 2):  # Rate
        pos += 1
    if p0 & (1 << 3):  # Channel
        pos = align(pos, 2)
        if pos + 4 <= it_len:
            freq, _cflags = struct.unpack_from("<HH", pkt, pos)
            channel = freq_to_channel(freq)
        pos += 4
    if p0 & (1 << 4):  # FHSS
        pos = align(pos, 2) + 2
    if p0 & (1 << 5):  # dBm Antenna Signal
        if pos + 1 <= it_len:
            (rssi,) = struct.unpack_from("<b", pkt, pos)
        pos += 1

    return it_len, channel, rssi


def _parse_ies(buf: bytes) -> tuple[str | None, int | None]:
    ssid = None
    channel = None
    pos = 0
    n = len(buf)
    while pos + 2 <= n:
        tag = buf[pos]
        tlen = buf[pos + 1]
        pos += 2
        if pos + tlen > n:
            break
        val = buf[pos : pos + tlen]
        if tag == 0:
            if tlen > 0:
                ssid = val.decode("utf-8", errors="replace").strip("\x00")
            else:
                ssid = ""
        elif tag == 3 and tlen >= 1:
            channel = val[0]
        pos += tlen
    return ssid, channel


def ingest_pcap(conn: sqlite3.Connection, path: Path, extra_ouis: dict[str, str] | None = None) -> dict[str, int]:
    data = path.read_bytes()
    stats = {"packets": 0, "aps": 0, "probes": 0, "deauths": 0}
    if len(data) < 24:
        return stats

    magic = data[:4]
    if magic in (b"\xd4\xc3\xb2\xa1", b"\x4d\x3c\xb2\xa1"):
        endian = "<"
    elif magic in (b"\xa1\xb2\xc3\xd4", b"\xa1\xb2\x3c\x4d"):
        endian = ">"
    else:
        return stats

    _m, _maj, _min, _tz, _sig, _snap, linktype = struct.unpack_from(f"{endian}IHHIIII", data, 0)
    if linktype not in (105, 127):
        return stats

    pos = 24
    src_name = source_name(path)
    while pos + 16 <= len(data):
        ts_sec, _ts_usec, incl_len, _orig_len = struct.unpack_from(f"{endian}IIII", data, pos)
        pos += 16
        if incl_len == 0 or pos + incl_len > len(data):
            break
        pkt = data[pos : pos + incl_len]
        pos += incl_len
        ts_sec = wall_time(ts_sec)
        stats["packets"] += 1

        if linktype == 127:
            off, rt_ch, rssi = _parse_radiotap(pkt)
        else:
            off, rt_ch, rssi = 0, 0, None

        frame = pkt[off:]
        if len(frame) < 24:
            continue

        fc = struct.unpack_from("<H", frame, 0)[0]
        ftype = (fc >> 2) & 0x3
        subtype = (fc >> 4) & 0xF
        if ftype != 0:  # Management frames only
            continue

        addr1 = fmt_mac(frame[4:10])
        addr2 = fmt_mac(frame[10:16])
        addr3 = fmt_mac(frame[16:22])

        if subtype in (8, 5) and len(frame) >= 36:  # Beacon / Probe Response
            ssid, ds_ch = _parse_ies(frame[36:])
            ch = ds_ch or rt_ch
            vendor = lookup_oui(addr3, extra_ouis)
            conn.execute(
                """
                INSERT INTO wifi_aps (bssid, ssid, vendor, channel, best_rssi, beacons, last_seen)
                VALUES (?, ?, ?, ?, ?, 1, ?)
                ON CONFLICT(bssid) DO UPDATE SET
                    ssid = CASE WHEN excluded.ssid != '' AND excluded.ssid IS NOT NULL THEN excluded.ssid ELSE wifi_aps.ssid END,
                    channel = CASE WHEN excluded.channel > 0 THEN excluded.channel ELSE wifi_aps.channel END,
                    best_rssi = CASE WHEN excluded.best_rssi IS NOT NULL AND (wifi_aps.best_rssi IS NULL OR excluded.best_rssi > wifi_aps.best_rssi)
                                     THEN excluded.best_rssi ELSE wifi_aps.best_rssi END,
                    beacons = wifi_aps.beacons + 1,
                    last_seen = NULLIF(MAX(COALESCE(wifi_aps.last_seen, 0), COALESCE(excluded.last_seen, 0)), 0)
                """,
                (addr3, ssid or "", vendor, ch, rssi, ts_sec),
            )
            stats["aps"] += 1
        elif subtype == 4 and len(frame) >= 26:  # Probe Request
            ssid, ds_ch = _parse_ies(frame[24:])
            if ssid:
                ch = ds_ch or rt_ch
                vendor = lookup_oui(addr2, extra_ouis)
                conn.execute(
                    """
                    INSERT OR IGNORE INTO wifi_probes (client_mac, vendor, ssid, channel, rssi, source_file, seen_at)
                    VALUES (?, ?, ?, ?, ?, ?, ?)
                    """,
                    (addr2, vendor, ssid, ch, rssi, src_name, ts_sec),
                )
                stats["probes"] += 1
        elif subtype in (10, 12) and len(frame) >= 26:  # Disassoc / Deauth
            (reason,) = struct.unpack_from("<H", frame, 24)
            conn.execute(
                """
                INSERT INTO wifi_deauths (src_mac, dst_mac, bssid, reason, channel, rssi, count, source_file)
                VALUES (?, ?, ?, ?, ?, ?, 1, ?)
                ON CONFLICT(src_mac, dst_mac, bssid, reason, source_file)
                DO UPDATE SET count = wifi_deauths.count + 1
                """,
                (addr2, addr1, addr3, reason, rt_ch, rssi, src_name),
            )
            stats["deauths"] += 1

    return stats


def ingest_ble_jsonl(conn: sqlite3.Connection, path: Path, extra_ouis: dict[str, str] | None = None) -> dict[str, int]:
    stats = {"records": 0, "alerts": 0}
    alerted: set[str] = set()  # One alert per device and log; the log repeats every 5 s
    for raw_line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw_line.strip()
        if not line:
            continue
        try:
            rec = json.loads(line)
        except json.JSONDecodeError:
            continue
        mac = str(rec.get("mac", "")).upper().strip()
        if not mac:
            continue
        if "epoch" not in rec:
            mac = flip_mac(mac)
        name = str(rec.get("name", ""))
        dtype = str(rec.get("type", "BLE"))
        mfg = str(rec.get("mfg", ""))
        svc = str(rec.get("svc", ""))
        rssi = rec.get("rssi")
        ts = wall_time(rec.get("epoch"))  # "ts" is only milliseconds since boot
        vendor = lookup_oui(mac, extra_ouis)

        conn.execute(
            """
            INSERT INTO ble_devices (mac, name, device_type, vendor, mfg_id, service_uuid, best_rssi, seen_count, first_seen, last_seen)
            VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?, ?)
            ON CONFLICT(mac) DO UPDATE SET
                name = CASE WHEN excluded.name != '' THEN excluded.name ELSE ble_devices.name END,
                device_type = CASE WHEN excluded.device_type != '' THEN excluded.device_type ELSE ble_devices.device_type END,
                mfg_id = CASE WHEN excluded.mfg_id NOT IN ('', '0x0000') THEN excluded.mfg_id ELSE ble_devices.mfg_id END,
                service_uuid = CASE WHEN excluded.service_uuid != '' THEN excluded.service_uuid ELSE ble_devices.service_uuid END,
                best_rssi = CASE WHEN excluded.best_rssi IS NOT NULL AND (ble_devices.best_rssi IS NULL OR excluded.best_rssi > ble_devices.best_rssi)
                                 THEN excluded.best_rssi ELSE ble_devices.best_rssi END,
                seen_count = ble_devices.seen_count + 1,
                last_seen = NULLIF(MAX(COALESCE(ble_devices.last_seen, 0), COALESCE(excluded.last_seen, 0)), 0)
            """,
            (mac, name, dtype, vendor, mfg, svc, rssi, ts, ts),
        )
        stats["records"] += 1
        if dtype in ("AirTag", "Flipper", "Flock", "Skimmer") and mac not in alerted:
            alerted.add(mac)
            conn.execute(
                "INSERT INTO alerts (kind, detail, rssi, channel, source_file, seen_at) VALUES (?, ?, ?, 0, ?, ?)",
                (dtype.upper(), f"{mac} {name}".strip(), rssi, source_name(path), ts),
            )
            stats["alerts"] += 1
    return stats


def ingest_recon_file(conn: sqlite3.Connection, path: Path, extra_ouis: dict[str, str] | None = None) -> dict[str, int]:
    data = path.read_bytes()
    stats = {"records": 0}
    src_name = source_name(path)
    try:
        manifest = json.loads((path.parent / "session.json").read_text(encoding="utf-8"))
        start = wall_time(manifest.get("start_epoch"))
        reversed_ble = "start_epoch" not in manifest
    except (OSError, ValueError, AttributeError):
        start = None
        reversed_ble = True

    def seen(elapsed_ms: int) -> int | None:
        return start + elapsed_ms // 1000 if start else None

    if data.startswith(RCN_MAGIC):
        payload = data[len(RCN_MAGIC) :]
        usable = len(payload) - (len(payload) % RCN_RECORD.size)
        for elapsed, _lat, _lon, mac_b, rssi, ch, raw_type in RCN_RECORD.iter_unpack(payload[:usable]):
            kind = raw_type.decode("ascii", errors="replace").lower()
            mac = fmt_mac(mac_b[::-1] if reversed_ble and kind in "bi" else mac_b)
            vendor = lookup_oui(mac, extra_ouis)
            if kind == "a":
                conn.execute(
                    """
                    INSERT INTO wifi_aps (bssid, ssid, vendor, channel, best_rssi, beacons, last_seen)
                    VALUES (?, '', ?, ?, ?, 1, ?)
                    ON CONFLICT(bssid) DO UPDATE SET
                        best_rssi = MAX(COALESCE(wifi_aps.best_rssi, -127), excluded.best_rssi),
                        beacons = wifi_aps.beacons + 1,
                        last_seen = NULLIF(MAX(COALESCE(wifi_aps.last_seen, 0), COALESCE(excluded.last_seen, 0)), 0)
                    """,
                    (mac, vendor, ch, rssi, seen(elapsed)),
                )
            elif kind == "b":
                conn.execute(
                    """
                    INSERT INTO ble_devices (mac, name, device_type, vendor, mfg_id, service_uuid, best_rssi, seen_count, first_seen, last_seen)
                    VALUES (?, '', 'ReconBLE', ?, '', '', ?, 1, ?, ?)
                    ON CONFLICT(mac) DO UPDATE SET
                        best_rssi = MAX(COALESCE(ble_devices.best_rssi, -127), excluded.best_rssi),
                        seen_count = ble_devices.seen_count + 1,
                        last_seen = NULLIF(MAX(COALESCE(ble_devices.last_seen, 0), COALESCE(excluded.last_seen, 0)), 0)
                    """,
                    (mac, vendor, rssi, seen(elapsed), seen(elapsed)),
                )
            elif kind == "d":
                conn.execute(
                    "INSERT INTO alerts (kind, detail, rssi, channel, source_file, seen_at) VALUES ('RECON_DEAUTH', ?, ?, ?, ?, ?)",
                    (mac, rssi, ch, src_name, seen(elapsed)),
                )
            stats["records"] += 1
    elif data.startswith(PRB_MAGIC):
        payload = data[len(PRB_MAGIC) :]
        usable = len(payload) - (len(payload) % PRB_RECORD.size)
        for elapsed, _lat, _lon, mac_b, rssi, ch, ssid_len, raw_ssid in PRB_RECORD.iter_unpack(payload[:usable]):
            mac = fmt_mac(mac_b)
            ssid = raw_ssid[: min(ssid_len, 24)].decode("utf-8", errors="replace").strip("\x00")
            if ssid:
                conn.execute(
                    """
                    INSERT OR IGNORE INTO wifi_probes (client_mac, vendor, ssid, channel, rssi, source_file, seen_at)
                    VALUES (?, ?, ?, ?, ?, ?, ?)
                    """,
                    (mac, lookup_oui(mac, extra_ouis), ssid, ch, rssi, src_name, seen(elapsed)),
                )
            stats["records"] += 1
    elif data.startswith(REL_MAGIC):
        payload = data[len(REL_MAGIC) :]
        usable = len(payload) - (len(payload) % REL_RECORD.size)
        for sta_b, ap_b in REL_RECORD.iter_unpack(payload[:usable]):
            sta = fmt_mac(sta_b)
            ap = fmt_mac(ap_b)
            conn.execute(
                """
                INSERT OR IGNORE INTO wifi_links (station_mac, bssid, station_vendor, source_file)
                VALUES (?, ?, ?, ?)
                """,
                (sta, ap, lookup_oui(sta, extra_ouis), src_name),
            )
            stats["records"] += 1

    return stats


def ingest_path(target: Path, db_path: Path) -> dict[str, Any]:
    db_path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(db_path)
    init_db(conn)

    candidates = [target] if target.is_file() else sorted(p for p in target.rglob("*") if p.is_file())
    summary = {"files_ingested": 0, "files_skipped": 0, "details": []}

    for file_path in candidates:
        suffix = file_path.suffix.lower()
        if suffix not in (".pcap", ".jsonl", ".rlog"):
            continue

        digest = hashlib.sha256(file_path.read_bytes()).hexdigest()
        existing = conn.execute("SELECT id FROM files WHERE sha256 = ?", (digest,)).fetchone()
        if existing:
            summary["files_skipped"] += 1
            continue

        if suffix == ".pcap":
            detail = ingest_pcap(conn, file_path)
            kind = "pcap"
        elif suffix == ".jsonl":
            detail = ingest_ble_jsonl(conn, file_path)
            kind = "ble_jsonl"
        else:
            detail = ingest_recon_file(conn, file_path)
            kind = f"recon_{file_path.stem}"

        conn.execute(
            "INSERT INTO files (path, sha256, kind, size_bytes, ingested_at) VALUES (?, ?, ?, ?, ?)",
            (str(file_path), digest, kind, file_path.stat().st_size, int(time.time())),
        )
        conn.commit()
        summary["files_ingested"] += 1
        summary["details"].append({"file": str(file_path), "kind": kind, **detail})

    conn.close()
    return summary


def db_summary(db_path: Path) -> dict[str, Any]:
    if not db_path.exists():
        return {"exists": False, "db": str(db_path)}
    conn = sqlite3.connect(db_path)
    conn.row_factory = sqlite3.Row
    counts = {
        table: conn.execute(f"SELECT COUNT(*) FROM {table}").fetchone()[0]
        for table in ("files", "wifi_aps", "wifi_probes", "wifi_deauths", "wifi_links", "ble_devices", "alerts")
    }
    top_probed = [
        readable(r)
        for r in conn.execute(
            "SELECT ssid, COUNT(DISTINCT client_mac) AS clients FROM wifi_probes GROUP BY ssid ORDER BY clients DESC LIMIT 10"
        )
    ]
    top_aps = [
        readable(r)
        for r in conn.execute(
            "SELECT bssid, ssid, vendor, channel, best_rssi, beacons FROM wifi_aps ORDER BY beacons DESC LIMIT 10"
        )
    ]
    top_ble = [
        readable(r)
        for r in conn.execute(
            "SELECT mac, name, device_type, vendor, mfg_id, best_rssi, seen_count, last_seen FROM ble_devices ORDER BY seen_count DESC LIMIT 10"
        )
    ]
    recent_alerts = [
        readable(r)
        for r in conn.execute(
            "SELECT kind, detail, rssi, channel, source_file, seen_at FROM alerts ORDER BY id DESC LIMIT 10"
        )
    ]
    top_alerts = [
        dict(r)
        for r in conn.execute(
            "SELECT kind, detail, COUNT(*) AS alerts FROM alerts GROUP BY kind, detail ORDER BY alerts DESC LIMIT 10"
        )
    ]
    conn.close()
    return {
        "exists": True,
        "db": str(db_path),
        "counts": counts,
        "top_probed_ssids": top_probed,
        "top_aps": top_aps,
        "top_ble": top_ble,
        "top_alerts": top_alerts,
        "recent_alerts": recent_alerts,
    }


def _select(conn: sqlite3.Connection, table: str, columns: str, where: str, order: str, params: tuple) -> tuple[int, list[dict[str, Any]]]:
    """How many rows match, and the first MAX_ROWS of them."""
    total = conn.execute(f"SELECT COUNT(*) FROM {table} WHERE {where}", params).fetchone()[0]
    rows = conn.execute(f"SELECT {columns} FROM {table} WHERE {where} ORDER BY {order} LIMIT {MAX_ROWS}", params)
    return total, [readable(r) for r in rows]


def db_search(db_path: Path, query: str) -> dict[str, Any]:
    """Newest matches first, then undated ones by times seen. totals and ble_types count every match."""
    if not db_path.exists():
        return {"exists": False, "query": query}
    like = f"%{query}%"
    conn = sqlite3.connect(db_path)
    conn.row_factory = sqlite3.Row
    companies = [code for code, name in BLE_COMPANIES.items() if query.lower() in name.lower()]
    searches = {
        "wifi_aps": (("bssid", "ssid", "vendor"), "last_seen DESC, beacons DESC"),
        "wifi_probes": (("client_mac", "ssid", "vendor"), "seen_at DESC"),
        "ble_devices": (("mac", "name", "device_type", "vendor", "mfg_id"), "last_seen DESC, seen_count DESC"),
        "alerts": (("kind", "detail"), "seen_at DESC"),
    }
    res: dict[str, Any] = {"query": query, "totals": {}}
    for table, (columns, order) in searches.items():
        where = " OR ".join(f"{column} LIKE ?" for column in columns)
        params = [like] * len(columns)
        if table == "ble_devices" and companies:
            where += f" OR LOWER(mfg_id) IN ({', '.join('?' * len(companies))})"
            params += companies
        res["totals"][table], res[table] = _select(conn, table, "*", where, order, tuple(params))
        if table == "ble_devices":
            types = conn.execute(f"SELECT device_type, COUNT(*) FROM {table} WHERE {where} GROUP BY device_type ORDER BY 2 DESC", params)
            res["ble_types"] = {name or "unknown": count for name, count in types}
    conn.close()
    return res


def db_recent(db_path: Path, hours: float) -> dict[str, Any]:
    """Everything seen in the last N hours. Records without a real time are left out."""
    if not db_path.exists():
        return {"exists": False, "db": str(db_path)}
    since = int(time.time() - hours * 3600)
    queries = {
        "wifi_aps": ("bssid, ssid, vendor, channel, best_rssi, last_seen", "last_seen"),
        "wifi_probes": ("client_mac, vendor, ssid, channel, rssi, seen_at", "seen_at"),
        "ble_devices": ("mac, name, device_type, vendor, mfg_id, best_rssi, first_seen, last_seen", "last_seen"),
        "alerts": ("kind, detail, rssi, channel, seen_at", "seen_at"),
    }
    conn = sqlite3.connect(db_path)
    conn.row_factory = sqlite3.Row
    res: dict[str, Any] = {"hours": hours, "totals": {}}
    for table, (columns, seen) in queries.items():
        res["totals"][table], res[table] = _select(conn, table, columns, f"{seen} >= ?", f"{seen} DESC", (since,))
    conn.close()
    return res


def main() -> None:
    ap = argparse.ArgumentParser(prog="marauder_ingest", description=__doc__.splitlines()[0])
    ap.add_argument("--db", default="captures/neural_marauder.db")
    sub = ap.add_subparsers(dest="sub", required=True)

    p_ing = sub.add_parser("ingest", help="ingest pcap, ble jsonl, and recon files")
    p_ing.add_argument("target", help="file or directory to ingest")

    sub.add_parser("summary", help="print database summary as JSON")

    p_srch = sub.add_parser("search", help="search MAC, SSID, vendor, or device name")
    p_srch.add_argument("query")

    p_exp = sub.add_parser("export-json", help="export summary + tables to JSON")
    p_exp.add_argument("output")

    args = ap.parse_args()
    db_path = Path(args.db)

    if args.sub == "ingest":
        print(json.dumps(ingest_path(Path(args.target), db_path), indent=2))
    elif args.sub == "summary":
        print(json.dumps(db_summary(db_path), indent=2))
    elif args.sub == "search":
        print(json.dumps(db_search(db_path, args.query), indent=2))
    elif args.sub == "export-json":
        data = db_summary(db_path)
        Path(args.output).write_text(json.dumps(data, indent=2), encoding="utf-8")
        print(f"Exported to {args.output}")


if __name__ == "__main__":
    main()
