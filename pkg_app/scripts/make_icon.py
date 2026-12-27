#!/usr/bin/env python3
"""
Generate a clean 512x512 PNG icon (icon0.png) for PS4 WiFi Remote
using only Python standard library (zero external dependencies).
"""
import math
import os
import struct
import sys
import zlib


def write_png(path: str, width: int, height: int, rgb_rows: list[bytes]) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = b"".join(b"\x00" + row for row in rgb_rows)
    # Color type 2 = 24-bit RGB (required by PS4 icon0.png specification)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw, level=6))
        + chunk(b"IEND", b"")
    )
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(png)


def generate_icon(out_path: str) -> None:
    w, h = 512, 512
    cx, cy = w / 2.0, h / 2.0 + 36.0
    rows: list[bytes] = []

    for y in range(h):
        row = bytearray(w * 3)
        t = y / float(h - 1)
        # PlayStation dark blue gradient background
        bg_r = int(10 + 12 * (1.0 - t))
        bg_g = int(28 + 60 * (1.0 - t))
        bg_b = int(72 + 125 * (1.0 - t))

        for x in range(w):
            dx = x - cx
            dy = y - cy
            dist = math.hypot(dx, dy)
            angle = math.degrees(math.atan2(dy, dx))  # -180..180, up is -90

            r, g, b = bg_r, bg_g, bg_b

            # Outer subtle ring
            if 220 <= math.hypot(x - w / 2.0, y - h / 2.0) <= 232:
                r, g, b = 0, 168, 255

            # WiFi dot
            if dist <= 28:
                r, g, b = 255, 255, 255
            # WiFi arcs (pointing upwards: -135 deg to -45 deg)
            elif -135 <= angle <= -45:
                if (68 <= dist <= 92) or (122 <= dist <= 146) or (176 <= dist <= 200):
                    r, g, b = 255, 255, 255

            # Power button symbol below WiFi dot
            p_dx = x - w / 2.0
            p_dy = y - (h / 2.0 + 135.0)
            p_dist = math.hypot(p_dx, p_dy)
            p_ang = math.degrees(math.atan2(p_dy, p_dx))
            if (34 <= p_dist <= 46) and not (-120 <= p_ang <= -60):
                r, g, b = 0, 210, 255
            if abs(p_dx) <= 6 and -52 <= p_dy <= -6:
                r, g, b = 0, 210, 255

            idx = x * 3
            row[idx] = r
            row[idx + 1] = g
            row[idx + 2] = b

        rows.append(bytes(row))

    write_png(out_path, w, h, rows)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "sce_sys/icon0.png"
    generate_icon(out)
    print(f"Generated {out}")
