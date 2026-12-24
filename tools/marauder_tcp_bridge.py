#!/usr/bin/env python3
"""marauder_tcp_bridge - Full-duplex TCP <-> USB-CDC serial relay for NEURAL MARAUDER.

Holds COM3 open without resetting the ESP32-S3 (using maractl._open_serial_no_reset)
and relays bytes between a local TCP port (default 127.0.0.1:7777) and the Cardputer.
Used with a reverse SSH tunnel (`ssh -R 7777:127.0.0.1:7777 bjorn@172.20.2.1`) so
Bjorn can drive the Cardputer cleanly from Windows desk mode.
"""

from __future__ import annotations

import argparse
import os
import signal
import socket
import sys
import threading
import time
from pathlib import Path

THIS_DIR = Path(__file__).resolve().parent
if str(THIS_DIR) not in sys.path:
    sys.path.insert(0, str(THIS_DIR))

import maractl  # noqa: E402

SERIAL_RETRY_S = 2.0


class SerialTcpBridge:
    def __init__(self, serial_port: str, baud: int, host: str, port: int) -> None:
        self.serial_port = serial_port
        self.baud = baud
        self.host = host
        self.port = port
        self.stop_event = threading.Event()
        self.client_lock = threading.Lock()
        self.client_sock: socket.socket | None = None
        self.ser = maractl._open_serial_no_reset(serial_port, baud)
        self.server_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.server_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.server_sock.bind((host, port))
        self.server_sock.listen(2)
        self.server_sock.settimeout(0.5)

    def _set_client(self, sock: socket.socket | None) -> None:
        with self.client_lock:
            old = self.client_sock
            self.client_sock = sock
        if old is not None and old is not sock:
            try:
                old.close()
            except OSError:
                pass

    def _reopen_serial(self) -> None:
        """Reopen the port after a USB drop, retrying until it is back."""
        try:
            self.ser.close()
        except Exception:
            pass
        while not self.stop_event.wait(SERIAL_RETRY_S):
            try:
                self.ser = maractl._open_serial_no_reset(self.serial_port, self.baud)
                print(f"[bridge] {self.serial_port} reopened", flush=True)
                return
            except Exception:
                continue

    def _serial_to_tcp(self) -> None:
        while not self.stop_event.is_set():
            try:
                data = self.ser.read(4096)
            except Exception as exc:
                if self.stop_event.is_set():
                    break
                print(f"[bridge] serial read error: {exc}; reopening", flush=True)
                self._reopen_serial()
                continue
            if not data:
                continue
            with self.client_lock:
                sock = self.client_sock
            if sock is None:
                continue
            try:
                sock.sendall(data)
            except OSError:
                self._set_client(None)

    def _handle_client(self, sock: socket.socket, addr: tuple[str, int]) -> None:
        print(f"[bridge] client connected: {addr[0]}:{addr[1]}", flush=True)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.settimeout(0.5)
        self._set_client(sock)
        try:
            while not self.stop_event.is_set():
                try:
                    data = sock.recv(4096)
                except socket.timeout:
                    continue
                except OSError:
                    break
                if not data:
                    break
                try:
                    self.ser.write(data)
                    self.ser.flush()
                except Exception as exc:
                    print(f"[bridge] serial write error: {exc}", flush=True)
                    break
        finally:
            with self.client_lock:
                if self.client_sock is sock:
                    self.client_sock = None
            try:
                sock.close()
            except OSError:
                pass
            print(f"[bridge] client disconnected: {addr[0]}:{addr[1]}", flush=True)

    def serve(self) -> None:
        print(
            f"[bridge] relaying {self.serial_port}@{self.baud} <-> tcp://{self.host}:{self.port}",
            flush=True,
        )
        reader = threading.Thread(target=self._serial_to_tcp, daemon=True)
        reader.start()
        try:
            while not self.stop_event.is_set():
                try:
                    conn, addr = self.server_sock.accept()
                except socket.timeout:
                    continue
                except OSError:
                    break
                t = threading.Thread(target=self._handle_client, args=(conn, addr), daemon=True)
                t.start()
        finally:
            self.stop_event.set()
            self._set_client(None)
            try:
                self.server_sock.close()
            except OSError:
                pass
            try:
                if self.ser and self.ser.is_open:
                    self.ser.close()
            except Exception:
                pass
            print("[bridge] stopped", flush=True)


def main() -> None:
    ap = argparse.ArgumentParser(prog="marauder_tcp_bridge", description=__doc__.splitlines()[0])
    ap.add_argument("--serial-port", default=os.environ.get("MARACTL_PORT", "COM3"))
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=7777)
    args = ap.parse_args()

    bridge = SerialTcpBridge(args.serial_port, args.baud, args.host, args.port)

    def _stop(_sig, _frame):
        bridge.stop_event.set()

    signal.signal(signal.SIGINT, _stop)
    if hasattr(signal, "SIGTERM"):
        signal.signal(signal.SIGTERM, _stop)
    bridge.serve()


if __name__ == "__main__":
    main()
