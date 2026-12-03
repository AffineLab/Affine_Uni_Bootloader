#!/usr/bin/env python3
"""Build shared-engine capsules for STM32F072/G431, RP2350 and ESP32-S3."""

import argparse
import pathlib
import struct

from embed_updater_image import arm_elf, require, write_capsule
from patch_boot_guard import body_sum

F072_BOARDS = {"monica": 0x4D4F4E43, "monica_lite_r1": 0x4D4C5231}
F072_TRANSPORTS = {"usb": 1, "uart": 2, "dual": 3}
RP2350_BOARDS = {"pico2": 0x52323350, "rp2354": 0x52333534}
ESP_IDENTITY = (0x45533353, 0x45533357, 0x45533341, 1)


def guard_start(image, record_offset):
    require(len(image) >= record_offset + 16, "truncated guard record")
    magic, length, expected = struct.unpack_from("<III", image, record_offset)
    begin = len(image) - length
    require(magic == 0x44524147 and length > 0 and length % 4 == 0 and
            record_offset + 16 <= begin <= 2048 and body_sum(image[begin:]) == expected,
            "missing or invalid stamped guard")
    return begin


def bind_arm(image, elf, base, limit, stamp=None):
    data, head, symbols, loads = arm_elf(elf)
    end = 0
    for ph in loads:
        offset = ph[3] - base
        require(0 <= offset < offset + ph[4] <= limit, "ELF load outside boot region")
        raw = bytearray(data[ph[1]:ph[1] + ph[4]])
        if stamp is not None and offset <= stamp and stamp + 12 <= offset + len(raw):
            raw[stamp + 4 - offset:stamp + 12 - offset] = image[stamp + 4:stamp + 12]
        require(raw == image[offset:offset + ph[4]], "ELF/BIN mismatch")
        end = max(end, offset + ph[4])
    require(end <= len(image) <= end + (3 if stamp is not None else 0) and
            all(value == 0xFF for value in image[end:]), "invalid BIN extent")
    cfg = [struct.unpack_from("<15I", image, value - base)
           for name, (value, size, _) in symbols.items()
           if name.startswith("g_target_config") and size == 60 and base <= value <= base + len(image) - 60]
    require(cfg and all(c == cfg[0] for c in cfg), "missing or inconsistent boot layout")
    return head, symbols, cfg[0]


def stm32(image, elf, target, board, transport):
    f072 = target == "stm32f072"
    base, boot_size = 0x08000000, 24576
    require(192 <= len(image) <= boot_size, "STM32 image bounds")
    vectors = struct.unpack_from("<48I", image)
    ram_end = 0x20003F00 if f072 else 0x20007F00
    handler = lambda v: bool(v & 1 and base <= v < base + boot_size)
    require(0x20000000 < vectors[0] <= ram_end and vectors[0] % 8 == 0 and handler(vectors[1]),
            "invalid STM32 entry vectors")
    stamp = (0xC0 if f072 else 0x1D8) if not f072 or board == "monica_lite_r1" else None
    if stamp is not None:
        begin = guard_start(image, stamp)
        require(vectors[1] - base < begin, "guard does not own the reset entry")
    if f072:
        variant = F072_TRANSPORTS[transport]
        expected = (0x46303732, F072_BOARDS[board], 0x46303741, variant)
        fallback, uart1, uart2, usb = (vectors[i] for i in (2, 43, 44, 47))
        require(all(map(handler, (fallback, uart1, uart2, usb))) and
                not (uart1 != fallback and uart2 != fallback), "invalid F072 IRQ aliases")
        require((int(usb != fallback) | (2 * int(uart1 != fallback or uart2 != fallback))) == variant,
                "wrong F072 transport")
    else:
        expected = (0x47343331, 0x4D414931, 0x47343341, 1)
    if elf:
        head, symbols, cfg = bind_arm(image, elf, base, boot_size, stamp)
        require(vectors[1] == symbols["Reset_Handler"][0] and
                head[4] & ~1 == vectors[1] & ~1, "invalid ELF reset entry")
        require((cfg[11], cfg[12], cfg[14]) == expected[:3] and
                cfg[:4] == (base, 0x20000, 0x08006000, 0x19800 if f072 else 0x17000),
                "incorrect STM32 board or slot")
        if stamp is not None:
            require(symbols["_guard_end"][0] - base == begin and
                    symbols["g_boot_guard_record"][0] - base == stamp, "ELF guard mismatch")
    else:
        require(not f072, "F072 requires a matching ELF")
    return expected, (boot_size, 2048)


def rp2350(image, elf, board):
    base, span = 0x10000000, 0x7000
    _, symbols, cfg = bind_arm(image, elf, base, span)
    marker, end = (symbols[name][0] for name in ("embedded_block", "__embedded_block_end"))
    require(base <= marker < end <= base + 4096 and
            struct.unpack_from("<I", image, marker - base)[0] == 0xFFFFDED3, "missing RP2350 IMAGE_DEF")
    stack, reset = struct.unpack_from("<II", image)
    require(stack == symbols["__StackTop"][0] and reset == symbols["_reset_handler"][0] | 1 and
            symbols["__flash_binary_start"][0] == base and
            symbols["__flash_binary_end"][0] == base + len(image), "invalid RP2350 entry")
    identity = (0x52323335, RP2350_BOARDS[board], 0x52323341, 1)
    require((cfg[11], cfg[12], cfg[14]) == identity[:3] and cfg[:6] ==
            (base, 0x200000, 0x10008000, 0x1F6000, 0x101FE000, 0x2000), "incorrect RP2350 board/layout")
    return identity, (span, 4096)


def esp32s3(image):
    require(0x120 <= len(image) <= 0x100000 and image[0] == 0xE9 and
            0 < image[1] <= 16 and struct.unpack_from("<H", image, 12)[0] == 9, "invalid ESP32-S3 image")
    require(struct.unpack_from("<I", image, 0x20)[0] == 0xABCD5432 and
            image[0x50:0x70].split(b"\0", 1)[0] == b"affine_esp32s3_agent", "wrong ESP32-S3 factory project")
    return ESP_IDENTITY, (0x100000, 4096)


def inspect(image, elf, args):
    if args.target == "rp2350":
        require(elf is not None, "RP2350 requires a matching ELF")
        return rp2350(image, elf, args.board)
    if args.target == "esp32s3":
        return esp32s3(image)
    return stm32(image, elf, args.target, args.board, args.transport)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", required=True, choices=("stm32f072", "stm32g431", "rp2350", "esp32s3"))
    parser.add_argument("--board")
    parser.add_argument("--transport")
    parser.add_argument("--bin", required=True, type=pathlib.Path)
    parser.add_argument("--elf", type=pathlib.Path)
    parser.add_argument("--current-bin", type=pathlib.Path)
    parser.add_argument("--current-elf", type=pathlib.Path)
    parser.add_argument("--out", required=True, type=pathlib.Path)
    args = parser.parse_args()
    image = args.bin.read_bytes()
    identity, geometry = inspect(image, args.elf, args)
    current = None
    require(not args.current_elf or args.current_bin, "strict ELF requires BIN")
    if args.current_bin:
        current = args.current_bin.read_bytes()
        require(inspect(current, args.current_elf, args) == (identity, geometry), "strict image identity differs")
        if args.board == "monica_lite_r1":
            require(current[:2048] == image[:2048], "strict image would require erasing the recovery page")
    write_capsule(image, current, identity, geometry, args.out, 65536 if args.target == "esp32s3" else 4)


if __name__ == "__main__":
    main()
