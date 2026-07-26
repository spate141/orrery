#!/usr/bin/env python3
"""Capture a screenshot from the board over serial.

Pairs with app_screenshot()/app_enable_screenshot_button() in
common/components/orrery_app. The device streams a snapshot of the LVGL
screen as base64-encoded raw RGB565, framed between marker lines:

    ---SCREENSHOT-BEGIN <w> <h> <stride>---
    <base64 body, one line per chunk>
    ---SCREENSHOT-END---

This script watches the serial port for that frame, decodes it, and
writes a PNG. It shares the port with idf.py monitor -- close any open
monitor session before running this, and vice versa.

Usage:
    python3 scripts/screenshot.py [--port /dev/ttyACM0] [--out screenshot.png] [--timeout 30]

Requires pyserial and Pillow (`pip install pyserial pillow`); run with the
system python3, not the ESP-IDF virtualenv, which doesn't have Pillow.
"""

import argparse
import base64
import struct
import sys
import time

import serial
from PIL import Image


def rgb565_to_rgb888(raw_bytes: bytes, width: int, height: int, stride: int) -> bytes:
    """Convert little-endian RGB565 (R:5 G:6 B:5, LVGL's native format
    here) to 24-bit RGB. Done by hand rather than via one of Pillow's
    packed-16-bit raw modes (e.g. "BGR;16") since those names are easy to
    get backwards -- unpacking the bits explicitly is unambiguous.

    `stride` is the number of bytes LVGL uses per row, which can exceed
    width*2 (rows are padded for alignment); slicing each row to `stride`
    bytes before taking the first width*2 of it is what keeps the image
    from coming out sheared, with each row picking up a few pixels' worth
    of the next row's data.
    """
    out = bytearray(width * height * 3)
    for y in range(height):
        row = raw_bytes[y * stride: y * stride + width * 2]
        values = struct.unpack(f"<{width}H", row)
        for x, v in enumerate(values):
            r5 = (v >> 11) & 0x1F
            g6 = (v >> 5) & 0x3F
            b5 = v & 0x1F
            i = (y * width + x) * 3
            out[i + 0] = (r5 << 3) | (r5 >> 2)
            out[i + 1] = (g6 << 2) | (g6 >> 4)
            out[i + 2] = (b5 << 3) | (b5 >> 2)
    return bytes(out)

BEGIN_PREFIX = "---SCREENSHOT-BEGIN "
END_MARKER = "---SCREENSHOT-END---"


def capture(port: str, baud: int, out_path: str, timeout: float) -> None:
    print(f"Opening {port} @ {baud}, waiting for a screenshot "
          f"(press the board's BOOT button now)...")
    ser = serial.Serial(port, baud, timeout=1)
    deadline = time.time() + timeout

    width = height = stride = None
    chunks = []
    in_frame = False

    while time.time() < deadline:
        raw = ser.readline()
        if not raw:
            continue
        try:
            line = raw.decode("utf-8", errors="replace").strip()
        except UnicodeDecodeError:
            continue

        if not in_frame:
            if line.startswith(BEGIN_PREFIX):
                parts = line[len(BEGIN_PREFIX):].rstrip("-").split()
                width, height, stride = int(parts[0]), int(parts[1]), int(parts[2])
                in_frame = True
                chunks = []
                print(f"Frame started: {width}x{height}, stride={stride}")
            continue

        if line == END_MARKER:
            break
        chunks.append(line)

    ser.close()

    if width is None:
        print("Timed out waiting for a screenshot. Is the board running "
              "app_enable_screenshot_button(), and did you press BOOT?",
              file=sys.stderr)
        sys.exit(1)

    raw_bytes = base64.b64decode("".join(chunks))
    expected = stride * height
    if len(raw_bytes) != expected:
        print(f"Warning: got {len(raw_bytes)} bytes, expected {expected} "
              f"for {width}x{height} stride={stride} -- image may be corrupt.",
              file=sys.stderr)

    rgb888 = rgb565_to_rgb888(raw_bytes, width, height, stride)
    img = Image.frombytes("RGB", (width, height), rgb888)
    img.save(out_path)
    print(f"Saved {out_path}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/ttyACM0")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--out", default="screenshot.png")
    parser.add_argument("--timeout", type=float, default=30.0,
                         help="seconds to wait for a screenshot frame")
    args = parser.parse_args()
    capture(args.port, args.baud, args.out, args.timeout)


if __name__ == "__main__":
    main()
