"""Settings, from environment variables that the systemd unit can set."""

from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path


def _env(name: str, default: str) -> str:
    return os.environ.get(f"NEURAL_HUB_{name}", default)


@dataclass(frozen=True)
class Config:
    model: str = field(default_factory=lambda: _env("MODEL", "claude-opus-5-6"))
    effort: str = field(default_factory=lambda: _env("EFFORT", "medium"))
    device: str = field(default_factory=lambda: _env("DEVICE", "auto"))
    database: str = field(default_factory=lambda: _env("DB", str(Path.home() / ".neural-hub" / "hub.db")))
    key_file: str = field(default_factory=lambda: _env("KEY_FILE", ""))

    def api_key(self) -> str | None:
        """None lets the Claude library look for its usual environment variables."""
        # systemd puts credentials in a folder that only this service can read
        folder = os.environ.get("CREDENTIALS_DIRECTORY", "")
        path = Path(self.key_file) if self.key_file else Path(folder) / "anthropic_api_key" if folder else None
        return (path.read_text(encoding="utf-8").strip() or None) if path and path.is_file() else None
