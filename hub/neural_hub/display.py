"""The optional status screen: an Adafruit Mini PiTFT 1.3 inch (ST7789, 240x240). A separate service, so the hub runs the same without it.

  python3 -m neural_hub.display                      follow the hub
  python3 -m neural_hub.display --final poweroff     last picture, once the disk is safe
  python3 -m neural_hub.display --clear              blank, backlight off, before the screen is put away
  python3 -m neural_hub.display --preview FILE.png   draw to a file (reads the hub's status)

It uses the system's Python: Raspberry Pi OS builds its screen libraries for the Pi Zero.
"""

from __future__ import annotations

import argparse
import json
import logging
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable

from .tft import HEIGHT, WIDTH, REFRESH, backlight, show

log = logging.getLogger("neural_hub.display")
STATUS = Path("/run/neural-hub/status.json")
STALE_S = 180  # The hub rewrites its file every minute
STARTING_S = 180  # A Pi Zero needs a while to load the hub
POLL_S = 2.0
FINAL_HOLD_S = 5.0  # A TFT loses its picture when power goes; hold the last page a moment
# The TFT redraws instantly and keeps its picture in its own memory, so a changed page is
# drawn at the next poll. An unchanged page is redrawn only often enough for the corner
# clock to keep ticking. The waits come from the panel module.
SAME_PAGE_S, SAME_TITLE_S, NEW_PAGE_S = REFRESH["same"], REFRESH["same_title"], REFRESH["new"]
FONTS = Path("/usr/share/fonts/truetype/dejavu")


@dataclass(frozen=True)
class Page:
    title: str
    lines: tuple[str, ...] = ()
    stamp: bool = True  # Say when this page was drawn


STARTING = Page("Starting", ("The hub is loading.", "This takes a minute or two."))
NO_HUB = Page("Hub stopped", ("It isn't running on this Pi.", "Look at: systemctl status", "neural-hub"))
SAFE = Page("Safe to unplug", ("The Pi is off.", "Plug it in to start again."), stamp=False)
RESTARTING = Page("Restarting", ("Leave the power connected.",), stamp=False)
NOT_YET = Page("Almost off", ("Wait until the Pi's green", "light has stopped blinking,", "then unplug it."), stamp=False)


def plural(count: int, word: str) -> str:
    return f"{count} {word}{'' if count == 1 else 's'}"


def results(check: dict[str, Any]) -> str:
    ranked = check["ranked"]
    if ranked is None:
        return f"{plural(check['devices'], 'device')}, {plural(check['open_ports'], 'open port')}"
    fix, look = ranked["fix_first"] + ranked["fix_soon"], ranked["check"]
    return f"{fix} to fix, {look} to look at"


def page(status: dict[str, Any] | None, starting: bool = False) -> Page:
    if status is None:
        return STARTING if starting else NO_HUB
    network = status["network"]
    if status["phase"] == "approval":
        return Page("Needs your OK", ("Read the request on the", "Cardputer. It lapses after", "2 minutes."))
    if status["phase"] == "checking":
        return Page("Checking", (network, status["step"], "X on the Cardputer stops it."))
    if not network:
        return Page("No Wi-Fi", ("The Pi isn't on a network.", *cardputer(status)))
    if status["permission"] == "":
        allowed = "No permission to check it"
    elif status["permission"] == "mine":
        allowed = "Your network"
    else:
        allowed = time.strftime("Allowed until %b %d, %H:%M", time.localtime(status["ends"]))
    lines = [network, allowed]
    check = status["check"]
    if check:
        lines.append(time.strftime("%b %d", time.localtime(check["at"]))
                     + ("" if check["complete"] else " (partial)") + f": {results(check)}")
    elif status["permission"]:
        lines.append("Not checked yet")
    if status["waiting"]:
        lines.append(f"{plural(status['waiting'], 'report')} waiting for internet")
    return Page("Ready", (*lines, *cardputer(status))[:4])


def cardputer(status: dict[str, Any]) -> tuple[str, ...]:
    return () if status["cardputer"] else ("Cardputer isn't connected",)


def draw(content: Page, now: float) -> Any:
    from PIL import Image, ImageDraw, ImageFont

    image = Image.new("1", (WIDTH, HEIGHT), 1)
    canvas = ImageDraw.Draw(image)
    canvas.fontmode = "1"  # No grey edges: the page is 1-bit; tft.show colourises it
    title = ImageFont.truetype(str(FONTS / "DejaVuSans-Bold.ttf"), 22)
    body = ImageFont.truetype(str(FONTS / "DejaVuSans.ttf"), 15)
    small = ImageFont.truetype(str(FONTS / "DejaVuSans.ttf"), 11)

    def fit(text: str, font: Any, width: int) -> str:
        if font.getlength(text) <= width:
            return text
        while text and font.getlength(text + "...") > width:
            text = text[:-1]
        return text.rstrip() + "..."

    canvas.rectangle((0, 0, WIDTH, 31), fill=0)
    stamp = time.strftime("%H:%M", time.localtime(now)) if content.stamp else ""
    canvas.text((6, 16), content.title, font=title, fill=1, anchor="lm")
    canvas.text((WIDTH - 6, 16), stamp, font=small, fill=1, anchor="rm")
    for row, line in enumerate(content.lines[:4]):
        canvas.text((6, 38 + row * 20), fit(line, body, WIDTH - 12), font=body, fill=0)
    return image


class Screen:
    """Decides when a change is worth a refresh."""

    def __init__(self, read: Callable[[], dict[str, Any] | None], put: Callable[[Any], None] = show,
                 clock: Callable[[], float] = time.monotonic) -> None:
        self._read, self._put, self._clock = read, put, clock
        self._started = clock()
        self._shown: Page | None = None
        self._at = float("-inf")
        self._seen_hub = False

    def step(self) -> bool:
        """Returns whether it refreshed."""
        now, status = self._clock(), self._read()
        self._seen_hub = self._seen_hub or status is not None
        new = page(status, not self._seen_hub and now - self._started < STARTING_S)
        same_state = self._shown is not None and new.title == self._shown.title
        wait = SAME_PAGE_S if new == self._shown else SAME_TITLE_S if same_state else NEW_PAGE_S
        if now - self._at < wait:
            return False
        self._put(draw(new, time.time()))
        self._shown, self._at = new, self._clock()
        return True


def read_status(path: Path = STATUS) -> dict[str, Any] | None:
    try:
        if time.time() - path.stat().st_mtime > STALE_S:
            return None
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None


def disk_is_safe(mounts: str) -> bool:
    """Whether every file system on a disk is read-only by now."""
    rows = [line.split() for line in mounts.splitlines()]
    return not any(r[0].startswith("/dev/") and "rw" in r[3].split(",") for r in rows if len(r) > 3)


def final(action: str, mounts: str) -> Page:
    if action not in ("poweroff", "halt"):
        return RESTARTING
    return SAFE if disk_is_safe(mounts) else NOT_YET


def main() -> None:
    parser = argparse.ArgumentParser(prog="neural_hub.display")
    parser.add_argument("--final", metavar="ACTION", help="draw the last picture for poweroff, halt or reboot")
    parser.add_argument("--clear", action="store_true", help="blank the screen and switch the backlight off")
    parser.add_argument("--preview", metavar="FILE", help="draw to a picture file")
    options = parser.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")
    if options.clear:
        from PIL import Image
        show(Image.new("1", (WIDTH, HEIGHT), 1))
        backlight(False)
    elif options.final:
        show(draw(final(options.final, Path("/proc/mounts").read_text(encoding="utf-8")), time.time()))
        # A TFT loses its picture the moment power goes, unlike an e-paper. Hold the last
        # page so it can still be read while the Pi finishes powering off.
        time.sleep(FINAL_HOLD_S)
    elif options.preview:
        draw(page(read_status()), time.time()).save(options.preview)
    else:
        screen = Screen(read_status)
        while True:
            screen.step()
            time.sleep(POLL_S)


if __name__ == "__main__":
    main()
