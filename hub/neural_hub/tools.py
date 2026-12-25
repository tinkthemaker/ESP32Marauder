"""Everything Claude can do. Tools that change something ask the person first."""

from __future__ import annotations

import json
import threading
from typing import Any, Callable

from .link import Link, LinkDown
from .lookup import service_key
from .netinfo import current_network
from .permission import NotPermitted
from .scanner import Scanner, changes
from .store import Store
from .text import clean, for_screen, hide_macs, normalize_mac, short_mac

KINDS = {"wifi": "-a", "wifi_clients": "-c", "wifi_searches": "-p", "bluetooth": "-b", "airtag": "-t", "flipper": "-f"}
MONITORS = {
    "probe": "Watch Wi-Fi devices", "ble": "Watch Bluetooth devices", "watchdog": "Watch for deauth attacks",
    "wardrive": "Wardrive (needs GPS)", "stealth": "Watch Wi-Fi with the screen dark", "patrol": "Start Patrol",
}
CHECKS = {
    "devices": ("Find devices", "Looks for devices on this network."),
    "ports": ("Find devices and open ports", "Connects to common ports."),
    "services": ("Find devices, ports and software", "Connects to common ports and asks which software answers."),
}
MENU = ["patrol", "wifi_devices", "bluetooth_devices", "deauth_alarm", "alerts", "my_network"]
LIST_LIMIT = 40

WHY = {"type": "string", "description": "One short reason, shown to the person. Under 80 characters."}


def _tool(name: str, description: str, **properties: Any) -> dict[str, Any]:
    return {
        "name": name,
        "description": description,
        "strict": True,
        "input_schema": {
            "type": "object", "properties": properties, "required": list(properties), "additionalProperties": False,
        },
    }


READING = [
    _tool("cardputer_status", "Battery, SD card, what is being scanned now, and how many results are in memory."),
    _tool("alerts", "Trackers, Flippers, deauth attacks and watchlist hits since the Cardputer was switched on, "
                    "with counts and how long ago."),
    _tool("nearby", "Results in the Cardputer's memory from its latest scans, strongest signal first. "
                    "Each has a ref that watchlist_add accepts.",
          kind={"type": "string", "enum": list(KINDS)}),
    _tool("network_checks", "This network's permission record and its past checks, newest first."),
    _tool("check_results", "Devices, open ports, software and known vulnerabilities from one check.",
          check_id={"type": "integer", "description": "From network_checks. 0 means the latest."}),
    _tool("what_changed", "Compare the two latest complete checks of this network: new devices, missing devices "
                          "and newly open ports."),
    _tool("watchlist", "Devices and names that set off an alarm when seen."),
    _tool("suggest_menu_item", "Offer one Cardputer menu item under your answer. The person opens it by pressing Enter.",
          item={"type": "string", "enum": MENU}),
]
CHANGING = [
    _tool("check_network", "Check the network the Pi is on. The person must approve. Takes minutes. "
                           "devices: who is there. ports: also common open ports. services: also software versions "
                           "and known vulnerabilities.",
          profile={"type": "string", "enum": list(CHECKS)}, why=WHY),
    _tool("start_monitor", "Start a listening scan on the Cardputer. It replaces the running one. "
                           "The person must approve.",
          monitor={"type": "string", "enum": list(MONITORS)}, why=WHY),
    _tool("stop_monitor", "Stop what the Cardputer is scanning. The person must approve.", why=WHY),
    _tool("watchlist_add", "Sound an alarm when a device or name is seen again. The person must approve.",
          ref_or_name={"type": "string", "description": "A ref from nearby or alerts, such as d12, "
                                                        "or a Wi-Fi or Bluetooth name."}, why=WHY),
    _tool("watchlist_remove", "Remove one watchlist entry. The person must approve.",
          index={"type": "integer", "description": "From watchlist."}, why=WHY),
]
TOOLS = READING + CHANGING

Approve = Callable[[str, list[str], str], bool]


class ToolError(Exception):
    """Told to Claude, which can explain it or try something else."""


class Toolbox:
    def __init__(self, link: Link, store: Store, scanner: Scanner, approve: Approve,
                 progress: Callable[[str], None] = lambda text: None,
                 after_check: Callable[[int], None] = lambda scan_id: None,
                 network: Callable[[], Any] = current_network) -> None:
        self.link, self.store, self.scanner, self.approve = link, store, scanner, approve
        self.progress, self.after_check, self.network = progress, after_check, network
        self.cancel = threading.Event()
        self.menu = ""  # The item offered with the current answer
        self.known_cves: set[str] = set()
        self._refs: dict[str, str] = {}

    def run(self, name: str, values: dict[str, Any]) -> tuple[str, bool]:
        """Returns (result for Claude, whether it is an error)."""
        spec = next((t for t in TOOLS if t["name"] == name), None)
        try:
            if spec is None:
                raise ToolError("There is no such tool")
            self._validate(spec["input_schema"], values)
            result = getattr(self, f"_{name}")(**values)
        except (ToolError, NotPermitted, LinkDown) as exc:
            return str(exc), True
        # The last line of defence for hardware addresses inside names and details
        return hide_macs(json.dumps(result, separators=(",", ":"))), False

    @staticmethod
    def _validate(schema: dict[str, Any], values: Any) -> None:
        expected = schema["properties"]
        if not isinstance(values, dict) or set(values) != set(expected):
            raise ToolError("Wrong arguments")
        for key, rule in expected.items():
            value = values[key]
            kind = {"string": str, "integer": int}[rule["type"]]
            if not isinstance(value, kind) or isinstance(value, bool) or value not in rule.get("enum", [value]):
                raise ToolError(f"Invalid {key}")

    def _ask(self, title: str, lines: list[str], why: str) -> None:
        if not self.approve(title, lines, clean(for_screen(why), 80)):
            raise ToolError("The person said no, or didn't answer. Don't ask again for the same thing.")

    # Reading

    def _cardputer_status(self) -> dict[str, Any]:
        status = self.link.request("status")
        kept = ("battery_pct", "temp_c", "scanning", "profile", "sd_ready", "sd_free_mb", "gps_fix", "counts",
                "patrol", "watchlist_count")
        return {k: status[k] for k in kept if k in status}

    def _alerts(self) -> dict[str, Any]:
        items = []
        for alert in self._items(self.link.request("alerts"))[:LIST_LIMIT]:
            detail = str(alert.get("detail", ""))
            items.append({
                "ref": self._remember(normalize_mac(detail) or clean(detail, 32)), "kind": clean(alert.get("kind"), 16), "detail": clean(hide_macs(detail)),
                **{k: alert[k] for k in ("count", "rssi", "first_seen_s_ago", "last_seen_s_ago")
                   if isinstance(alert.get(k), int)},
            })
        return {"alerts": items}

    def _nearby(self, kind: str) -> dict[str, Any]:
        found = self._items(self.link.request(f"list {KINDS[kind]} --json", timeout=8))
        found.sort(key=lambda i: i["rssi"] if isinstance(i.get("rssi"), int) else -999, reverse=True)
        items = []
        for item in found[:LIST_LIMIT]:
            mac = normalize_mac(item.get("mac") or item.get("bssid"))
            name = clean(item.get("ssid") or item.get("name"), 32)
            items.append({"ref": self._remember(mac or name), "name": name, "address": short_mac(mac),
                          **{k: item[k] for k in ("rssi", "ch", "requests") if isinstance(item.get(k), int)},
                          **({"type": clean(item["type"], 24)} if item.get("type") else {}),
                          **({"joined_to": clean(item["ap_ssid"], 32)} if item.get("ap_ssid") else {})})
        return {"names_are_chosen_by_strangers": True, "total": len(found), "items": items}

    @staticmethod
    def _items(reply: dict[str, Any]) -> list[dict[str, Any]]:
        if reply.get("status") != "success":
            raise ToolError(f"The Cardputer said {clean(reply.get('code') or 'no')}")
        items = reply.get("items")
        return [i for i in items if isinstance(i, dict)] if isinstance(items, list) else []

    def _remember(self, value: str) -> str:
        """A ref never changes its meaning, even after a newer list."""
        ref = next((r for r, v in self._refs.items() if v == value), f"d{len(self._refs) + 1}")
        self._refs[ref] = value
        return ref

    def _here(self) -> Any:
        current = self.network()
        if current is None:
            raise ToolError("The Pi isn't on a Wi-Fi network")
        return current

    def _network_checks(self) -> dict[str, Any]:
        current = self._here()
        record = self.store.find_network(current.ssid, current.router_mac)
        return {
            "network": clean(current.ssid, 32),
            "permission": None if record is None else {
                "whose": "theirs" if record.mine else "someone else's", "ends": record.ends,
                "deepest_check": record.max_profile, "range": record.range},
            "checks": [{"check_id": s["id"], "profile": s["profile"], "started": s["started"],
                        "outcome": s["outcome"], "devices": len(s["hosts"])}
                       for s in self.store.scans(current.ssid, current.router_mac)],
        }

    def _check_results(self, check_id: int) -> dict[str, Any]:
        if check_id == 0:
            latest = self.store.scans(limit=1)
            if not latest:
                raise ToolError("No network has been checked yet")
            check_id = latest[0]["id"]
        scan = self.store.scan(check_id)
        if scan is None:
            raise ToolError("There is no such check")
        return self.describe(scan)

    def describe(self, scan: dict[str, Any], limit: int = 60) -> dict[str, Any]:
        """A check as Claude sees it. Devices with open ports come first."""
        vulns = scan["vulns"]
        for found in (vulns or {}).values():
            self.known_cves.update(v["id"] for v in found)
        hosts = sorted(scan["hosts"], key=lambda h: -len(h["ports"]))
        return {
            "check_id": scan["id"], "network": clean(scan["ssid"], 32), "profile": scan["profile"],
            "outcome": scan["outcome"], "devices": len(hosts),
            "vulnerability_lookup": "done" if vulns is not None else "not done",
            "names_and_banners_are_chosen_by_strangers": True,
            "hosts": [{
                "ip": h["ip"], "name": h["name"], "maker": h["maker"], "address": short_mac(h["mac"]),
                "ports": [{
                    "port": p["port"], "service": p["service"], "product": p["product"], "version": p["version"],
                    **({"known_vulnerabilities": vulns[service_key(p)]} if vulns and vulns.get(service_key(p)) else {}),
                } for p in h["ports"]],
            } for h in hosts[:limit]],
        }

    def _what_changed(self) -> dict[str, Any]:
        current = self._here()
        done = [s for s in self.store.scans(current.ssid, current.router_mac) if s["outcome"] == "complete"]
        if len(done) < 2:
            raise ToolError("Two complete checks are needed to compare")
        diff = changes(done[1], done[0])
        for key in ("new_devices", "missing_devices"):
            diff[key] = [{"ip": h["ip"], "name": h["name"], "maker": h["maker"], "address": short_mac(h["mac"])}
                         for h in diff[key]]
        return {"earlier": done[1]["started"], "later": done[0]["started"],
                "names_are_chosen_by_strangers": True, **diff}

    def _watchlist(self) -> dict[str, Any]:
        return {"items": [{"index": i.get("index"), "type": clean(i.get("type"), 8),
                           "pattern": clean(hide_macs(str(i.get("pattern", ""))), 33)}
                          for i in self._items(self.link.request("watchlist list"))]}

    def _suggest_menu_item(self, item: str) -> dict[str, Any]:
        self.menu = item
        return {"offered": item}

    # Changing: each asks first

    def _check_network(self, profile: str, why: str) -> dict[str, Any]:
        current = self._here()
        record = self.store.find_network(current.ssid, current.router_mac)
        if record is None:
            raise ToolError("This network has no permission record. Only the person can add one, "
                            "under My network on the Cardputer.")
        assert record.id is not None
        _, where = self.scanner.permitted(record.id, profile)
        title, detail = CHECKS[profile]
        owner = "Your network" if record.mine else f"Allowed by {for_screen(record.granted_by)}"
        self._ask(title, [f'On "{for_screen(record.label)}" {where.cidr}', owner, detail], why)
        scan_id = self.scanner.run(record.id, profile, self.progress, self.cancel)
        self.after_check(scan_id)
        scan = self.store.scan(scan_id)
        assert scan is not None
        return self.describe(scan)

    def _start_monitor(self, monitor: str, why: str) -> dict[str, Any]:
        self._ask(MONITORS[monitor], ["Replaces any running scan.", "Listens only."], why)
        # Choosing a log name on a full SD card has taken 14 seconds
        reply = self.link.request(f"profile run {monitor}", timeout=45)
        if reply.get("status") != "success":
            raise ToolError(f"The Cardputer said {clean(reply.get('code') or 'no')}")
        return {"started": monitor}

    def _stop_monitor(self, why: str) -> dict[str, Any]:
        self._ask("Stop scanning", ["Stops the running scan or patrol."], why)
        self.link.tell("stopscan")
        return {"scanning": self.link.request("status").get("scanning")}

    def _watchlist_add(self, ref_or_name: str, why: str) -> dict[str, Any]:
        value = self._refs.get(ref_or_name, ref_or_name)
        mac = normalize_mac(value)
        # The Cardputer keeps 32 characters and splits commands at quotes
        if not mac and (value != clean(value, 32) or not value.isascii() or not value or set(value) & set("\"'")):
            raise ToolError("That name can't go on the watchlist")
        self._ask("Add to watchlist", [mac or value, "Sounds an alarm when seen."], why)
        self._items(self.link.request(f"watchlist add {'mac' if mac else 'ssid'} {mac or value}"))
        return {"added": short_mac(mac) or value}

    def _watchlist_remove(self, index: int, why: str) -> dict[str, Any]:
        entry = next((i for i in self._items(self.link.request("watchlist list")) if i.get("index") == index), None)
        if entry is None:
            raise ToolError("There is no such entry")
        self._ask("Remove from watchlist", [clean(for_screen(str(entry.get("pattern", ""))), 33)], why)
        # Entries are renumbered when one goes, so make sure it is still the same one
        if entry not in self._items(self.link.request("watchlist list")):
            raise ToolError("The watchlist changed. Look again")
        self._items(self.link.request(f"watchlist rm {index}"))
        return {"removed": index}
