#!/usr/bin/env python3
"""Stamps the boot guard record of a guarded bootloader image.

    python tools/patch_boot_guard.py bootloader_stm32f072.elf bootloader_stm32f072.bin [--split DIR]
    python tools/patch_boot_guard.py bootloader_stm32g431.elf bootloader_stm32g431.bin --record-offset 0x1D8

The guard (targets/stm32f072/boot_guard_stm32f072.c,
targets/stm32g431/boot_guard_stm32g431.c) checks at every start that
everything behind it is complete. This writes the length and the sum it checks
against into the record right behind the vector table: offset 0xC0 of the .bin
on STM32F072 (the default), 0x1D8 on STM32G431.

--split also writes the two files an installer loads one after the other:
  <name>.page0.bin   the first flash page (0x08000000), written first
  <name>.rest.bin    everything else (0x08000800)
"""

from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
import zlib

MAGIC = 0x44524147
FLASH_BASE = 0x08000000
PAGE = 0x800


def guard_end(elf: str, nm: str) -> int:
    out = subprocess.run([nm, elf], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == "_guard_end":
            return int(parts[0], 16)
    raise SystemExit("_guard_end not found: is this a guarded build?")


def body_sum(body: bytes) -> int:
    total = 0
    for (word,) in struct.iter_unpack("<I", body):
        total = (((total << 5) | (total >> 27)) & 0xFFFFFFFF) ^ word
    return total


def lite_trailer(image):
    if len(image) != 0x6000 or image[0x5ff0:0x5ff4] != b"GRD2":
        raise ValueError("expected a complete F072 trailer reservation")
    checksum = zlib.crc32(image[0x800:0x5ff0])
    return image[:0x5ff0] + struct.pack("<4I", 0x32445247, 0x57f0, checksum, checksum ^ 0xffffffff)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf")
    ap.add_argument("bin")
    ap.add_argument("--nm", default="arm-none-eabi-nm")
    ap.add_argument("--record-offset", type=lambda v: int(v, 0), default=0xC0,
                    help="offset of the guard record: the vector table size (default 0xC0, STM32F072)")
    ap.add_argument("--split", metavar="DIR", help="also write the page0 / rest files there")
    ap.add_argument("--trailer", action="store_true", help="stamp the fixed F072 guard trailer")
    ap.add_argument("--verify", nargs=2, metavar=("PAGE0", "REST"),
                    help="check a stamped pair of files instead of stamping; ELF and BIN are not written")
    opts = ap.parse_args()

    if opts.trailer:
        from pathlib import Path

        binary = Path(opts.bin)
        binary.write_bytes(lite_trailer(binary.read_bytes()))
        return 0

    if opts.verify:
        image = open(opts.verify[0], "rb").read() + open(opts.verify[1], "rb").read()
        magic, length, expected = struct.unpack_from("<III", image, opts.record_offset)
        start = guard_end(opts.elf, opts.nm) - FLASH_BASE
        whole = open(opts.bin, "rb").read()
        ok = (magic == MAGIC and len(open(opts.verify[0], "rb").read()) == PAGE and length == len(image) - start
              and body_sum(image[start:]) == expected and image == whole)
        print(f"guard verify: body {length} bytes, sum {expected:08X}: {'OK' if ok else 'MISMATCH'}")
        return 0 if ok else 1

    image = bytearray(open(opts.bin, "rb").read())
    while len(image) % 4:
        image.append(0xFF)
    magic, = struct.unpack_from("<I", image, opts.record_offset)
    if magic != MAGIC:
        raise SystemExit(f"no guard record at offset {opts.record_offset:#x}")
    start = guard_end(opts.elf, opts.nm) - FLASH_BASE
    if not opts.record_offset + 16 <= start <= PAGE:
        raise SystemExit(f"guard ends at {start:#x}, outside the first page")
    body = bytes(image[start:])
    struct.pack_into("<III", image, opts.record_offset, MAGIC, len(body), body_sum(body))
    open(opts.bin, "wb").write(image)
    print(f"guard: {start} bytes, body {len(body)} bytes, sum {body_sum(body):08X}, image {len(image)} bytes")

    if opts.split:
        os.makedirs(opts.split, exist_ok=True)
        stem = os.path.splitext(os.path.basename(opts.bin))[0]
        open(os.path.join(opts.split, stem + ".page0.bin"), "wb").write(image[:PAGE])
        open(os.path.join(opts.split, stem + ".rest.bin"), "wb").write(image[PAGE:])
    return 0


if __name__ == "__main__":
    sys.exit(main())
