#!/usr/bin/env python3
"""maractl - host-side client for the ESP32 Marauder USB serial CLI.

Drives a Cardputer running the cardputer-usb-cli firmware build over its
USB-C serial port. Every invocation opens the port (which resets the
device), waits through the boot banner, sends commands, and prints output.

Requires pyserial:  uv run --with pyserial tools/maractl.py <subcommand>

Subcommands:
  cmd <command>            send a raw CLI command, print the response
  ls [path]                list an SD directory (default /)
  stat <path>              file size/type/mtime (framed JSON)
  md5 <path>               file md5 digest (framed JSON)
  rm <path>                delete a file or empty directory
  download <remote> [local]  pull an SD file (sdstream, CRC-verified)
  upload <local> <remote>    push a file to SD (sdwrite, CRC-verified)
  sniff [mode] [-t secs]   run a sniffer, stream output, stopscan on exit
  autorun                  print the current autorun command
  autorun set <command>    boot-into-command, e.g. 'autorun set sniffprobe'
  autorun clear            disable boot autorun
  protocolinfo             machine-readable capability dump

Common options:  --port COM3 (default: env MARACTL_PORT or COM3)
                 --boot-wait N  seconds to wait for boot (default 8)

Git Bash note: a leading-slash path like /probe_0.pcap gets POSIX-mangled
before python sees it. Use a double slash (//probe_0.pcap) or a relative
path (probe_0.pcap) — device paths are root-relative anyway.
"""

import argparse
import base64
import json
import sys
import time
import zlib

try:
    import serial
except ImportError:
    sys.exit("pyserial required: uv run --with pyserial tools/maractl.py ...")

FRAME = "@MARAUDER:"
DATA_PREFIX = "@MARAUDER:DATA:"
END_PREFIX = "@MARAUDER:END:"
DATA_CHUNK = 192  # must match the device-side sdwrite decode limit


class Marauder:
    def __init__(self, port, boot_wait=10.0, baud=115200):
        self.ser = serial.Serial(port, baud, timeout=0.5, write_timeout=10)
        self.boot_wait = boot_wait
        self._wait_boot()

    def _wait_boot(self):
        # A fixed wait is REQUIRED before the first write: bytes sent while
        # the chip is still booting are unreliable. There is no cheap liveness
        # probe — the CLI swallows empty lines without printing a prompt —
        # so just wait, then drain whatever boot output arrived.
        time.sleep(self.boot_wait)
        self.ser.reset_input_buffer()

    def send(self, cmd):
        self.ser.reset_input_buffer()
        self.ser.write(cmd.encode() + b"\r\n")

    def read_until(self, predicate, timeout):
        buf = b""
        deadline = time.time() + timeout
        while time.time() < deadline:
            chunk = self.ser.read(8192)
            if chunk:
                buf += chunk
            if predicate(buf):
                return buf
        return buf

    def command(self, cmd, wait=2.0):
        """Send a command and return everything it printed."""
        self.send(cmd)
        end = time.time() + wait
        out = b""
        while time.time() < end:
            chunk = self.ser.read(8192)
            if chunk:
                out += chunk
                end = time.time() + 0.4  # quiet period after last byte
        return out.decode("utf-8", "replace")

    def frames(self, timeout):
        """Yield decoded lines until an sdstream/sdwrite terminal frame.

        `timeout` is an idle deadline — it resets on every received line so
        large transfers aren't cut off mid-stream.
        """
        buf = b""
        deadline = time.time() + timeout
        while time.time() < deadline:
            chunk = self.ser.read(8192)
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.decode("utf-8", "replace").strip()
                if not line:
                    continue
                deadline = time.time() + timeout
                yield line
                if '"status":"success"' in line or '"status":"error"' in line:
                    return

    def download(self, remote, local):
        self.send(f"sdstream {remote}")
        payload = bytearray()
        for line in self.frames(timeout=60):
            if line.startswith(DATA_PREFIX):
                payload += base64.b64decode(line[len(DATA_PREFIX):])
            elif line.startswith(FRAME):
                frame = json.loads(line[len(FRAME):])
                status = frame.get("status")
                if status == "success":
                    crc = int(frame["crc32"], 16)
                    if crc != (zlib.crc32(payload) & 0xFFFFFFFF):
                        sys.exit("CRC mismatch on download")
                    with open(local, "wb") as f:
                        f.write(payload)
                    print(f"{remote} -> {local} ({len(payload)} bytes, crc ok)")
                    return
                if status == "error":
                    sys.exit(f"sdstream failed: {frame.get('code')}")
        sys.exit("sdstream timed out")

    def upload(self, local, remote):
        with open(local, "rb") as f:
            payload = f.read()
        self.send(f"sdwrite {remote}")
        for line in self.frames(timeout=15):
            if line.startswith(FRAME):
                frame = json.loads(line[len(FRAME):])
                if frame.get("status") == "begin":
                    break
                if frame.get("status") == "error":
                    sys.exit(f"sdwrite failed: {frame.get('code')}")
        else:
            sys.exit("no begin frame from sdwrite")

        for off in range(0, len(payload), DATA_CHUNK):
            chunk = base64.b64encode(payload[off:off + DATA_CHUNK])
            self.ser.write(DATA_PREFIX.encode() + chunk + b"\r\n")
            time.sleep(0.02)
        crc = zlib.crc32(payload) & 0xFFFFFFFF
        self.ser.write(f"{END_PREFIX}{crc:08x}\r\n".encode())

        for line in self.frames(timeout=20):
            if line.startswith(FRAME):
                frame = json.loads(line[len(FRAME):])
                if frame.get("status") == "success":
                    print(f"{local} -> {remote} ({frame['bytes']} bytes, crc ok)")
                    return
                if frame.get("status") == "error":
                    sys.exit(f"sdwrite failed: {frame.get('code')}")
        sys.exit("sdwrite timed out")

    def sniff(self, mode, seconds):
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
        time.sleep(1.5)
        tail = self.ser.read(self.ser.in_waiting or 1)
        if tail:
            sys.stdout.write(tail.decode("utf-8", "replace"))

    def close(self):
        self.ser.close()


def main():
    ap = argparse.ArgumentParser(prog="maractl", description=__doc__.splitlines()[0])
    ap.add_argument("--port", default=None)
    ap.add_argument("--boot-wait", type=float, default=8.0)
    sub = ap.add_subparsers(dest="sub", required=True)

    p = sub.add_parser("cmd"); p.add_argument("command"); p.add_argument("-w", "--wait", type=float, default=2.0)
    p = sub.add_parser("ls"); p.add_argument("path", nargs="?", default="/")
    p = sub.add_parser("stat"); p.add_argument("path")
    p = sub.add_parser("md5"); p.add_argument("path")
    p = sub.add_parser("rm"); p.add_argument("path")
    p = sub.add_parser("download"); p.add_argument("remote"); p.add_argument("local", nargs="?")
    p = sub.add_parser("upload"); p.add_argument("local"); p.add_argument("remote")
    p = sub.add_parser("sniff"); p.add_argument("mode", nargs="?", default="sniffprobe"); p.add_argument("-t", "--seconds", type=float, default=0)
    p = sub.add_parser("autorun"); p.add_argument("action", nargs="?", default="get"); p.add_argument("value", nargs="*")
    sub.add_parser("protocolinfo")
    args = ap.parse_args()

    import os, re
    port = args.port or os.environ.get("MARACTL_PORT", "COM3")

    # Device paths are root-relative; Git Bash mangles '/x' into 'X:/' before
    # argv, so normalize anything that isn't already '/'-prefixed and warn on
    # what looks like a converted Windows path.
    def devpath(p):
        if re.match(r"^[A-Za-z]:[/\\]", p):
            sys.stderr.write(f"note: '{p}' looks Windows-mangled; did you mean '//{p.split(':',1)[1].lstrip('/')}' or a relative path?\n")
        return p if p.startswith("/") else "/" + p

    for attr in ("path", "remote"):
        if hasattr(args, attr):
            setattr(args, attr, devpath(getattr(args, attr)))

    m = Marauder(port, args.boot_wait)
    try:
        if args.sub == "cmd":
            print(m.command(args.command, args.wait))
        elif args.sub == "ls":
            print(m.command(f"ls {args.path}", 4))
        elif args.sub == "stat":
            print(m.command(f"stat {args.path}"))
        elif args.sub == "md5":
            print(m.command(f"md5 {args.path}", 8))
        elif args.sub == "rm":
            print(m.command(f"rm {args.path}"))
        elif args.sub == "download":
            m.download(args.remote, args.local or args.remote.lstrip("/"))
        elif args.sub == "upload":
            m.upload(args.local, args.remote)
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
        elif args.sub == "protocolinfo":
            import os as _os
            print(m.command(f"protocolinfo --machine maractl-{_os.getpid()}", 3))
    finally:
        m.close()


if __name__ == "__main__":
    main()
