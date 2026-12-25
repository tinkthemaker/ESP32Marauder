"""Known vulnerabilities for a software version, from vulners.com.

Makes the same request as nmap's vulners script, but separately from the scan, so
it can happen later from another network. Only the software's name and version
are sent.
"""

from __future__ import annotations

import json
import re
import urllib.error
import urllib.parse
import urllib.request
from typing import Any, Callable

URL = "https://vulners.com/api/v3/burp/software/"
CVE_RE = re.compile(r"CVE-\d{4}-\d{4,7}")
PER_SERVICE = 5
MAX_LOOKUPS = 40


class LookupUnavailable(Exception):
    pass


def fetch(url: str) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": "neural-hub/1"})
    try:
        with urllib.request.urlopen(request, timeout=20) as response:
            return response.read(4_000_000)
    except (urllib.error.URLError, OSError) as exc:
        raise LookupUnavailable(str(exc)) from exc


def query(port: dict[str, Any]) -> tuple[str, str, str] | None:
    """(software, version, type) for a port, or None if nmap found no version."""
    for cpe in port["cpe"]:
        parts = cpe.split(":")
        number = re.match(r"[\d.]+", parts[4]) if len(parts) > 4 else None
        if number:
            return cpe, number.group(), "cpe"
    number = re.search(r"\d+(\.\d+)+\w*", port["version"])
    return (port["product"], number.group(), "software") if port["product"] and number else None


def service_key(port: dict[str, Any]) -> str:
    asked = query(port)
    return f"{asked[0]} {asked[1]}" if asked else ""


def find(asked: tuple[str, str, str], fetcher: Callable[[str], bytes] = fetch) -> list[dict[str, Any]]:
    software, version, kind = asked
    params = urllib.parse.urlencode({"software": software, "version": version, "type": kind})
    try:
        reply = json.loads(fetcher(f"{URL}?{params}"))
    except ValueError as exc:
        raise LookupUnavailable("unreadable reply") from exc
    if not isinstance(reply, dict):
        raise LookupUnavailable("unreadable reply")
    if reply.get("result") != "OK":
        # "Nothing found" also arrives as a warning; anything else is a failed lookup
        message = str((reply.get("data") or {}).get("warning") or (reply.get("data") or {}).get("error") or "")
        if "nothing found" in message.lower():
            return []
        raise LookupUnavailable(message[:100] or "the lookup was refused")
    best: dict[str, float] = {}
    for item in reply.get("data", {}).get("search", []):
        source = item.get("_source", {})
        cve = str(source.get("id", "")).upper()
        if CVE_RE.fullmatch(cve):
            try:
                score = float((source.get("cvss") or {}).get("score") or 0)
            except (TypeError, ValueError):
                score = 0.0
            best[cve] = max(best.get(cve, 0.0), score)
    ranked = sorted(best.items(), key=lambda v: (-v[1], v[0]))
    return [{"id": cve, "cvss": score} for cve, score in ranked[:PER_SERVICE]]


def find_all(hosts: list[dict[str, Any]], fetcher: Callable[[str], bytes] = fetch) -> dict[str, list[dict]]:
    """One entry per software version seen, including those with nothing known."""
    wanted = {service_key(p): query(p) for h in hosts for p in h["ports"] if query(p)}
    return {key: find(asked, fetcher) for key, asked in list(wanted.items())[:MAX_LOOKUPS] if asked}
