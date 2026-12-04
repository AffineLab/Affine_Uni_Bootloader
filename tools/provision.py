#!/usr/bin/env python3
"""Stamp a factory board record into a per-chip bootloader BIN."""

import argparse
import pathlib
import struct
import zlib

from patch_boot_guard import body_sum, lite_trailer
from boot_ids import IDS, PRESETS, identity, target_id, wildcard

MAGIC = 0x31445242
RECORD = struct.Struct("<IHHIIIBBBBH34sI")
TRANSPORT = {"usb": 1, "uart": 2, "dual": 3}
# Target ID and file offset of each linker-reserved record.
CHIPS = {chip: (target_id(chip), offset) for chip, offset in {
    "stm32f072": 0x7C0, "stm32g431": None, "stm32h503": 0x260,
    "at32f405": 0x1E0, "ch32v203": 0x100, "rp2350": 0x14C,
}.items()}
F072_PROFILE = 0x7B8
# USB controller and clock are board properties, not ID assignments.
_HARDWARE = {"otgfs1": (1, 0), "otghs": (2, 1), "usbd": (1, 1), "usbfs": (2, 1),
             "monica_lite_v2": (1, 2), "monica_std_v2": (1, 2)}
BOARDS = {name: (chip, *identity(name)[1:], *_HARDWARE.get(name, (0, 0)))
          for name, (chip, _, _) in PRESETS.items() if chip in CHIPS}
F8_LAYOUT = IDS["BOOT_LAYOUT_ID_C203_F8"]

def placeholder(target, f8=False):
    hint = F8_LAYOUT if f8 else 0xffffffff
    return struct.pack("<IHHIII", MAGIC, 1, RECORD.size, target, 0xffffffff, hint) + b"\xff" * (RECORD.size - 20)



def record_offset(image, chip, allow_stamped=False):
    target, fixed = CHIPS[chip]
    offsets = (fixed,) if fixed is not None else range(0x1E8, 0x800 - RECORD.size + 1, 8)
    found = []
    for offset in offsets:
        raw = image[offset:offset + RECORD.size]
        if raw == placeholder(target) or (chip == "ch32v203" and raw == placeholder(target, f8=True)) or (allow_stamped and len(raw) == RECORD.size and
                raw[:8] == placeholder(target)[:8] and struct.unpack_from("<I", raw, 60)[0] == zlib.crc32(raw[:60])):
            found.append(offset)
    if len(found) != 1:
        raise ValueError("expected one board record for the selected chip")
    return found[0]


def encode(preset, transport="usb", board_id=None, board_revision=1, request_gpio=None):
    chip, default_board, layout, usb, clock = BOARDS[preset]
    if chip != "stm32f072" and transport != "usb":
        raise ValueError(f"{chip} supports only USB")
    if request_gpio and chip != "stm32f072":
        raise ValueError(f"{chip} has no request GPIO profile")
    if preset == "monica_lite_r1" and board_id is not None:
        raise ValueError("the Lite R1 preset fixes the board ID")
    if preset == "monica" and board_id == BOARDS["monica_lite_r1"][1]:
        raise ValueError("select the Lite R1 preset for its board ID")
    board = default_board if board_id is None else board_id
    if not (board >> 16 == target_id(chip) and board & 0xFFFF and board != wildcard(target_id(chip))) or not 0 < board_revision <= 0xffffffff:
        raise ValueError("invalid board ID or revision")
    uart = 0 if transport == "usb" else 1
    gpio = 1 if request_gpio == "pb1-active-high" else 0xffff
    record = RECORD.pack(MAGIC, 1, RECORD.size, board, board_revision, layout,
                         TRANSPORT[transport], usb, uart, clock, gpio, b"\xff" * 34, 0)
    return record[:-4] + struct.pack("<I", zlib.crc32(record[:-4]))


def stamp(image, preset, transport="usb", board_id=None, board_revision=1, request_gpio=None):
    chip = BOARDS[preset][0]
    limit = 28672 if chip == "rp2350" else 24576
    if len(image) > limit:
        raise ValueError("not an unprovisioned per-chip BIN for the selected board")
    offset = record_offset(image, chip)
    if chip == "ch32v203" and (image[offset:offset + RECORD.size] == placeholder(target_id(chip), f8=True)) != (BOARDS[preset][2] == F8_LAYOUT):
        raise ValueError("CH32 C8 and F8 factory images are not interchangeable")
    if preset == "keychip" and image[offset + RECORD.size:offset + RECORD.size + 8] != b"KCP1\x01\0\0\0":
        raise ValueError("Keychip requires a signed, anti-rollback H503 image with production keys")
    data = bytearray(image)
    data[offset:offset + RECORD.size] = encode(preset, transport, board_id, board_revision, request_gpio)
    guard_offset = 0x1d8 if chip == "stm32g431" else 0xc0
    if chip == "stm32f072":
        profile = b"LITE" if preset == "monica_lite_r1" else b"MONC"
        if image[F072_PROFILE:F072_PROFILE + 8] not in (b"FRZ2\xff\xff\xff\xff", b"FRZ2" + profile):
            raise ValueError("F072 guard profile is missing or belongs to a different preset")
        if lite_trailer(image) != image:
            raise ValueError("input F072 trailer does not match the body")
        data[F072_PROFILE + 4:F072_PROFILE + 8] = profile
    elif chip == "stm32g431":
        _, length, checksum = struct.unpack_from("<III", data, guard_offset)
        start = len(image) - length
        if data[guard_offset:guard_offset + 4] != b"GARD" or length <= 0 or length % 4 or not guard_offset + 16 <= start <= offset:
            raise ValueError("invalid boot guard bounds")
        if body_sum(image[start:]) != checksum:
            raise ValueError("input guard checksum does not match")
        struct.pack_into("<I", data, guard_offset + 8, body_sum(data[start:]))
    return bytes(data)


def stamp_rp2350_uf2(uf2, original, stamped):
    _, offset = CHIPS["rp2350"]
    record_address = 0x10000000 + offset
    data = bytearray(uf2)
    matches = 0
    if len(data) % 512:
        raise ValueError("truncated UF2 block")
    for block in range(0, len(data), 512):
        magic, second, flags, address, size = struct.unpack_from("<5I", data, block)
        if (magic, second) != (0x0A324655, 0x9E5D5157) or size > 476 or \
                struct.unpack_from("<I", data, block + 508)[0] != 0x0AB16F30:
            raise ValueError("invalid UF2 block")
        if not flags & 1 and address <= record_address < record_address + RECORD.size <= address + size:
            start = block + 32 + record_address - address
            if data[start:start + RECORD.size] != original[offset:offset + RECORD.size]:
                raise ValueError("UF2 board record differs from the BIN")
            data[start:start + RECORD.size] = stamped[offset:offset + RECORD.size]
            matches += 1
    if matches != 1:
        raise ValueError("expected one UF2 board record")
    return bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=pathlib.Path)
    parser.add_argument("-o", "--output", type=pathlib.Path, required=True)
    parser.add_argument("--board", choices=BOARDS, required=True)
    parser.add_argument("--transport", choices=TRANSPORT, default="usb")
    parser.add_argument("--board-id", type=lambda value: int(value, 0))
    parser.add_argument("--board-revision", type=lambda value: int(value, 0), default=1)
    parser.add_argument("--request-gpio", choices=("pb1-active-high",), help="optional STM32F072 boot request input")
    parser.add_argument("--uf2", type=pathlib.Path, help="also provision the RP2350 UF2 beside the output BIN")
    args = parser.parse_args()
    if args.output.resolve() == args.image.resolve():
        parser.error("select a separate output path")
    try:
        original = args.image.read_bytes()
        output = stamp(original, args.board, args.transport, args.board_id, args.board_revision, args.request_gpio)
        if args.uf2:
            uf2_output = args.output.with_suffix(".uf2")
            if BOARDS[args.board][0] != "rp2350" or uf2_output.resolve() == args.uf2.resolve():
                raise ValueError("select distinct RP2350 UF2 input and output paths")
            uf2_output.write_bytes(stamp_rp2350_uf2(args.uf2.read_bytes(), original, output))
    except ValueError as error:
        parser.error(str(error))
    args.output.write_bytes(output)


if __name__ == "__main__":
    main()
