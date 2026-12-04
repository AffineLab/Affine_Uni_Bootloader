#!/usr/bin/env python3
"""Generate a CRC/SHA/identity/variant-bound updater payload from verified ELF/BIN pairs."""
import argparse
import hashlib
import pathlib
import struct
import zlib

from elf32 import read_elf, require
from patch_boot_guard import body_sum, lite_trailer
from provision import CHIPS, F072_PROFILE, record_offset


def classify(image, merged=False):
    """Match the runtime D6 classifier; zero means unknown, never a variant guess."""
    if len(image) < 256:
        return 0
    words = struct.unpack_from("<64I", image)
    insn = words[0]
    if insn & 0xFFF == 0x06F:
        imm = ((insn >> 31) << 20) | (((insn >> 12) & 255) << 12)
        imm |= (((insn >> 20) & 1) << 11) | (((insn >> 21) & 1023) << 1)
        offset = imm - (1 << 21) if imm & (1 << 20) else imm
    elif insn & 0xE003 == 0xA001:
        imm = (((insn >> 12) & 1) << 11) | (((insn >> 11) & 1) << 4)
        imm |= (((insn >> 9) & 3) << 8) | (((insn >> 8) & 1) << 10)
        imm |= (((insn >> 7) & 1) << 6) | (((insn >> 6) & 1) << 7)
        imm |= (((insn >> 3) & 7) << 1) | (((insn >> 2) & 1) << 5)
        offset = imm - (1 << 12) if imm & (1 << 11) else imm
    else:
        return 0
    if not 256 <= offset < 24576 or any(words[i] for i in (1, 2, 5, 7, 8, 11, 12, 14, 16)):
        return 0
    fallback, lp, fs = (words[i] for i in (3, 37, 60))
    if not all(256 <= address < 24576 and address % 2 == 0 for address in (fallback, lp, fs)):
        return 0
    if merged and lp != fallback and fs != fallback and lp != fs:
        return 3
    return 1 if lp != fallback and fs == fallback else 2 if fs != fallback and lp == fallback else 0


def inspect(binary, elf, merged=False):
    data, header, symbols, loads = read_elf(elf, 243)
    require(header[4] == 0, "expected zero-linked RISC-V ELF32")
    image = binary.read_bytes()
    require(len(image) > 256 and struct.unpack_from("<I", image, 4)[0] == 0,
            "missing D6 zero-alias startup/vector table")
    bind_image(image, data, loads, 0, 24576)
    c = target_config(image, symbols, 0)
    require(c[:10] == (0x08000000, 65536, 0x08006000, 32768, 0x0800E000, 8192,
                       0x20000000, 0x4F00, 4096, 2), "unsupported CH32 layout")
    active = []
    for variant, name in ((1, "USB_LP_CAN1_RX0_IRQHandler"), (2, "USBFS_IRQHandler")):
        value, size, info = symbols[name]
        if info >> 4 == 1 and size > 0:
            require(value + size <= len(image), "handler outside image")
            active.append(variant)
    require(active == [1, 2] if merged else len(active) == 1, "unknown USB variant")
    require(classify(image, merged) == (3 if merged else active[0]), "unsupported D6 IRQ-vector identity convention")
    return image, (c[11], c[12], c[14], 0 if merged else active[0]), (c[2] - c[0], c[8])


def classify_arm(image, ram_end, at32):
    if len(image) < 376:
        return 0
    words = struct.unpack_from("<94I", image)
    handler = lambda a: a & 1 and 0x08000001 <= a < 0x08006000
    if not 0x20000000 < words[0] <= ram_end or words[0] & 7 or not handler(words[1]):
        return 0
    if any(words[i] for i in (7, 8, 9, 10, 13)):
        return 0
    if not at32:
        return 1
    fallback, fs, hs = (words[i] for i in (2, 83, 93))
    if not all(handler(a) for a in (fallback, fs, hs)):
        return 0
    return 1 if fs != fallback and hs == fallback else 2 if hs != fallback and fs == fallback else 0


def inspect_arm(binary, elf, target):
    data, header, symbols, loads = read_elf(elf, 40)
    image = binary.read_bytes()
    require(header[4] & ~1 == symbols["Reset_Handler"][0] & ~1, "ELF entry/reset mismatch")
    bind_image(image, data, loads, 0x08000000, 24576)
    c = target_config(image, symbols, 0x08000000)
    if target == "at32f405":
        require(c[:10] == (0x08000000, 262144, 0x08006000, 233472, 0x0803F000, 4096,
                           0x20000000, 104448, 2048, 4), "unsupported AT32 layout")
        require((c[11], c[12], c[14]) == (0x41343035, 0x41343052, 0x41343041), "AT32 IDs")
        variant = classify_arm(image, 0x20019700, True)
        require(variant in (1, 2), "unclassifiable AT32 USB vectors")
        name = "OTGFS1_IRQHandler" if variant == 1 else "OTGHS_IRQHandler"
        require(struct.unpack_from("<I", image, (83 if variant == 1 else 93) * 4)[0] == symbols[name][0],
                "AT32 IRQ symbol/vector mismatch")
    else:
        require(c[:3] == (0x08000000, 131072, 0x08006000) and
                c[4:10] == (0x0801C000, 16384, 0x20000000, 32768, 8192, 16), "unsupported H503 layout")
        require((c[3], c[11], c[12], c[14]) in
                ((90112, 0x48353033, 0x4C504835, 0x48353041),
                 (40960, 0x48353033, 0x4B434835, 0x48354B43)), "H503 IDs/slot")
        variant = classify_arm(image, 0x20007F00, False)
        require(variant == 1, "invalid H503 boot vectors")
    require(struct.unpack_from("<I", image, 4)[0] == symbols["Reset_Handler"][0], "BIN reset vector")
    return image, (c[11], c[12], c[14], variant), (24576, c[8])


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


def bind_image(image, data, loads, base, limit, stamp=None):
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


def target_config(image, symbols, base):
    cfg = [struct.unpack_from("<15I", image, value - base)
           for name, (value, size, _) in symbols.items()
           if name.startswith("g_target_config") and size == 60 and base <= value <= base + len(image) - 60]
    require(cfg and all(c == cfg[0] for c in cfg), "missing or inconsistent boot layout")
    return cfg[0]


def bind_arm(image, elf, base, limit, stamp=None):
    data, head, symbols, loads = read_elf(elf, 40)
    bind_image(image, data, loads, base, limit, stamp)
    return head, symbols, target_config(image, symbols, base)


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



def write_capsule(image, current, identity, geometry, out, alignment=4, board_offset=None):
    """Shared container serialization; target inspectors supply identity/geometry."""
    boot_size, erase_size = geometry
    require(0 < len(image) <= boot_size, "image bounds")
    require(current is None or 0 < len(current) <= boot_size, "current image bounds")
    # Fill the complete region with explicit programmed bytes, not erase-value assumptions.
    padded = image + b"\xff" * (boot_size - len(image))
    fields = (0x55424641, 2, *identity, boot_size, erase_size, len(image), zlib.crc32(padded))
    current_fields = (0, 0, bytes(32))
    if current is not None:
        current_fields = (len(current), zlib.crc32(current), hashlib.sha256(current).digest())
    header = struct.pack("<10I32s2I32sI", *fields, hashlib.sha256(padded).digest(),
                         *current_fields, 0)
    header = header[:-4] + struct.pack("<I", zlib.crc32(header))
    out.mkdir(parents=True, exist_ok=True)
    (out / "updater_image.h").write_text(
        '#ifndef AFFINE_GENERATED_UPDATER_IMAGE_H\n#define AFFINE_GENERATED_UPDATER_IMAGE_H\n'
        '#include "targets/common/boot_updater.h"\n'
        + (f'#define AFFINE_UPDATER_RECORD_OFFSET {board_offset}U\n' if board_offset is not None else '') +
        'extern const boot_updater_header_t g_updater_header;\n'
        f'extern const uint8_t g_updater_image[{boot_size}];\n#endif\n', encoding="utf-8")
    values = struct.unpack("<10I32s2I32sI", header)
    sha = lambda b: "{" + ", ".join(str(x) for x in b) + "}"
    initial = ", ".join(str(x) + "U" for x in values[:2]) + ", {" + ", ".join(str(x)+"U" for x in values[2:6]) + "}, "
    initial += ", ".join(str(x)+"U" for x in values[6:10]) + ", " + sha(values[10]) + ", "
    initial += f"{values[11]}U, {values[12]}U, " + sha(values[13]) + f", {values[14]}U"
    source = '#include "updater_image.h"\nconst boot_updater_header_t g_updater_header = {' + initial + '};\n'
    source += f'const uint8_t g_updater_image[{boot_size}] __attribute__((aligned({alignment}))) = {{\n'
    source += "\n".join("    " + ", ".join(f"0x{x:02x}" for x in padded[i:i+16]) + "," for i in range(0,len(padded),16))
    source += '\n};\n'
    (out / "updater_image.c").write_text(source, encoding="utf-8", newline="\n")
    policy = f"strict reference {len(current)} bytes" if current is not None else "metadata/vector policy, no old-image fingerprint"
    print(f"embedded {len(image)} bytes, full region {boot_size}, variant {identity[3]}, {policy}")
    return header


VARIANTS = {
    "ch32v203": {"usbd": 1, "usbfs": 2, "merged": 0},
    "at32f405": {"otgfs1": 1, "otghs": 2},
    "stm32h503": {"linnea": 1, "keychip": 1},
}


def qualified_image(binary, elf, args):
    target = getattr(args, "target", "ch32v203")
    if target in VARIANTS:
        require(elf is not None, "a matching bootloader ELF is required")
        image, identity, geometry = (inspect(binary, elf) if target == "ch32v203"
                                     else inspect_arm(binary, elf, target))
        require(identity[3] == VARIANTS[target].get(args.variant), "artifact variant mismatch")
        if target == "stm32h503":
            require((identity[2] == 0x48354B43) == (args.variant == "keychip"), "H503 artifact layout mismatch")
    else:
        image = binary.read_bytes()
        if target == "rp2350":
            require(elf is not None, "RP2350 requires a matching ELF")
            identity, geometry = rp2350(image, elf, args.board)
        elif target == "esp32s3":
            identity, geometry = esp32s3(image)
        else:
            identity, geometry = stm32(image, elf, target, args.board, args.transport)
    return image, identity, geometry


def qualified_per_chip(args):
    target = args.target
    require(target in CHIPS and args.elf is not None, "per-chip capsule requires a supported ELF/BIN pair")
    chip, _ = CHIPS[target]
    image = args.bin.read_bytes()
    offset = record_offset(image, target)
    variant = VARIANTS[target][args.variant] if target == "ch32v203" else 0
    base = {"ch32v203": 0, "rp2350": 0x10000000}.get(target, 0x08000000)
    _, _, all_symbols, _ = read_elf(args.elf, 243 if target == "ch32v203" else 40)
    require(all_symbols["g_image_board_record"][:2] == (base + offset, 64), "record ELF/BIN mismatch")
    if target == "stm32f072":
        data, head, symbols, loads = read_elf(args.elf, 40)
        require(len(image) == 24576 and lite_trailer(image) == image and
                image[F072_PROFILE:F072_PROFILE + 8] == b"FRZ2\xff\xff\xff\xff", "invalid F072 guard profile or trailer")
        source = bytearray(image)
        source[-12:] = struct.pack("<III", 0, 0xffffffff, 0xffffffff)
        bind_image(source, data, loads, 0x08000000, 24576)
        require(symbols["g_image_board_record"][0] == 0x08000000 + offset and
                source[4:8] != source[0x804:0x808] and
                struct.unpack_from("<I", source, 0x804)[0] == symbols["Reset_Handler"][0] and
                head[4] & ~1 == symbols["Reset_Handler"][0] & ~1, "invalid F072 guard/body layout")
        geometry = (24576, 2048)
    elif target == "at32f405":
        head, symbols, cfg = bind_arm(image, args.elf, 0x08000000, 24576)
        vectors = struct.unpack_from("<94I", image)
        require(cfg[11] == chip and head[4] & ~1 == vectors[1] & ~1 and
                vectors[83] == symbols["OTGFS1_IRQHandler"][0] and
                vectors[93] == symbols["OTGHS_IRQHandler"][0] and vectors[83] != vectors[93],
                "missing AT32 dual-controller vectors")
        geometry = (24576, 2048)
    elif target == "ch32v203" and args.variant == "merged":
        _, _, geometry = inspect(args.bin, args.elf, merged=True)
    else:
        _, _, geometry = qualified_image(args.bin, args.elf, args)
    return image, (chip, 0xffffffff, 0, variant), geometry


def emit(args):
    if getattr(args, "per_chip", False):
        require(not args.current_bin and not args.current_elf, "per-chip updater uses metadata and vector policy")
        image, identity, geometry = qualified_per_chip(args)
        return write_capsule(image, None, identity, geometry, args.out, board_offset=record_offset(image, args.target))
    target = getattr(args, "target", "ch32v203")
    require(not args.current_elf or args.current_bin, "strict ELF requires BIN")
    if target in VARIANTS:
        require(bool(args.current_bin) == bool(args.current_elf), "supply both current BIN and ELF")
    image, identity, geometry = qualified_image(args.bin, args.elf, args)
    current = None
    if args.current_bin:
        current, current_identity, current_geometry = qualified_image(args.current_bin, args.current_elf, args)
        require((current_identity, current_geometry) == (identity, geometry),
                "current/replacement IDs, layout or USB variant differ")
        if getattr(args, "board", None) == "monica_lite_r1":
            require(current[:2048] == image[:2048], "strict image would require erasing the recovery page")
    alignment = 65536 if target == "esp32s3" else 4
    return write_capsule(image, current, identity, geometry, args.out, alignment)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=pathlib.Path, required=True)
    parser.add_argument("--elf", type=pathlib.Path)
    parser.add_argument("--current-bin", type=pathlib.Path)
    parser.add_argument("--current-elf", type=pathlib.Path)
    parser.add_argument("--target", choices=(*VARIANTS, "stm32f072", "stm32g431", "rp2350", "esp32s3"),
                        default="ch32v203")
    parser.add_argument("--variant", choices=[variant for family in VARIANTS.values() for variant in family])
    parser.add_argument("--board")
    parser.add_argument("--transport")
    parser.add_argument("--per-chip", action="store_true")
    parser.add_argument("--out", type=pathlib.Path, required=True)
    emit(parser.parse_args())


if __name__ == "__main__":
    main()
