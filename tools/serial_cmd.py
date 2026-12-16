"""serial_cmd.py — send one command to the Marauder CLI over USB serial.

Usage: python serial_cmd.py "<command>" [read_seconds] [port]   # port default COM3

Notes:
  - Opening the port resets the ESP32-S3 (USB_UART_CHIP_RESET), so we wait
    for boot before writing.
  - Reads until `read_seconds` of silence.
"""
import sys
import time

import serial

PORT = sys.argv[3] if len(sys.argv) > 3 else "COM3"
CMD = sys.argv[1] if len(sys.argv) > 1 else ""
READ_FOR = float(sys.argv[2]) if len(sys.argv) > 2 else 8.0

s = serial.Serial(PORT, 115200, timeout=0.5, write_timeout=5)
time.sleep(6.0)  # device reboots on open; wait for Marauder to come up
s.reset_input_buffer()
if CMD:
    s.write(CMD.encode() + b"\r\n")
out = b""
last_rx = time.time()
deadline = time.time() + READ_FOR
while time.time() < deadline:
    chunk = s.read(8192)
    if chunk:
        out += chunk
        last_rx = time.time()
    elif time.time() - last_rx > 4.0:
        break
s.close()
sys.stdout.write(out.decode("utf-8", "replace"))
sys.stdout.flush()
