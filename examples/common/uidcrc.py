#!/usr/bin/env python3
"""Minimal Symbian uidcrc implementation for rcomp."""
import struct
import sys


def crc16_ccitt(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = (((crc << 1) ^ 0x1021) if (crc & 0x8000) else (crc << 1)) & 0xFFFF
    return crc


def main() -> int:
    if len(sys.argv) < 5:
        return 1
    u1, u2, u3 = int(sys.argv[1], 0), int(sys.argv[2], 0), int(sys.argv[3], 0)
    raw = struct.pack("<III", u1, u2, u3)
    chk = (crc16_ccitt(raw[1::2]) << 16) | crc16_ccitt(raw[0::2])
    with open(sys.argv[4], "wb") as f:
        f.write(raw + struct.pack("<I", chk))
    return 0


if __name__ == "__main__":
    sys.exit(main())
