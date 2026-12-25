#!/usr/bin/env python3
"""maractl - host-side client for NEURAL MARAUDER (Cardputer USB serial CLI).

Opens the USB-CDC port with DTR/RTS held low to avoid resetting the ESP32-S3
when already booted, probes liveness with `ping`, and falls back to waiting for
boot only if needed. Supports both human CLI use and persistent library calls
from marauder_mcp.py.
"""

from __future__ import annotations

import argparse
import base64
import json
import os
import re
import sys
import threading
import time
import zlib
from pathlib import Path
from typing import Any

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None  # Allows unit tests to import frame helpers without pyserial

FRAME = "@MARAUDER:"
DATA_PREFIX = "@MARAUDER:DATA:"
END_PREFIX = "@MARAUDER:END:"
DATA_CHUNK = 192  # must match device-side sdwrite decode limit
ESPRESSIF_USB_VID = 0x303A
QUIET_S = 0.35  # Silence that marks the end of a reply
MAX_OVERRUN_S = 10.0  # How long a reply still being printed may outlast its wait
CAPTURE_EXTS = (".pcap", ".jsonl", ".rlog")


class DeviceError(RuntimeError):
    """The device answered with an error frame."""


def find_port() -> str:
    """Return the only connected ESP32-S3 USB port."""
    if serial is None:
        raise RuntimeError("pyserial required: uv run --with pyserial tools/maractl.py ...")
    ports = [p.device for p in list_ports.comports() if p.vid == ESPRESSIF_USB_VID]
    if len(ports) == 1:
        return ports[0]
    if not ports:
        raise RuntimeError("No Cardputer found on USB. Plug it in with a data cable and switch it on.")
    raise RuntimeError(f"Several ESP32 boards found ({', '.join(ports)}); choose one with --port")


def is_capture(path: str) -> bool:
    return path.lower().endswith(CAPTURE_EXTS) or path.endswith("/session.json")


def parse_frame_line(line: str) -> dict[str, Any] | None:
    """Parse a single `@MARAUDER:{...}` JSON line, returning None for DATA/plain lines."""
    s = line.strip()
    if not s.startswith(FRAME) or s.startswith(DATA_PREFIX) or s.startswith(END_PREFIX):
        return None
    payload = s[len(FRAME) :]
    try:
        obj = json.loads(payload)
        return obj if isinstance(obj, dict) else None
    except json.JSONDecodeError:
        return None


def _open_serial_no_reset(port: str, baud: int) -> Any:
    if serial is None:
        raise RuntimeError("pyserial required: uv run --with pyserial tools/maractl.py ...")
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.2
    ser.write_timeout = 10
    ser.dsrdtr = False
    ser.rtscts = False
    ser.dtr = False
    ser.rts = False
    try:
        ser.open()
    except serial.SerialException as exc:
        # pyserial wraps the system error, so only its text says why it failed
        if any(reason in str(exc) for reason in ("PermissionError", "Access is denied", "Resource busy")):
            raise DeviceError(
                f"{port} is in use or not permitted. Close any other program using the Cardputer "
                "(serial monitor, maractl, another agent), then try again. The Cardputer doesn't need unplugging, "
                "and a running patrol carries on."
            ) from exc
        raise
    # Keep lines deasserted after open
    try:
        ser.dtr = False
        ser.rts = False
    except Exception:
        pass
    return ser


class Marauder:
    def __init__(self, port: str, boot_wait: float = 8.0, baud: int = 115200):
        self.port = port = find_port() if port == "auto" else port
        self.baud = baud
        self.boot_wait = boot_wait
        self._lock = threading.RLock()
        self.ser = _open_serial_no_reset(port, baud)
        self._ensure_ready()

    def _ensure_ready(self) -> None:
        """Probe immediately with ping; only wait for boot if device was resetting."""
        time.sleep(0.08)
        self.ser.reset_input_buffer()
        if self._probe_ping(timeout=1.0):
            return

        # Device may have reset on USB connect; poll ping until boot_wait expires.
        deadline = time.time() + self.boot_wait
        while time.time() < deadline:
            if self._probe_ping(timeout=0.8):
                return
            time.sleep(0.35)
        self.ser.reset_input_buffer()

    def _probe_ping(self, timeout: float = 1.0) -> bool:
        try:
            self.ser.reset_input_buffer()
            self.ser.write(b"ping\r\n")
            buf = b""
            deadline = time.time() + timeout
            while time.time() < deadline:
                chunk = self.ser.read(4096)
                if chunk:
                    buf += chunk
                    for raw_line in buf.splitlines():
                        line = raw_line.decode("utf-8", "replace")
                        frame = parse_frame_line(line)
                        if frame and frame.get("command") == "ping" and frame.get("status") == "success":
                            return True
        except Exception:
            return False
        return False

    def send(self, cmd: str) -> None:
        # One call sends one command. A line break inside an argument would run a second.
        if any(ord(c) < 32 for c in cmd):
            raise ValueError("Commands cannot contain line breaks or control characters")
        with self._lock:
            self.ser.reset_input_buffer()
            self.ser.write(cmd.encode("utf-8") + b"\r\n")

    def command(self, cmd: str, wait: float = 2.0, full: bool = False) -> str:
        """Send a command and return what it printed.

        Returns once the device goes quiet, or after wait seconds if it prints nothing.
        With full, always listens for exactly wait seconds.
        """
        with self._lock:
            self.send(cmd)
            start = time.monotonic()
            end = start + wait
            limit = end if full else end + MAX_OVERRUN_S  # A running scan may never go quiet
            out = b""
            while time.monotonic() < min(end, limit):
                chunk = self.ser.read(8192)
                if chunk:
                    out += chunk
                    if not full:
                        end = time.monotonic() + QUIET_S
            return out.decode("utf-8", "replace")

    def run_json_cmd(self, cmd: str, expected_command: str | None = None, timeout: float = 5.0) -> dict[str, Any]:
        """Send a structured `@MARAUDER:` command and parse its terminal JSON response."""
        with self._lock:
            self.send(cmd)
            buf = b""
            deadline = time.time() + timeout
            while time.time() < deadline:
                chunk = self.ser.read(8192)
                if not chunk:
                    continue
                buf += chunk
                while b"\n" in buf:
                    raw_line, buf = buf.split(b"\n", 1)
                    line = raw_line.decode("utf-8", "replace").strip()
                    frame = parse_frame_line(line)
                    if not frame:
                        continue
                    if "event" in frame and "command" not in frame:
                        continue
                    if expected_command and frame.get("command") != expected_command:
                        continue
                    if frame.get("status") in ("success", "error"):
                        return frame
            raise TimeoutError(f"Timed out waiting for JSON frame from '{cmd}'")

    def ping(self) -> dict[str, Any]:
        return self.run_json_cmd("ping", expected_command="ping", timeout=2.5)

    def status(self) -> dict[str, Any]:
        return self.run_json_cmd("status", expected_command="status", timeout=4.0)

    def set_clock(self) -> dict[str, Any]:
        return self.run_json_cmd(f"clock {int(time.time())}", expected_command="clock", timeout=1.5)

    def ls_json(self, path: str = "/") -> dict[str, Any]:
        return self.run_json_cmd(f"ls {path} --json", expected_command="ls", timeout=15.0)

    def list_json(self, kind: str) -> dict[str, Any]:
        flag_map = {
            "ap": "-a", "aps": "-a",
            "sta": "-c", "stations": "-c",
            "ble": "-b",
            "probe": "-p", "probes": "-p",
            "airtag": "-t", "airtags": "-t",
            "flipper": "-f", "flippers": "-f",
        }
        flag = flag_map.get(kind.lower(), kind)
        return self.run_json_cmd(f"list {flag} --json", expected_command="list", timeout=6.0)

    def frames(self, timeout: float):
        """Yield decoded lines until an sdstream/sdwrite terminal frame."""
        buf = b""
        deadline = time.time() + timeout
        while time.time() < deadline:
            chunk = self.ser.read(8192)
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace").strip()
                if not text:
                    continue
                deadline = time.time() + timeout
                yield text
                if '"status":"success"' in text or '"status":"error"' in text:
                    return

    def download(self, remote: str, local: str | Path) -> dict[str, Any]:
        with self._lock:
            self.send(f"sdstream {remote}")
            payload = bytearray()
            for line in self.frames(timeout=60):
                if line.startswith(DATA_PREFIX):
                    payload += base64.b64decode(line[len(DATA_PREFIX) :])
                elif line.startswith(FRAME):
                    frame = parse_frame_line(line)
                    if not frame:
                        continue
                    status = frame.get("status")
                    if status == "success":
                        crc = int(frame["crc32"], 16)
                        if crc != (zlib.crc32(payload) & 0xFFFFFFFF):
                            raise RuntimeError("CRC mismatch on download")
                        local_path = Path(local)
                        local_path.parent.mkdir(parents=True, exist_ok=True)
                        local_path.write_bytes(payload)
                        return {"remote": remote, "local": str(local_path), "bytes": len(payload), "crc32": frame["crc32"]}
                    if status == "error":
                        raise RuntimeError(f"sdstream failed: {frame.get('code')}")
            raise TimeoutError("sdstream timed out")

    def upload(self, local: str | Path, remote: str) -> dict[str, Any]:
        with self._lock:
            payload = Path(local).read_bytes()
            self.send(f"sdwrite {remote}")
            for line in self.frames(timeout=15):
                frame = parse_frame_line(line)
                if not frame:
                    continue
                if frame.get("status") == "begin":
                    break
                if frame.get("status") == "error":
                    raise RuntimeError(f"sdwrite failed: {frame.get('code')}")
            else:
                raise TimeoutError("no begin frame from sdwrite")

            for off in range(0, len(payload), DATA_CHUNK):
                chunk = base64.b64encode(payload[off : off + DATA_CHUNK])
                self.ser.write(DATA_PREFIX.encode() + chunk + b"\r\n")
                time.sleep(0.02)
            crc = zlib.crc32(payload) & 0xFFFFFFFF
            self.ser.write(f"{END_PREFIX}{crc:08x}\r\n".encode())

            for line in self.frames(timeout=20):
                frame = parse_frame_line(line)
                if not frame:
                    continue
                if frame.get("status") == "success":
                    return {"local": str(local), "remote": remote, "bytes": frame["bytes"], "crc32": frame["crc32"]}
                if frame.get("status") == "error":
                    raise RuntimeError(f"sdwrite failed: {frame.get('code')}")
            raise TimeoutError("sdwrite timed out")

    def sniff(self, mode: str, seconds: float) -> None:
        with self._lock:
            self.send(mode)
            print(f"[{mode}] capturing - Ctrl+C to stop", file=sys.stderr)
            end = time.time() + seconds if seconds else None
            try:
                while end is None or time.time() < end:
                    chunk = self.ser.read(8192)
                    if chunk:
                        sys.stdout.write(chunk.decode("utf-8", "replace"))
                        sys.stdout.flush()
            except KeyboardInterrupt:
                pass
            self.send("stopscan")
            time.sleep(1.2)
            tail = self.ser.read(self.ser.in_waiting or 1)
            if tail:
                sys.stdout.write(tail.decode("utf-8", "replace"))

    def sync(self, local_dir: str | Path, prune: bool = False, max_seconds: float | None = None) -> dict[str, Any]:
        """Pull new captures (.pcap, .jsonl, .rlog, session.json) from SD.

        With max_seconds, stops starting new downloads after that long and reports
        how many files remain; call again to continue.
        """
        deadline = time.time() + max_seconds if max_seconds else None
        pending = 0
        out_root = Path(local_dir)
        out_root.mkdir(parents=True, exist_ok=True)
        downloaded: list[dict[str, Any]] = []
        skipped: list[str] = []

        with self._lock:
            queue = ["/"]
            visited = set()
            while queue:
                cur_dir = queue.pop(0)
                if cur_dir in visited:
                    continue
                visited.add(cur_dir)
                res = self.ls_json(cur_dir)
                if res.get("status") != "success":
                    if cur_dir == "/" or res.get("code") == "BUSY":
                        raise DeviceError(f"Cannot read the SD card: {res.get('code')}"
                                          + (" (a scan is running; stop it first)" if res.get("code") == "BUSY" else ""))
                    continue
                for entry in res.get("entries", []):
                    epath = entry.get("path", "")
                    if not epath:
                        continue
                    if entry.get("dir"):
                        if epath not in ("/spiffs", "/System Volume Information"):
                            queue.append(epath)
                        continue
                    if not is_capture(epath):
                        continue
                    rel = epath.lstrip("/")
                    dest = out_root / rel
                    rsize = int(entry.get("size", 0))
                    if dest.exists() and dest.stat().st_size == rsize:
                        skipped.append(epath)
                        continue
                    if deadline and time.time() > deadline:
                        pending += 1
                        continue
                    dl = self.download(epath, dest)
                    downloaded.append(dl)
                    if prune:
                        self.run_json_cmd(f"rm {epath}", expected_command="rm", timeout=4.0)

        return {"local_dir": str(out_root), "downloaded": downloaded, "skipped": skipped, "remaining": pending}

    def close(self) -> None:
        with self._lock:
            if self.ser and self.ser.is_open:
                self.ser.close()


def _devpath(p: str) -> str:
    if re.match(r"^[A-Za-z]:[/\\]", p):
        sys.stderr.write(
            f"note: '{p}' looks Windows-mangled; did you mean '//{p.split(':', 1)[1].lstrip('/')}' or a relative path?\n"
        )
    return p if p.startswith("/") else "/" + p


def main() -> None:
    ap = argparse.ArgumentParser(prog="maractl", description=__doc__.splitlines()[0])
    ap.add_argument("--port", default=None)
    ap.add_argument("--boot-wait", type=float, default=8.0)
    sub = ap.add_subparsers(dest="sub", required=True)

    p = sub.add_parser("cmd"); p.add_argument("command"); p.add_argument("-w", "--wait", type=float, default=2.0)
    sub.add_parser("ping")
    sub.add_parser("status")
    sub.add_parser("alerts")
    p = sub.add_parser("say"); p.add_argument("text", nargs="+")
    p = sub.add_parser("ls"); p.add_argument("path", nargs="?", default="/"); p.add_argument("--json", action="store_true")
    p = sub.add_parser("list"); p.add_argument("kind", choices=["ap", "sta", "ble", "probe", "airtag", "flipper"]); p.add_argument("--json", action="store_true")
    p = sub.add_parser("stat"); p.add_argument("path")
    p = sub.add_parser("md5"); p.add_argument("path")
    p = sub.add_parser("rm"); p.add_argument("path")
    p = sub.add_parser("download"); p.add_argument("remote"); p.add_argument("local", nargs="?")
    p = sub.add_parser("upload"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("sniff"); p.add_argument("mode", nargs="?", default="sniffprobe"); p.add_argument("-t", "--seconds", type=float, default=0)
    p = sub.add_parser("autorun"); p.add_argument("action", nargs="?", default="get"); p.add_argument("value", nargs="*")
    p = sub.add_parser("profile"); p.add_argument("action", nargs="?", default="list"); p.add_argument("name", nargs="?")
    p = sub.add_parser("mission"); p.add_argument("action", nargs="?", default="status"); p.add_argument("spec", nargs="?"); p.add_argument("--loop", action="store_true")
    p = sub.add_parser("watchlist"); p.add_argument("action", nargs="?", default="list"); p.add_argument("args", nargs="*")
    p = sub.add_parser("blelog"); p.add_argument("action", nargs="?", default="status")
    p = sub.add_parser("stream"); p.add_argument("action", nargs="?", default="status")
    p = sub.add_parser("audio"); p.add_argument("action", nargs="?", default="status")
    p = sub.add_parser("ir"); p.add_argument("args", nargs="+")
    p = sub.add_parser("hud"); p.add_argument("action", nargs="?", default="toggle")
    p = sub.add_parser("sync"); p.add_argument("local_dir", nargs="?", default="captures"); p.add_argument("--prune", action="store_true"); p.add_argument("--ingest", nargs="?", const="captures/neural_marauder.db", default=None)
    sub.add_parser("protocolinfo")
    args = ap.parse_args()

    port = args.port or os.environ.get("MARACTL_PORT", "auto")
    for attr in ("path", "remote"):
        if hasattr(args, attr):
            setattr(args, attr, _devpath(getattr(args, attr)))

    m = Marauder(port, args.boot_wait)
    try:
        try:
            m.set_clock()
        except (TimeoutError, OSError):
            pass  # Older firmware has no clock
        if args.sub == "cmd":
            print(m.command(args.command, args.wait))
        elif args.sub == "ping":
            print(json.dumps(m.ping(), indent=2))
        elif args.sub == "status":
            print(json.dumps(m.status(), indent=2))
        elif args.sub == "alerts":
            print(json.dumps(m.run_json_cmd("alerts", expected_command="alerts"), indent=2))
        elif args.sub == "say":
            print(json.dumps(m.run_json_cmd("say " + " ".join(args.text), expected_command="say"), indent=2))
        elif args.sub == "ls":
            if args.json:
                print(json.dumps(m.ls_json(args.path), indent=2))
            else:
                print(m.command(f"ls {args.path}", 4))
        elif args.sub == "list":
            if args.json:
                print(json.dumps(m.list_json(args.kind), indent=2))
            else:
                flag = {"ap": "-a", "sta": "-c", "ble": "-b", "probe": "-p", "airtag": "-t", "flipper": "-f"}[args.kind]
                print(m.command(f"list {flag}", 3))
        elif args.sub == "stat":
            print(m.command(f"stat {args.path}"))
        elif args.sub == "md5":
            print(m.command(f"md5 {args.path}", 8))
        elif args.sub == "rm":
            print(m.command(f"rm {args.path}"))
        elif args.sub == "download":
            res = m.download(args.remote, args.local or args.remote.lstrip("/"))
            print(f"{res['remote']} -> {res['local']} ({res['bytes']} bytes, crc ok)")
        elif args.sub == "upload":
            res = m.upload(args.local, args.remote)
            print(f"{res['local']} -> {res['remote']} ({res['bytes']} bytes, crc ok)")
        elif args.sub == "sniff":
            m.sniff(args.mode, args.seconds)
        elif args.sub == "autorun":
            if args.action == "get":
                print(m.command("autorun"))
            elif args.action == "set" and args.value:
                print(m.command("autorun -s " + " ".join(args.value)))
            elif args.action == "clear":
                print(m.command("autorun -c"))
            else:
                ap.error("autorun [get|set <command>|clear]")
        elif args.sub == "profile":
            cmd = "profile list" if args.action == "list" else f"profile run {args.name or ''}"
            print(json.dumps(m.run_json_cmd(cmd, expected_command="profile"), indent=2))
        elif args.sub == "mission":
            if args.action == "start" and args.spec:
                cmd = f"mission start {args.spec}" + (" --loop" if args.loop else "")
            else:
                cmd = f"mission {args.action}"
            print(json.dumps(m.run_json_cmd(cmd, expected_command="mission"), indent=2))
        elif args.sub == "watchlist":
            cmd = "watchlist " + args.action + (" " + " ".join(args.args) if args.args else "")
            print(json.dumps(m.run_json_cmd(cmd, expected_command="watchlist"), indent=2))
        elif args.sub == "blelog":
            print(json.dumps(m.run_json_cmd(f"blelog {args.action}", expected_command="blelog"), indent=2))
        elif args.sub == "stream":
            print(json.dumps(m.run_json_cmd(f"stream {args.action}", expected_command="stream"), indent=2))
        elif args.sub == "audio":
            print(json.dumps(m.run_json_cmd(f"audio {args.action}", expected_command="audio"), indent=2))
        elif args.sub == "ir":
            print(json.dumps(m.run_json_cmd("ir " + " ".join(args.args), expected_command="ir"), indent=2))
        elif args.sub == "hud":
            print(json.dumps(m.run_json_cmd(f"hud {args.action}", expected_command="hud"), indent=2))
        elif args.sub == "sync":
            sync_res = m.sync(args.local_dir, prune=args.prune)
            if args.ingest:
                sys.path.insert(0, str(Path(__file__).resolve().parent))
                import marauder_ingest
                sync_res["ingest"] = marauder_ingest.ingest_path(Path(args.local_dir), Path(args.ingest))
            print(json.dumps(sync_res, indent=2))
        elif args.sub == "protocolinfo":
            print(m.command(f"protocolinfo --machine maractl-{os.getpid()}", 3))
    finally:
        m.close()


if __name__ == "__main__":
    main()
