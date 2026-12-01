#!/usr/bin/env python3
"""Generate a CRC/SHA/identity/variant-bound updater payload from verified ELF/BIN pairs."""
import argparse
import hashlib
import pathlib
import struct
import zlib


# boot_target_config_t words 0-9 per CH32 layout, and the layout ID each must carry.
LAYOUTS = {
    "c8": ((0x08000000, 65536, 0x08006000, 32768, 0x0800E000, 8192,
            0x20000000, 0x4F00, 4096, 2), 0x43323041),
    # CH32V203F8U6 (Monica V2): 220 KiB managed, settings sector 0x08037000 excluded.
    "f8": ((0x08000000, 225280, 0x08006000, 192512, 0x08035000, 8192,
            0x20000000, 0x4F00, 4096, 2), 0x43323046),
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def classify(image):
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
    return 1 if lp != fallback and fs == fallback else 2 if fs != fallback and lp == fallback else 0


def inspect(binary, elf, chip=None):
    data = elf.read_bytes()
    header = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    require(data[:7] == b"\x7fELF\x01\x01\x01" and header[2] == 243 and header[4] == 0,
            "expected zero-linked RISC-V ELF32")
    sections = [struct.unpack_from("<10I", data, header[6] + i * header[11]) for i in range(header[12])]
    symbols = {}
    for section in sections:
        if section[1] != 2:
            continue
        strings = sections[section[6]]
        names = data[strings[4]:strings[4] + strings[5]]
        for offset in range(section[4], section[4] + section[5], section[9]):
            name, value, size, info, _, _ = struct.unpack_from("<IIIBBH", data, offset)
            symbols[names[name:].split(b"\0", 1)[0].decode()] = (value, size, info)
    image = binary.read_bytes()
    require(len(image) > 256 and struct.unpack_from("<I", image, 4)[0] == 0,
            "missing D6 zero-alias startup/vector table")
    # Verify all ELF load bytes against the supplied BIN; reject unrelated pairs.
    end = 0
    for i in range(header[10]):
        ph = struct.unpack_from("<8I", data, header[5] + i * header[9])
        if ph[0] == 1 and ph[4]:
            require(ph[3] + ph[4] <= 24576, "ELF load outside boot region")
            require(image[ph[3]:ph[3] + ph[4]] == data[ph[1]:ph[1] + ph[4]], "ELF/BIN mismatch")
            end = max(end, ph[3] + ph[4])
    require(len(image) == end, "unexpected BIN extent")
    configs = [struct.unpack_from("<15I", image, v[0]) for name, v in symbols.items()
               if name.startswith("g_target_config") and v[1] == 60]
    require(configs and all(c == configs[0] for c in configs), "missing/ambiguous target config symbols")
    c = configs[0]
    known = [name for name, (layout, layout_id) in LAYOUTS.items() if c[:10] == layout and c[14] == layout_id]
    require(len(known) == 1, "unsupported CH32 layout")
    require(chip is None or known[0] == chip, f"bootloader layout is {known[0]}, not {chip}")
    active = []
    for variant, name in ((1, "USB_LP_CAN1_RX0_IRQHandler"), (2, "USBFS_IRQHandler")):
        value, size, info = symbols[name]
        if info >> 4 == 1 and size > 0:
            require(value + size <= len(image), "handler outside image")
            active.append(variant)
    require(len(active) == 1, "unknown USB variant")
    require(known[0] != "f8" or active[0] == 1, "CH32V203F8U6 has USBD only")
    require(classify(image) == active[0], "unsupported D6 IRQ-vector identity convention")
    return image, (c[11], c[12], c[14], active[0]), (c[2] - c[0], c[8])


def write_capsule(image, current, identity, geometry, out):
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
        'extern const boot_updater_header_t g_updater_header;\n'
        f'extern const uint8_t g_updater_image[{boot_size}];\n#endif\n', encoding="utf-8")
    values = struct.unpack("<10I32s2I32sI", header)
    sha = lambda b: "{" + ", ".join(str(x) for x in b) + "}"
    initial = ", ".join(str(x) + "U" for x in values[:2]) + ", {" + ", ".join(str(x)+"U" for x in values[2:6]) + "}, "
    initial += ", ".join(str(x)+"U" for x in values[6:10]) + ", " + sha(values[10]) + ", "
    initial += f"{values[11]}U, {values[12]}U, " + sha(values[13]) + f", {values[14]}U"
    source = '#include "updater_image.h"\nconst boot_updater_header_t g_updater_header = {' + initial + '};\n'
    source += f'const uint8_t g_updater_image[{boot_size}] __attribute__((aligned(4))) = {{\n'
    source += "\n".join("    " + ", ".join(f"0x{x:02x}" for x in padded[i:i+16]) + "," for i in range(0,len(padded),16))
    source += '\n};\n'
    (out / "updater_image.c").write_text(source, encoding="utf-8", newline="\n")
    policy = f"strict reference {len(current)} bytes" if current is not None else "metadata/vector policy, no old-image fingerprint"
    print(f"embedded {len(image)} bytes, full region {boot_size}, variant {identity[3]}, {policy}")
    return header


def emit(args):
    chip = getattr(args, "chip", "c8")
    image, identity, geometry = inspect(args.bin, args.elf, chip)
    require(bool(args.current_bin) == bool(args.current_elf), "supply both current BIN and ELF")
    current = None
    if args.current_bin:
        current, current_identity, current_geometry = inspect(args.current_bin, args.current_elf, chip)
        require(identity == current_identity and geometry == current_geometry,
                "current/replacement IDs, layout or USB variant differ")
    require(identity[3] == {"usbd": 1, "usbfs": 2}[args.variant], "artifact variant mismatch")
    return write_capsule(image, current, identity, geometry, args.out)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin", type=pathlib.Path, required=True)
    p.add_argument("--elf", type=pathlib.Path, required=True)
    p.add_argument("--current-bin", type=pathlib.Path)
    p.add_argument("--current-elf", type=pathlib.Path)
    p.add_argument("--variant", choices=("usbd", "usbfs"), required=True)
    p.add_argument("--chip", choices=tuple(LAYOUTS), default="c8", help="expected bootloader layout")
    p.add_argument("--out", type=pathlib.Path, required=True)
    a = p.parse_args()
    require(bool(a.current_bin) == bool(a.current_elf), "supply both current BIN and ELF")
    emit(a)
