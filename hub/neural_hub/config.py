"""Settings, from environment variables. On the Pi they come from /etc/neural-hub/settings.env."""

from __future__ import annotations

import os
from dataclasses import dataclass, field
from pathlib import Path


def _env(name: str, default: str) -> str:
    return os.environ.get(f"NEURAL_HUB_{name}", default)


DEFAULT_MODEL = {"claude": "claude-opus-5-6", "openrouter": "anthropic/claude-opus-5.6"}


@dataclass(frozen=True)
class Config:
    provider: str = field(default_factory=lambda: _env("PROVIDER", "claude").strip().lower())
    model: str = field(default_factory=lambda: _env("MODEL", "").strip())
    effort: str = field(default_factory=lambda: _env("EFFORT", "").strip())
    device: str = field(default_factory=lambda: _env("DEVICE", "auto"))
    database: str = field(default_factory=lambda: _env("DB", str(Path.home() / ".neural-hub" / "hub.db")))
    display: str = field(default_factory=lambda: _env("DISPLAY", "off").strip().lower() or "off")
    key_file: str = field(default_factory=lambda: _env("KEY_FILE", ""))

    def __post_init__(self) -> None:
        if self.provider not in DEFAULT_MODEL:
            raise ValueError(f"NEURAL_HUB_PROVIDER must be {' or '.join(DEFAULT_MODEL)}, not {self.provider!r}")
        if not self.model:
            object.__setattr__(self, "model", DEFAULT_MODEL[self.provider])
        if not self.effort and self.is_claude:  # Other models may not have this setting
            object.__setattr__(self, "effort", "medium")

    @property
    def openrouter(self) -> bool:
        return self.provider == "openrouter"

    @property
    def is_claude(self) -> bool:
        return not self.openrouter or self.model.lstrip("~").startswith("anthropic/")

    @property
    def ai(self) -> str:
        """What the Cardputer calls the model. Only Claude is presented as Claude."""
        return "Claude" if self.is_claude else "The AI"

    @property
    def service(self) -> str:
        return "OpenRouter" if self.openrouter else "Claude"

    @property
    def key_name(self) -> str:
        return "openrouter_api_key" if self.openrouter else "anthropic_api_key"

    def api_key(self) -> str | None:
        """For Claude, None lets its library look for its usual environment variables."""
        # systemd puts credentials in a folder that only this service can read
        folder = os.environ.get("CREDENTIALS_DIRECTORY", "")
        path = Path(self.key_file) if self.key_file else Path(folder) / self.key_name if folder else None
        key = path.read_text(encoding="utf-8").strip() if path and path.is_file() else ""
        return key or (os.environ.get("OPENROUTER_API_KEY") if self.openrouter else None) or None
