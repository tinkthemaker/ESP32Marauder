"""The hub's side of PROTOCOL.md: frames both ways between the Pi and the Cardputer."""

from __future__ import annotations

import base64
import json
from typing import Any

PREFIX = "@MARAUDER:"
FRAME_LIMIT = 240  # The Cardputer's serial buffer holds 256 bytes
CHUNK = 220  # Base64 characters per frame
MESSAGE_LIMIT = 6000  # Base64 characters per message


def parse_line(line: str) -> dict[str, Any] | None:
    line = line.strip()
    if not line.startswith(PREFIX + "{"):
        return None
    try:
        frame = json.loads(line[len(PREFIX):])
    except (ValueError, RecursionError):
        return None
    return frame if isinstance(frame, dict) else None


def encode(message: dict[str, Any], number: int) -> list[str]:
    """One message as `hub <number> <part> <parts> <base64>` command lines."""
    body = base64.b64encode(json.dumps(message, separators=(",", ":")).encode()).decode()
    if len(body) > MESSAGE_LIMIT:
        raise ValueError("Message too long for the Cardputer")
    parts = [body[i : i + CHUNK] for i in range(0, len(body), CHUNK)]
    return [f"hub {number} {i} {len(parts)} {part}" for i, part in enumerate(parts)]


class Assembler:
    """The Cardputer's half: joins parts back into messages. Used by the simulator."""

    def __init__(self) -> None:
        self._number, self._parts = "", []

    def add(self, line: str) -> dict[str, Any] | None:
        _, number, index, count, part = line.split()
        if int(index) == 0:
            self._number, self._parts = number, []
        if number != self._number or int(index) != len(self._parts):
            self._number, self._parts = "", []
            return None
        self._parts.append(part)
        if len(self._parts) < int(count):
            return None
        return json.loads(base64.b64decode("".join(self._parts)))
