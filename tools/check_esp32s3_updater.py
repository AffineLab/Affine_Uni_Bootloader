#!/usr/bin/env python3
"""Check the ESP32-S3 OTA updater ELF and its factory capsule."""

import argparse
import pathlib
import struct

from check_platform_capsule import check_capsule
from embed_platform_updater import esp32s3
from embed_updater_image import require


def symbols(elf):
    head = struct.unpack_from("<16sHHIIIIIHHHHHH", elf)
    require(head[0][:7] == b"\x7fELF\x01\x01\x01" and head[2] == 94, "expected Xtensa ELF32")
    sections = [struct.unpack_from("<10I", elf, head[6] + i * head[11]) for i in range(head[12])]
    names = {}
    for section in sections:
        if section[1] == 2:
            table = sections[section[6]]
            strings = elf[table[4]:table[4] + table[5]]
            for i in range(section[4], section[4] + section[5], section[9]):
                name, address, size, _, _, _ = struct.unpack_from("<IIIBBH", elf, i)
                names[strings[name:].split(b"\0", 1)[0].decode()] = (address, size)
    return head[4], names


def app_segments(image):
    require(len(image) >= 32 and image[0] == 0xE9 and struct.unpack_from("<H", image, 12)[0] == 9,
            "incorrect ESP32-S3 image header")
    current = 24
    segments = []
    for _ in range(image[1]):
        vma, length = struct.unpack_from("<II", image, current)
        current += 8
        require(current + length <= len(image), "truncated ESP segment")
        segments.append((vma, current, length))
        current += length
    return segments


def check(directory, agent):
    stem = directory / "affine_esp32s3_bl_updater"
    binary = stem.with_suffix(".bin").read_bytes()
    require(0 < len(binary) <= 0x400000, "OTA app exceeds slot")
    entry, names = symbols(stem.with_suffix(".elf").read_bytes())
    require(entry == struct.unpack_from("<I", binary, 4)[0] == names["call_start_cpu0"][0], "entry mismatch")
    require(names["request"] == (0x50001FF8, 8), "RTC request mailbox is not reserved")
    segments = app_segments(binary)

    def file_offset(symbol):
        address, size = names[symbol]
        require(size != 0, f"{symbol} is empty")
        for vma, start, length in segments:
            if vma <= address < address + size <= vma + length:
                return start + address - vma
        raise ValueError(f"{symbol} not mapped in the app BIN")

    for function in ("esp_flash_erase_region", "esp_flash_write",
                     "spi_flash_disable_interrupts_caches_and_other_cpu",
                     "spi_flash_enable_interrupts_caches_and_other_cpu"):
        require(0x40370000 <= names[function][0] < 0x40400000, f"{function} outside IRAM")
        file_offset(function)
    replacement = agent.read_bytes()
    identity, geometry = esp32s3(replacement)
    header, capsule = (file_offset(name) for name in ("g_updater_header", "g_updater_image"))
    require(capsule % 65536 == 0 and names["g_updater_image"][1] == geometry[0],
            "capsule must retain IDF mapped-segment alignment")
    check_capsule(binary[header:header + 116], binary[capsule:capsule + geometry[0]], replacement, identity, geometry)
    config = (directory / "config" / "sdkconfig.h").read_text(encoding="utf-8")
    for flag in ("CONFIG_SECURE_BOOT", "CONFIG_SECURE_BOOT_V2_ENABLED",
                 "CONFIG_SECURE_FLASH_ENC_ENABLED", "CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK"):
        require(f"#define {flag} 1" not in config, f"{flag} enabled")
    print(f"PASS {stem.name}: BIN={len(binary)}, slot=4194304, headroom={4194304-len(binary)}, IDF cache workers in IRAM")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=pathlib.Path)
    parser.add_argument("agent", type=pathlib.Path)
    args = parser.parse_args()
    check(args.directory, args.agent)
