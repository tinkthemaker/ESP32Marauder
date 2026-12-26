"""Adafruit Mini PiTFT 1.14 inch (ST7789, 240x135) on SPI0, chip select CE0.

The commands follow the ST7789 datasheet and Adafruit's own driver. The Mini PiTFT has
no reset wire, so the soft-reset command is used. Three knobs may need tuning on the
real panel: MADCTL (rotation), COL_START/ROW_START (the memory window) and INVON. A
shifted or cropped picture means the first two; washed-out colours mean the last.
"""

from __future__ import annotations

import time
from typing import Any, Iterator

WIDTH, HEIGHT = 240, 135  # Landscape. The panel itself is 135 wide and 240 tall
DATA, BACKLIGHT = 25, 22  # GPIO numbers. The SPI driver handles chip select
SPI_HZ = 8_000_000        # A conservative start; the panel takes far more on a short header
CHUNK = 4096              # spidev writes at most this many bytes at a time
COL_START, ROW_START = 40, 52  # Memory-window origin; typical for this panel in landscape

# The firmware's tactical amber 0xFD20 (RGB565) as RGB888; pack() round-trips it back
# to exactly 0xFD20. DARK is the near-black the amber sits on.
AMBER, DARK = "#ffa600", "#140d02"


def _addr(start: int, end: int) -> bytes:
    """A 16-bit start and end address, high byte first, for CASET and RASET."""
    return bytes((start >> 8, start & 0xFF, end >> 8, end & 0xFF))


# (command, values, seconds to wait after)
SETUP = (
    (0x01, b"", 0.15),                                   # SWRESET
    (0x11, b"", 0.12),                                   # SLPOUT
    (0x3A, b"\x55", 0),                                  # COLMOD: 16 bits per pixel
    (0x36, b"\x60", 0),                                  # MADCTL: row/column exchange, landscape
    (0x2A, _addr(COL_START, COL_START + WIDTH - 1), 0),  # CASET: the column window
    (0x2B, _addr(ROW_START, ROW_START + HEIGHT - 1), 0), # RASET: the row window
    (0x21, b"", 0),                                      # INVON: drop if colours look inverted
    (0x13, b"", 0),                                      # NORON
    (0x29, b"", 0),                                      # DISPON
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
    """A landscape Pillow image as RGB565, big-endian: the order the ST7789 wants on the wire.

    Packed by hand: Pillow's BGR;16 mode is little-endian on this Pi and deprecated for
    removal, and there is no numpy. 32k pixels in a loop is fast enough for a status screen.
    """

    if image.size != (WIDTH, HEIGHT):
        raise ValueError(f"The image must be {WIDTH}x{HEIGHT}")
    out, index = bytearray(WIDTH * HEIGHT * 2), 0
    for r, g, b in image.convert("RGB").getdata():
        value = (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3
        out[index], out[index + 1] = value >> 8, value & 0xFF
        index += 2
    return bytes(out)


def show(image: Any, pins: Any = None, sleep: Any = time.sleep) -> None:
    """Draw the 1-bit page in amber on dark and push the frame. The panel keeps it until the next."""

    from PIL import ImageOps

    pins = pins or Pins()
    try:
        coloured = ImageOps.colorize(image.convert("L"), black=AMBER, white=DARK)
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
        pins.write(pack(coloured))
    finally:
        pins.close()


def backlight(on: bool, pins: Any = None) -> None:
    """The backlight is the panel's only real power draw; off when the screen is put away."""

    pins = pins or Pins()
    try:
        pins.set(BACKLIGHT, 1 if on else 0)
    finally:
        pins.close()
