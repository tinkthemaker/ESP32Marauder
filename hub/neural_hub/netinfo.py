"""Which Wi-Fi network the Pi is on, read from the system on every call."""

from __future__ import annotations

import ipaddress
import json
import re
import subprocess
from typing import Callable

from .permission import CurrentNetwork
from .text import normalize_mac

Runner = Callable[[list[str]], str]


def run(argv: list[str]) -> str:
    try:
        return subprocess.run(argv, capture_output=True, text=True, errors="replace", timeout=5).stdout
    except (OSError, subprocess.TimeoutExpired):
        return ""


def _json(text: str) -> list[dict]:
    try:
        value = json.loads(text or "[]")
    except json.JSONDecodeError:
        return []
    return [v for v in value if isinstance(v, dict)] if isinstance(value, list) else []


def current_network(runner: Runner = run) -> CurrentNetwork | None:
    """None unless the default route leaves through a joined Wi-Fi network."""
    routes = _json(runner(["ip", "-j", "-4", "route", "show", "default"]))
    if not routes:
        return None
    # Two default routes are possible; the lowest metric is the one in use
    route = min(routes, key=lambda r: r.get("metric", 0))
    interface, router = str(route.get("dev", "")), str(route.get("gateway", ""))
    if not interface or not router:
        return None

    ssid = re.search(r"^\s*SSID: (.*)$", runner(["iw", "dev", interface, "link"]), re.M)
    if not ssid or not ssid.group(1):
        return None

    addresses = [
        a for link in _json(runner(["ip", "-j", "-4", "addr", "show", "dev", interface]))
        for a in link.get("addr_info", []) if a.get("scope") == "global"
    ]
    own = next(
        (a for a in addresses
         if ipaddress.ip_address(router) in ipaddress.ip_network(f"{a['local']}/{a['prefixlen']}", strict=False)),
        None,
    )
    if own is None:
        return None

    mac = _router_mac(runner, router, interface)
    if not mac:
        runner(["ping", "-c", "1", "-W", "1", router])  # Fills the neighbour table
        mac = _router_mac(runner, router, interface)
    if not mac:
        return None
    subnet = ipaddress.ip_network(f"{own['local']}/{own['prefixlen']}", strict=False)
    return CurrentNetwork(ssid.group(1), mac, str(subnet), own["local"], interface)


def _router_mac(runner: Runner, router: str, interface: str) -> str:
    for entry in _json(runner(["ip", "-j", "-4", "neigh", "show", router, "dev", interface])):
        mac = normalize_mac(entry.get("lladdr"))
        if mac:
            return mac
    return ""
