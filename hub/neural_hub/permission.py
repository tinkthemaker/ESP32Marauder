"""Which networks may be checked, by whom it was allowed, and what that covers."""

from __future__ import annotations

import ipaddress
from dataclasses import dataclass, field

from .text import clean, normalize_mac

DAY_S = 86_400
MAX_ADDRESSES = 1024
MAX_VISIT_S = 90 * DAY_S
PROFILES = ("devices", "ports", "services")  # Each one includes those before it
PRIVATE = tuple(ipaddress.ip_network(n) for n in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"))


class NotPermitted(Exception):
    """The reason is written for the person holding the Cardputer."""


@dataclass(frozen=True)
class CurrentNetwork:
    ssid: str
    router_mac: str
    subnet: str  # The directly joined subnet, such as 192.168.1.0/24
    own_ip: str
    interface: str


@dataclass(frozen=True)
class NetworkRecord:
    ssid: str
    router_mac: str
    range: str
    mine: bool
    granted_by: str = ""
    granted_how: str = ""
    max_profile: str = "services"
    exclude: tuple[str, ...] = field(default=())
    starts: int = 0
    ends: int | None = None
    id: int | None = None

    @property
    def label(self) -> str:
        return clean(self.ssid, 32)


@dataclass(frozen=True)
class Targets:
    cidr: str
    exclude: tuple[str, ...]

    def contains(self, ip: str) -> bool:
        try:
            address = ipaddress.ip_address(ip)
        except ValueError:
            return False
        return address in ipaddress.ip_network(self.cidr) and str(address) not in self.exclude


def _private_range(value: str) -> ipaddress.IPv4Network:
    try:
        network = ipaddress.IPv4Network(value, strict=False)
    except ValueError as exc:
        raise NotPermitted("That address range isn't valid") from exc
    if not any(network.subnet_of(p) for p in PRIVATE):
        raise NotPermitted("Only private home or office addresses can be checked")
    if network.num_addresses > MAX_ADDRESSES:
        raise NotPermitted(f"That range is over {MAX_ADDRESSES} addresses. Choose a smaller part")
    return network


def new_record(
    current: CurrentNetwork,
    *,
    mine: bool,
    now: int,
    granted_by: str = "",
    granted_how: str = "",
    max_profile: str = "services",
    exclude: tuple[str, ...] = (),
    address_range: str = "",
    ends: int | None = None,
) -> NetworkRecord:
    """A record for the network the Pi is joined to right now."""
    if not current.ssid or not normalize_mac(current.router_mac):
        raise NotPermitted("Join the network first")
    network = _private_range(address_range or current.subnet)
    if not network.subnet_of(ipaddress.IPv4Network(current.subnet)):
        raise NotPermitted("That range isn't part of this network")
    if max_profile not in PROFILES:
        raise NotPermitted("Unknown check")
    granted_by, granted_how = clean(granted_by), clean(granted_how)
    if mine:
        granted_by, granted_how = "", ""
    else:
        if not granted_by or not granted_how:
            raise NotPermitted("Say who gave permission and how")
        ends = ends if ends is not None else now + DAY_S
        if ends > now + MAX_VISIT_S:
            raise NotPermitted("Permission for someone else's network can last 90 days at most")
    if ends is not None and ends <= now:
        raise NotPermitted("The end date has already passed")
    skipped = []
    for item in exclude:
        try:
            skipped.append(str(ipaddress.IPv4Address(item)))
        except ValueError as exc:
            raise NotPermitted("A device to leave alone has an invalid address") from exc
    return NetworkRecord(
        ssid=current.ssid,
        router_mac=normalize_mac(current.router_mac),
        range=str(network),
        mine=mine,
        granted_by=granted_by,
        granted_how=granted_how,
        max_profile=max_profile,
        exclude=tuple(sorted(set(skipped), key=ipaddress.IPv4Address)),
        starts=now,
        ends=ends,
    )


def check(record: NetworkRecord | None, current: CurrentNetwork | None, profile: str, now: int) -> None:
    """Raise NotPermitted unless this scan may run on this network at this moment."""
    if record is None:
        raise NotPermitted("This network has no permission record")
    if current is None:
        raise NotPermitted("The Pi isn't on a Wi-Fi network")
    if record.ssid != current.ssid:
        raise NotPermitted("The Pi is on a different network")
    if not record.router_mac or record.router_mac != normalize_mac(current.router_mac):
        raise NotPermitted("Same network name, but a different router")
    if now < record.starts:
        # Also catches a Pi whose clock is wrong: it has no battery-backed clock
        raise NotPermitted("Permission hasn't started, or the Pi's clock is wrong")
    if record.ends is not None and now >= record.ends:
        raise NotPermitted("Permission for this network has ended")
    if not record.mine and (not record.granted_by or record.ends is None):
        raise NotPermitted("The permission record is incomplete")
    if profile not in PROFILES:
        raise NotPermitted("Unknown check")
    if PROFILES.index(profile) > PROFILES.index(record.max_profile):
        raise NotPermitted("The owner didn't agree to that check")


def targets(record: NetworkRecord, current: CurrentNetwork) -> Targets:
    allowed = _private_range(record.range)
    if not allowed.subnet_of(ipaddress.IPv4Network(current.subnet)):
        raise NotPermitted("This network's addresses have changed. Approve it again")
    return Targets(str(allowed), tuple(sorted({*record.exclude, current.own_ip}, key=ipaddress.IPv4Address)))
