#!/usr/bin/env python3
"""Generate a CRC/SHA/identity/variant-bound updater payload from verified ELF/BIN pairs."""
import argparse
import hashlib
import pathlib
import struct
import zlib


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


def inspect(binary, elf):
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
    require(c[:10] == (0x08000000, 65536, 0x08006000, 32768, 0x0800E000, 8192,
                       0x20000000, 0x4F00, 4096, 2), "unsupported CH32 layout")
    active = []
    for variant, name in ((1, "USB_LP_CAN1_RX0_IRQHandler"), (2, "USBFS_IRQHandler")):
        value, size, info = symbols[name]
        if info >> 4 == 1 and size > 0:
            require(value + size <= len(image), "handler outside image")
            active.append(variant)
    require(len(active) == 1, "unknown USB variant")
    require(classify(image) == active[0], "unsupported D6 IRQ-vector identity convention")
    return image, (c[11], c[12], c[14], active[0]), (c[2] - c[0], c[8])


def arm_elf(elf):
    data = elf.read_bytes()
    header = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    require(data[:7] == b"\x7fELF\x01\x01\x01" and header[2] == 40, "expected Cortex-M ELF32")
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
    loads = [struct.unpack_from("<8I", data, header[5] + i * header[9]) for i in range(header[10])]
    return data, header, symbols, [p for p in loads if p[0] == 1 and p[4]]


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
    data, header, symbols, loads = arm_elf(elf)
    image = binary.read_bytes()
    require(header[4] & ~1 == symbols["Reset_Handler"][0] & ~1, "ELF entry/reset mismatch")
    end = 0
    for ph in loads:
        offset = ph[3] - 0x08000000
        require(0 <= offset < offset + ph[4] <= 24576, "ELF load outside boot region")
        require(image[offset:offset + ph[4]] == data[ph[1]:ph[1] + ph[4]], "ELF/BIN mismatch")
        end = max(end, offset + ph[4])
    require(len(image) == end, "unexpected BIN extent")
    configs = [struct.unpack_from("<15I", image, v[0] - 0x08000000) for name, v in symbols.items()
               if name.startswith("g_target_config") and v[1] == 60]
    require(configs and all(c == configs[0] for c in configs), "missing/ambiguous target config symbols")
    c = configs[0]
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


def write_capsule(image, current, identity, geometry, out, alignment=4):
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
    source += f'const uint8_t g_updater_image[{boot_size}] __attribute__((aligned({alignment}))) = {{\n'
    source += "\n".join("    " + ", ".join(f"0x{x:02x}" for x in padded[i:i+16]) + "," for i in range(0,len(padded),16))
    source += '\n};\n'
    (out / "updater_image.c").write_text(source, encoding="utf-8", newline="\n")
    policy = f"strict reference {len(current)} bytes" if current is not None else "metadata/vector policy, no old-image fingerprint"
    print(f"embedded {len(image)} bytes, full region {boot_size}, variant {identity[3]}, {policy}")
    return header


def emit(args):
    target = getattr(args, "target", "ch32v203")
    inspector = inspect if target == "ch32v203" else lambda b, e: inspect_arm(b, e, target)
    image, identity, geometry = inspector(args.bin, args.elf)
    require(bool(args.current_bin) == bool(args.current_elf), "supply both current BIN and ELF")
    current = None
    if args.current_bin:
        current, current_identity, current_geometry = inspector(args.current_bin, args.current_elf)
        require(identity == current_identity and geometry == current_geometry,
                "current/replacement IDs, layout or USB variant differ")
    require(identity[3] == {"usbd": 1, "usbfs": 2, "otgfs1": 1, "otghs": 2,
                            "linnea": 1, "keychip": 1}[args.variant], "artifact variant mismatch")
    if target == "stm32h503":
        require((identity[2] == 0x48354B43) == (args.variant == "keychip"), "H503 artifact layout mismatch")
    return write_capsule(image, current, identity, geometry, args.out)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin", type=pathlib.Path, required=True)
    p.add_argument("--elf", type=pathlib.Path, required=True)
    p.add_argument("--current-bin", type=pathlib.Path)
    p.add_argument("--current-elf", type=pathlib.Path)
    p.add_argument("--target", choices=("ch32v203", "at32f405", "stm32h503"), default="ch32v203")
    p.add_argument("--variant", choices=("usbd", "usbfs", "otgfs1", "otghs", "linnea", "keychip"), required=True)
    p.add_argument("--out", type=pathlib.Path, required=True)
    a = p.parse_args()
    require(bool(a.current_bin) == bool(a.current_elf), "supply both current BIN and ELF")
    emit(a)
