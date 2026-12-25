"""The USB cable to the Cardputer.

One thread reads every line, so a question typed while a command waits for its
reply isn't lost.
"""

from __future__ import annotations

import glob
import os
import queue
import select
import termios
import threading
import time
import tty
from typing import Any, Callable

from .protocol import FRAME_LIMIT, encode, parse_line

RETRY_S = 2.0
LINE_LIMIT = 256_000  # A full device list is one long line

# Nothing else is ever sent, whatever the caller asks for
ALLOWED = frozenset({"ping", "status", "alerts", "list", "profile", "stopscan", "watchlist", "clock", "hub"})


class LinkDown(Exception):
    pass


class Link:
    def __init__(self, device: str = "auto", on_message: Callable[[dict[str, Any]], None] = lambda message: None,
                 on_connect: Callable[[], None] = lambda: None) -> None:
        self.device, self.on_message, self.on_connect = device, on_message, on_connect
        self._fd: int | None = None
        self._command = threading.Lock()  # One command waits for its reply at a time
        self._waiting: tuple[str, queue.Queue] | None = None
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._read_forever, name="link", daemon=True)
        self._number = 0

    @property
    def connected(self) -> bool:
        return self._fd is not None

    def start(self) -> None:
        self._thread.start()

    def close(self) -> None:
        self._stop.set()
        if self._thread.is_alive() and self._thread is not threading.current_thread():
            self._thread.join(3)

    # Sending

    def request(self, command: str, timeout: float = 5.0) -> dict[str, Any]:
        """Send one command and return its framed reply."""
        name = self._checked(command)
        with self._command:
            fd = self._fd
            if fd is None:
                raise LinkDown("The Cardputer isn't connected")
            replies: queue.Queue = queue.Queue()
            self._waiting = (name, replies)
            try:
                self._write(fd, command.encode("ascii", "replace") + b"\r\n")
                reply = replies.get(timeout=timeout)
            except queue.Empty:
                raise LinkDown(f"The Cardputer didn't answer '{name}'") from None
            except OSError as exc:
                raise LinkDown("The cable was unplugged") from exc
            finally:
                self._waiting = None
        if reply is None:
            raise LinkDown("The cable was unplugged")
        return reply

    def tell(self, command: str) -> None:
        """Send a command that has no framed reply, such as stopscan."""
        self._checked(command)
        with self._command:
            if self._fd is None:
                raise LinkDown("The Cardputer isn't connected")
            try:
                self._write(self._fd, command.encode("ascii") + b"\r\n")
            except OSError as exc:
                raise LinkDown("The cable was unplugged") from exc

    @staticmethod
    def _checked(command: str) -> str:
        name = command.split(" ", 1)[0]
        if name not in ALLOWED:
            raise ValueError(f"The hub never sends '{name}'")
        if any(c in command for c in "\r\n\0") or len(command) + 2 > FRAME_LIMIT:
            raise ValueError("Command is too long or has a line break")
        return name

    @staticmethod
    def _write(fd: int, data: bytes) -> None:
        deadline = time.monotonic() + 3
        while data:
            if not select.select([], [fd], [], 0.5)[1]:
                if time.monotonic() > deadline:
                    raise OSError("write timed out")
                continue
            data = data[os.write(fd, data):]

    def send(self, message: dict[str, Any]) -> None:
        """Send a hub message. Each part is acknowledged, so the small buffer never overflows."""
        self._number = self._number % 999 + 1
        for line in encode(message, self._number):
            reply = self.request(line, timeout=3)
            if reply.get("status") != "success":
                raise LinkDown("This Cardputer firmware has no Ask screen yet")

    # Reading

    def _find(self) -> str:
        if self.device != "auto":
            return self.device
        return next(iter(sorted(glob.glob("/dev/ttyACM*"))), "")

    def _open(self) -> int | None:
        path = self._find()
        if not path:
            return None
        try:
            fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        except OSError:
            return None
        try:
            tty.setraw(fd)
            settings = termios.tcgetattr(fd)
            settings[2] |= termios.CLOCAL | termios.CREAD
            settings[2] &= ~termios.HUPCL  # Closing the port must not restart the Cardputer
            settings[4] = settings[5] = termios.B115200
            termios.tcsetattr(fd, termios.TCSANOW, settings)
        except termios.error:
            os.close(fd)
            return None
        return fd

    def _read_forever(self) -> None:
        while not self._stop.is_set():
            fd = self._open()
            if fd is None:
                self._stop.wait(RETRY_S)
                continue
            self._fd = fd
            # The greeting sends commands and waits, so it can't run on this thread
            threading.Thread(target=self.on_connect, name="greeting", daemon=True).start()
            try:
                self._read(fd)
            except OSError:
                pass
            self._fd = None
            waiting = self._waiting
            if waiting:
                waiting[1].put(None)
            os.close(fd)
            self._stop.wait(RETRY_S if not self._stop.is_set() else 0)

    def _read(self, fd: int) -> None:
        pending = b""
        while not self._stop.is_set():
            if not select.select([fd], [], [], 0.2)[0]:
                continue
            data = os.read(fd, 8192)
            if not data:
                raise OSError("unplugged")
            *lines, pending = (pending + data).split(b"\n")
            if len(pending) > LINE_LIMIT:
                pending = b""
            for line in lines:
                self._handle(line.decode("utf-8", "replace"))

    def _handle(self, line: str) -> None:
        frame = parse_line(line)
        if frame is None:
            return
        if frame.get("event") == "hub":
            self.on_message(frame)
            return
        waiting = self._waiting
        if waiting and frame.get("command") == waiting[0] and frame.get("status") in ("success", "error"):
            waiting[1].put(frame)
