"""Waveshare 2.13 inch e-Paper HAT, V2 (the version is on the back of the board).

The commands and the waveform table follow Waveshare's own driver, epd2in13_V2.py V4.0,
which its authors allow anyone to reuse. Only the full refresh is used: the quick one
leaves ghosts and needs regular full refreshes anyway.
"""

from __future__ import annotations

import time
from typing import Any

WIDTH, HEIGHT = 250, 122  # Held sideways. The panel itself is 122 wide and 250 tall
ROW_BYTES = 16
RESET, DATA, BUSY, POWER = 17, 25, 24, 18  # GPIO numbers. The SPI driver handles chip select
BUSY_LIMIT_S = 15.0

WAVEFORM = bytes((
    0x80, 0x60, 0x40, 0x00, 0x00, 0x00, 0x00, 0x10, 0x60, 0x20, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x60, 0x40, 0x00, 0x00, 0x00, 0x00, 0x10, 0x60, 0x20, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x03, 0x03, 0x00, 0x00, 0x02, 0x09, 0x09, 0x00, 0x00, 0x02, 0x03, 0x03, 0x00, 0x00, 0x02,
)) + bytes(20)

SETUP = (
    (0x74, b"\x54"), (0x7E, b"\x3b"),  # Analog and digital blocks
    (0x01, b"\xf9\x00\x00"), (0x11, b"\x01"),  # 250 lines, bottom to top
    (0x44, b"\x00\x0f"), (0x45, b"\xf9\x00\x00\x00"),  # Memory window
    (0x3C, b"\x03"), (0x2C, b"\x55"),  # Border, common voltage
    (0x03, b"\x15"), (0x04, b"\x41\xa8\x32"),  # Drive voltages
    (0x3A, b"\x30"), (0x3B, b"\x0a"),  # Timing
    (0x32, WAVEFORM),
    (0x4E, b"\x00"), (0x4F, b"\xf9\x00"),  # Start position
)


class Pins:
    """The real hardware. Imported late, so tests and previews need neither library."""

    def __init__(self) -> None:
        import lgpio
        import spidev

        self._lgpio = lgpio
        self._chip = lgpio.gpiochip_open(0)
        for pin, level in ((RESET, 1), (DATA, 0), (POWER, 1)):
            lgpio.gpio_claim_output(self._chip, pin, level)
        lgpio.gpio_claim_input(self._chip, BUSY)
        self._spi = spidev.SpiDev()
        self._spi.open(0, 0)
        self._spi.max_speed_hz, self._spi.mode = 4_000_000, 0

    def set(self, pin: int, level: int) -> None:
        self._lgpio.gpio_write(self._chip, pin, level)

    def busy(self) -> bool:
        return self._lgpio.gpio_read(self._chip, BUSY) == 1

    def write(self, data: bytes) -> None:
        self._spi.writebytes2(data)

    def close(self) -> None:
        self._spi.close()
        self._lgpio.gpiochip_close(self._chip)


def pack(image: Any) -> bytes:
    """A sideways Pillow image as the panel's memory: one bit per dot, 1 is white."""
    from PIL import Image

    if image.size != (WIDTH, HEIGHT):
        raise ValueError(f"The image must be {WIDTH}x{HEIGHT}")
    upright = Image.new("1", (ROW_BYTES * 8, WIDTH), 1)
    upright.paste(image.convert("1").transpose(Image.Transpose.TRANSPOSE), (0, 0))
    return upright.tobytes()


def show(image: Any, pins: Any = None, sleep: Any = time.sleep) -> None:
    """Wake the panel, draw, and put it back into deep sleep. It keeps the picture without power."""
    data = pack(image)
    pins = pins or Pins()

    def ready() -> None:
        for _ in range(int(BUSY_LIMIT_S / 0.05)):
            if not pins.busy():
                return
            sleep(0.05)
        raise RuntimeError("The e-paper screen doesn't answer. Is it a 2.13 inch V2, and fully seated?")

    def send(command: int, values: bytes = b"") -> None:
        pins.set(DATA, 0)
        pins.write(bytes([command]))
        if values:
            pins.set(DATA, 1)
            pins.write(values)

    try:
        pins.set(POWER, 1)
        for level, wait in ((1, 0.2), (0, 0.005), (1, 0.2)):
            pins.set(RESET, level)
            sleep(wait)
        ready()
        send(0x12)  # Soft reset
        sleep(0.01)
        ready()
        for command, values in SETUP:
            send(command, values)
        ready()
        send(0x24, data)
        send(0x22, b"\xc7")
        send(0x20)  # Refresh, about 2 seconds
        sleep(0.1)
        ready()
        send(0x10, b"\x03")  # Deep sleep: Waveshare warns against leaving the panel on
        sleep(2)
    finally:
        pins.close()
