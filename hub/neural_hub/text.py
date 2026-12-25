"""Cleaning text that strangers can choose: device names, banners, network names."""

from __future__ import annotations

import re
import unicodedata

NAME_LIMIT = 48
MAC_RE = re.compile(r"\b([0-9A-Fa-f]{2}(?:[:-][0-9A-Fa-f]{2}){5})\b")


def clean(value: object, limit: int = NAME_LIMIT) -> str:
    """One line, no control or invisible characters, cut to `limit`."""
    text = " ".join(str(value or "").split())
    text = "".join(c for c in text if unicodedata.category(c)[0] != "C")
    return text if len(text) <= limit else text[: limit - 3] + "..."


def normalize_mac(value: object) -> str:
    mac = str(value or "").strip().upper().replace("-", ":")
    return mac if re.fullmatch(r"[0-9A-F]{2}(:[0-9A-F]{2}){5}", mac) else ""


def short_mac(value: object) -> str:
    """Keep the maker's half and the last byte: enough to tell devices apart."""
    mac = normalize_mac(value)
    return f"{mac[:8]}:..:{mac[-2:]}" if mac else ""


def hide_macs(text: str) -> str:
    return MAC_RE.sub(lambda m: short_mac(m.group(1)), text)


SCREEN_SUBSTITUTES = str.maketrans(
    {"\u2018": "'", "\u2019": "'", "\u201c": '"', "\u201d": '"', "\u2013": "-", "\u2014": "-",
     "\u2026": "...", "\u2022": "-", "\u00a0": " "}
)


def for_screen(text: str) -> str:
    """The Cardputer's font is plain ASCII. Line breaks survive."""
    text = text.translate(SCREEN_SUBSTITUTES)
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode("ascii")
    return "".join(c for c in text if c == "\n" or 32 <= ord(c) < 127).strip()
