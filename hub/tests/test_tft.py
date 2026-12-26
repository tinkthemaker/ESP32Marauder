import unittest

from neural_hub import tft

try:
    from PIL import Image
except ImportError:
    Image = None


class FakePins:
    """Stands in for tft.Pins: records every pin level and every byte written."""

    def __init__(self):
        self.data, self.sent, self.levels, self.closed = 0, [], [], False

    def set(self, pin, level):
        self.levels.append((pin, level))
        if pin == tft.DATA:
            self.data = level

    def write(self, data):
        self.sent.append((self.data, bytes(data)))

    def close(self):
        self.closed = True


def commands(pins):
    """The command bytes, in order: every write made while D/C was low."""
    return [d[0] for is_data, d in pins.sent if not is_data]


def frame(pins):
    """The pixel bytes: every data write after the RAMWR command."""
    start = next(i for i, (is_data, d) in enumerate(pins.sent) if not is_data and d == b"\x2c")
    return b"".join(d for is_data, d in pins.sent[start + 1:] if is_data)


@unittest.skipUnless(Image, "Pillow isn't installed")
class PackTests(unittest.TestCase):
    def test_a_red_pixel_is_f800_big_endian(self):
        image = Image.new("RGB", (tft.WIDTH, tft.HEIGHT), (0, 0, 0))
        image.putpixel((3, 10), (255, 0, 0))
        data = tft.pack(image)
        self.assertEqual(len(data), tft.WIDTH * tft.HEIGHT * 2)
        at = 2 * (10 * tft.WIDTH + 3)
        self.assertEqual(data[at:at + 2], b"\xf8\x00")
        self.assertEqual(sum(b != 0 for b in data), 1)  # 0xF800: only the high byte is non-zero

    def test_the_size_is_checked(self):
        with self.assertRaises(ValueError):
            tft.pack(Image.new("RGB", (10, 10)))


@unittest.skipUnless(Image, "Pillow isn't installed")
class ShowTests(unittest.TestCase):
    def test_it_inits_then_writes_the_frame(self):
        pins = FakePins()
        tft.show(Image.new("1", (tft.WIDTH, tft.HEIGHT), 1), pins, lambda s: None)
        seen = commands(pins)
        self.assertEqual(seen[0], 0x01)   # SWRESET first
        self.assertIn(0x11, seen)          # SLPOUT
        self.assertEqual(seen[-1], 0x2C)   # RAMWR last; the frame follows as data
        self.assertEqual(len(frame(pins)), tft.WIDTH * tft.HEIGHT * 2)
        self.assertTrue(pins.closed)

    def test_paper_draws_dark_and_ink_draws_amber(self):
        # The page is 1-bit: 1 is paper, 0 is ink. show() colourises paper to DARK, ink to AMBER.
        # DARK #140d02 packs to 0x1060; AMBER #ffa600 packs to 0xFD20, the firmware's amber.
        for fill, expected in ((1, b"\x10\x60"), (0, b"\xfd\x20")):
            pins = FakePins()
            tft.show(Image.new("1", (tft.WIDTH, tft.HEIGHT), fill), pins, lambda s: None)
            self.assertEqual(frame(pins)[:2], expected)


class ChunksTests(unittest.TestCase):
    def test_pieces_fit_spidev_and_rejoin_exactly(self):
        data = bytes(range(256)) * 300  # 76,800 bytes, not a multiple of CHUNK
        pieces = list(tft.chunks(data))
        self.assertTrue(all(len(p) <= tft.CHUNK for p in pieces))
        self.assertEqual(b"".join(pieces), data)
        self.assertEqual(len(pieces[-1]), len(data) % tft.CHUNK)


class BacklightTests(unittest.TestCase):
    def test_the_backlight_follows_the_pin(self):
        pins = FakePins()
        tft.backlight(False, pins)
        tft.backlight(True, pins)
        self.assertEqual([level for pin, level in pins.levels if pin == tft.BACKLIGHT], [0, 1])
        self.assertTrue(pins.closed)


if __name__ == "__main__":
    unittest.main()
