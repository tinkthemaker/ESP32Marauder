"""Adafruit Mini PiTFT 1.3 inch (ST7789, 240x240) on SPI0, chip select CE0.

The commands follow the ST7789 datasheet and Adafruit's own driver. The panel has no
reset wire in use, so the soft-reset command is used. The panel geometry is tunable
through NEURAL_HUB_TFT_* environment variables (read once at import) so a panel can be
dialed in without editing code; the defaults are the values measured on this panel: the
visible window is the full 240 columns and memory rows 0..239 (the ST7789's memory is
240x320 and this panel shows its first 240 rows), with no row/column exchange and
display inversion on (the panel shows a negative image without it). A shifted
or cropped picture means the window (CASET/RASET) or rotation (MADCTL); washed-out
colours mean INVON; swapped red/blue means BGR. /etc/neural-hub/tft.env holds overrides.
"""

from __future__ import annotations

import os
import time
from typing import Any, Iterator


def _env_int(name: str, default: int) -> int:
    """An integer setting from NEURAL_HUB_TFT_<name>; accepts 0x.. hex."""
    raw = os.environ.get(f"NEURAL_HUB_TFT_{name}", "").strip()
    return int(raw, 0) if raw else default


WIDTH = _env_int("WIDTH", 240)
HEIGHT = _env_int("HEIGHT", 240)
DATA, BACKLIGHT = 25, 22  # GPIO numbers. The SPI driver handles chip select

SPI_HZ = _env_int("SPI_HZ", 8_000_000)
CHUNK = 4096  # spidev writes at most this many bytes at a time
MADCTL = _env_int("MADCTL", 0x00) | (0x08 if _env_int("BGR", 0) else 0)
INVON = _env_int("INVON", 1)
CASET_START = _env_int("CASET_START", 0)
CASET_END = _env_int("CASET_END", 239)
RASET_START = _env_int("RASET_START", 0)
RASET_END = _env_int("RASET_END", 239)

# The firmware's tactical amber 0xFD20 (RGB565) as RGB888; pack() round-trips it back
# to exactly 0xFD20. DARK is the near-black the amber sits on.
AMBER, DARK = "#ffa600", "#140d02"


def _addr(start: int, end: int) -> bytes:
    """A 16-bit start and end address, high byte first, for CASET and RASET."""
    return bytes((start >> 8, start & 0xFF, end >> 8, end & 0xFF))


# (command, values, seconds to wait after)
SETUP = (
    (0x01, b"", 0.15),                          # SWRESET
    (0x11, b"", 0.12),                          # SLPOUT
    (0x3A, b"\x55", 0),                         # COLMOD: 16 bits per pixel
    (0x36, bytes([MADCTL]), 0),                 # MADCTL: rotation/mirror/colour order
    (0x2A, _addr(CASET_START, CASET_END), 0),   # CASET: column window
    (0x2B, _addr(RASET_START, RASET_END), 0),   # RASET: row window
    (0x21 if INVON else 0x20, b"", 0),          # INVON / INVOFF
    (0x13, b"", 0),                             # NORON
    (0x29, b"", 0),                             # DISPON
)

# The TFT redraws instantly and keeps its picture in its own memory, so a changed page is
# drawn at once. An unchanged page is redrawn every minute only so the corner clock keeps
# ticking; there is no e-paper wear to spread out here.
REFRESH = {"same": 60.0, "same_title": 0.0, "new": 0.0}


def chunks(data: bytes, size: int = CHUNK) -> Iterator[bytes]:
    """Yield data in pieces spidev can take at once."""
    for start in range(0, len(data), size):
        yield data[start:start + size]


class Pins:
    """The real hardware. Imported late, so tests and previews need neither library."""

    def __init__(self) -> None:
        import lgpio
        import spidev

        self._lgpio = lgpio
        self._chip = lgpio.gpiochip_open(0)
        for pin, level in ((DATA, 0), (BACKLIGHT, 1)):
            lgpio.gpio_claim_output(self._chip, pin, level)
        self._spi = spidev.SpiDev()
        self._spi.open(0, 0)
        self._spi.max_speed_hz, self._spi.mode = SPI_HZ, 0

    def set(self, pin: int, level: int) -> None:
        self._lgpio.gpio_write(self._chip, pin, level)

    def write(self, data: bytes) -> None:
        for piece in chunks(data):
            self._spi.writebytes2(piece)

    def close(self) -> None:
        self._spi.close()
        self._lgpio.gpiochip_close(self._chip)


def pack(image: Any) -> bytes:
    """A Pillow image as RGB565, big-endian: the order the ST7789 wants on the wire.

    Packed by hand: Pillow's BGR;16 mode is little-endian on this Pi and deprecated for
    removal, and there is no numpy. Tens of thousands of pixels in a loop is fast enough
    for a status screen.
    """

    if image.size != (WIDTH, HEIGHT):
        raise ValueError(f"The image must be {WIDTH}x{HEIGHT}")
    out, index = bytearray(WIDTH * HEIGHT * 2), 0
    for r, g, b in image.convert("RGB").getdata():
        value = (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3
        out[index], out[index + 1] = value >> 8, value & 0xFF
        index += 2
    return bytes(out)


def _push(image: Any, pins: Any, sleep: Any) -> None:
    """Init the panel and push one RGB frame. The panel keeps it until the next."""
    for command, values, wait in SETUP:
        pins.set(DATA, 0)
        pins.write(bytes([command]))
        if values:
            pins.set(DATA, 1)
            pins.write(values)
        sleep(wait)
    pins.set(DATA, 0)
    pins.write(b"\x2c")  # RAMWR: the frame follows as data
    pins.set(DATA, 1)
    pins.write(pack(image))


def show_rgb(image: Any, pins: Any = None, sleep: Any = time.sleep) -> None:
    """Push an RGB image straight to the panel (used by the diagnostic test pattern)."""
    pins = pins or Pins()
    try:
        _push(image, pins, sleep)
    finally:
        pins.close()


def show(image: Any, pins: Any = None, sleep: Any = time.sleep) -> None:
    """Draw the 1-bit page in amber on dark and push the frame. The panel keeps it until the next."""
    from PIL import ImageOps

    coloured = ImageOps.colorize(image.convert("L"), black=AMBER, white=DARK)
    show_rgb(coloured, pins, sleep)


def backlight(on: bool, pins: Any = None) -> None:
    """The backlight is the panel's only real power draw; off when the screen is put away."""
    pins = pins or Pins()
    try:
        pins.set(BACKLIGHT, 1 if on else 0)
    finally:
        pins.close()
