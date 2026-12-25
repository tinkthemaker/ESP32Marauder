"""Runs nmap in fixed profiles, only where a permission record allows it."""

from __future__ import annotations

import re
import subprocess
import tempfile
import threading
import time
import xml.etree.ElementTree as ET
from typing import Any, Callable

from .netinfo import current_network
from .permission import PROFILES, CurrentNetwork, NetworkRecord, NotPermitted, Targets, check, targets
from .store import Store
from .text import clean, normalize_mac

RECHECK_S = 5.0
BATCH = 8  # Hosts per nmap run after discovery, so progress is saved often
STAGE_LIMIT_S = 1800

# The only nmap options the hub ever uses. Nothing here comes from a caller.
STAGE_ARGS = {
    "devices": ("-sn", "-T3", "--max-retries", "2"),
    "ports": ("-sT", "-Pn", "-T3", "--top-ports", "200", "--open", "--max-retries", "1", "--host-timeout", "3m"),
    "services": ("-sT", "-Pn", "-T3", "-sV", "--version-light", "--open", "--max-retries", "1", "--host-timeout", "5m"),
}
STAGE_NAMES = {"devices": "Finding devices", "ports": "Checking ports", "services": "Identifying software"}


class Stopped(Exception):
    """The person pressed stop."""


def nmap_args(stage: str, where: list[str], exclude: tuple[str, ...] = (), ports: tuple[int, ...] = ()) -> list[str]:
    argv = ["nmap", *STAGE_ARGS[stage], "-oX", "-"]
    if ports:
        argv += ["-p", ",".join(map(str, ports))]
    if exclude:
        argv += ["--exclude", ",".join(exclude)]
    return argv + where


def parse_nmap(xml: str) -> list[dict[str, Any]]:
    hosts = []
    for node in ET.fromstring(xml).findall("host"):
        state = node.find("status")
        if state is not None and state.get("state") != "up":
            continue
        addresses = {a.get("addrtype"): a for a in node.findall("address")}
        if "ipv4" not in addresses:
            continue
        name = node.find("hostnames/hostname")
        ports = []
        for port in node.findall("ports/port"):
            open_state = port.find("state")
            if open_state is None or open_state.get("state") != "open":
                continue
            service = port.find("service")
            info = service.attrib if service is not None else {}
            cpes = [c.text or "" for c in port.findall("service/cpe")]
            ports.append({
                "port": int(port.get("portid", 0)),
                "service": clean(info.get("name"), 24),
                "product": clean(info.get("product")),
                "version": clean(info.get("version"), 32),
                "cpe": [c for c in cpes if re.fullmatch(r"cpe:/a:[A-Za-z0-9._~%+:-]{3,120}", c)][:3],
            })
        mac = addresses.get("mac")
        hosts.append({
            "ip": addresses["ipv4"].get("addr", ""),
            "mac": normalize_mac(mac.get("addr")) if mac is not None else "",
            "maker": clean(mac.get("vendor"), 32) if mac is not None else "",
            "name": clean(name.get("name")) if name is not None else "",
            "ports": ports,
        })
    return hosts


class Scanner:
    """One scan at a time. Every nmap run is preceded and accompanied by a permission check."""

    def __init__(
        self,
        store: Store,
        network: Callable[[], CurrentNetwork | None] = current_network,
        now: Callable[[], float] = time.time,
        popen: Callable[..., Any] = subprocess.Popen,
        recheck_s: float = RECHECK_S,
    ) -> None:
        self.store = store
        self.network = network
        self.now = now
        self._popen = popen
        self._recheck_s = recheck_s
        self._busy = threading.Lock()

    @property
    def running(self) -> bool:
        return self._busy.locked()

    def permitted(self, record_id: int, profile: str) -> tuple[NetworkRecord, Targets]:
        """Reads the record again every time, so closing it stops a running scan."""
        record, current = self.store.network(record_id), self.network()
        check(record, current, profile, int(self.now()))
        assert record is not None and current is not None
        return record, targets(record, current)

    def run(
        self,
        record_id: int,
        profile: str,
        progress: Callable[[str], None] = lambda text: None,
        cancel: threading.Event | None = None,
    ) -> int:
        """Returns the scan's id. Raises NotPermitted only if nothing was started."""
        cancel = cancel or threading.Event()
        if not self._busy.acquire(blocking=False):
            raise NotPermitted("A check is already running")
        try:
            _, where = self.permitted(record_id, profile)
            scan_id = self.store.start_scan(record_id, profile, where.cidr, where.exclude)
            try:
                self._stages(scan_id, record_id, profile, where, progress, cancel)
                outcome = "complete"
            except Stopped:
                outcome = "stopped: you stopped it"
            except NotPermitted as exc:
                outcome = f"stopped: {exc}"
            except (OSError, RuntimeError, ET.ParseError) as exc:
                outcome = f"failed: {clean(exc, 100)}"
            self.store.end_scan(scan_id, outcome)
            return scan_id
        finally:
            self._busy.release()

    def _stages(self, scan_id: int, record_id: int, profile: str, where: Targets,
                progress: Callable[[str], None], cancel: threading.Event) -> None:
        def nmap(stage: str, hosts: list[str], ports: tuple[int, ...] = ()) -> list[dict[str, Any]]:
            _, again = self.permitted(record_id, profile)
            if again != where:
                raise NotPermitted("This network's addresses have changed")
            xml = self._nmap(nmap_args(stage, hosts, where.exclude, ports), record_id, profile, cancel)
            # nmap was told to skip these; make sure nothing else is kept either
            return [h for h in parse_nmap(xml) if where.contains(h["ip"])]

        progress(STAGE_NAMES["devices"])
        found = {h["ip"]: h for h in nmap("devices", [where.cidr])}
        self.store.save_hosts(scan_id, list(found.values()))
        for stage in PROFILES[1 : PROFILES.index(profile) + 1]:
            todo = list(found) if stage == "ports" else [ip for ip, h in found.items() if h["ports"]]
            for start in range(0, len(todo), BATCH):
                batch = todo[start : start + BATCH]
                progress(f"{STAGE_NAMES[stage]} {start + 1}-{start + len(batch)} of {len(todo)}")
                ports: tuple[int, ...] = ()
                if stage == "services":
                    ports = tuple(sorted({p["port"] for ip in batch for p in found[ip]["ports"]}))
                for host in nmap(stage, batch, ports):
                    # A port that closed since the last stage stays listed, without software
                    merged = {p["port"]: p for p in found[host["ip"]]["ports"]} | {p["port"]: p for p in host["ports"]}
                    found[host["ip"]]["ports"] = [merged[p] for p in sorted(merged)]
                self.store.save_hosts(scan_id, list(found.values()))

    def _nmap(self, argv: list[str], record_id: int, profile: str, cancel: threading.Event) -> str:
        with tempfile.TemporaryFile() as out, tempfile.TemporaryFile() as err:
            process = self._popen(argv, stdin=subprocess.DEVNULL, stdout=out, stderr=err)
            deadline = time.monotonic() + STAGE_LIMIT_S
            next_check = time.monotonic() + self._recheck_s
            try:
                while process.poll() is None:
                    if cancel.wait(0.1):
                        raise Stopped
                    if time.monotonic() > deadline:
                        raise RuntimeError("The check took too long")
                    if time.monotonic() >= next_check:
                        self.permitted(record_id, profile)
                        next_check = time.monotonic() + self._recheck_s
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(3)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
            out.seek(0)
            err.seek(0)
            if process.returncode != 0:
                raise RuntimeError(f"nmap: {err.read(300).decode('utf-8', 'replace') or process.returncode}")
            return out.read().decode("utf-8", "replace")


def changes(before: dict[str, Any], after: dict[str, Any]) -> dict[str, list]:
    """What is new or gone between two scans. Devices are matched by hardware address when known."""
    def key(host: dict[str, Any]) -> str:
        return host["mac"] or host["ip"]

    old, new = {key(h): h for h in before["hosts"]}, {key(h): h for h in after["hosts"]}
    opened = []
    if before["profile"] != "devices" and after["profile"] != "devices":
        for k in new.keys() & old.keys():
            known = {p["port"] for p in old[k]["ports"]}
            opened += [{"ip": new[k]["ip"], "port": p["port"]} for p in new[k]["ports"] if p["port"] not in known]
    return {
        "new_devices": [new[k] for k in new.keys() - old.keys()],
        "missing_devices": [old[k] for k in old.keys() - new.keys()],
        "newly_open_ports": sorted(opened, key=lambda p: (p["ip"], p["port"])),
    }
