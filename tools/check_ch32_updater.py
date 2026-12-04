#!/usr/bin/env python3
"""Inspect the CH32 updater ELF/BIN/capsule and RAM flash-worker placement."""
import pathlib
import re
import struct
import sys
from types import SimpleNamespace


from check_platform_capsule import cache_values, check_linked_capsule
from elf32 import elf_addresses, require
from embed_updater_image import inspect, qualified_per_chip


def check(directory, variant):
    directory = pathlib.Path(directory)
    options = cache_values(directory, "AFFINE_")
    if options.get("AFFINE_CH32_F8") == "ON":
        stem = directory / "ch32v203_f8_bl_updater"
    else:
        stem = directory / ("ch32v203_bl_updater" if variant == "merged" else f"ch32v203_bl_updater_{variant}")
    symbols, loads = elf_addresses(stem.with_suffix(".elf"), 243)
    binary = stem.with_suffix(".bin").read_bytes()
    require(symbols["_start"] == 0x6000 and symbols["_vector_base"] == 0x6004, "app entry/vector alias")
    require(struct.unpack_from("<I", binary, 4)[0] == 0x6000, "D6 app vector 0")
    require(0 < len(binary) <= 32768 and symbols["__updater_image_size"] == len(binary), "32 KiB slot/size")
    for address, length in loads:
        require(0x6000 <= address < address + length <= 0xE000, "load outside app slot")
    require(symbols["__boot_request"] == symbols["_eusrstack"] == 0x20004F00, "request/stack boundary")
    require(symbols["_ebss"] <= symbols["_susrstack"] == 0x20003F00, "RAM/stack overlap")
    lo, hi = symbols["__ram_flash_start"], symbols["__ram_flash_end"]
    require(0x20000000 <= lo < hi <= symbols["_edata"], "RAM flash worker not copied at startup")
    for name in ("erase_boot", "program_boot", "FLASH_ErasePage", "FLASH_ProgramPage_Fast",
                 "FLASH_Unlock", "FLASH_ClearFlag", "FLASH_Lock_Fast", "FLASH_Lock", "FLASH_GetStatus"):
        require(lo <= symbols[name] < hi, f"flash-busy callee outside RAM: {name}")
    forbidden = ("FLASH_OB", "FLASH_ReadOutProtection", "FLASH_EnableWriteProtection",
                 "FLASH_EraseOptionBytes", "FLASH_ProgramOptionByteData", "FLASH_Unlock_Fast")
    require(not any(name.startswith(forbidden) for name in symbols), "option/protection/unwanted key routine")
    startup = (directory / "ch32-updater-startup.S").read_text(encoding="utf-8")
    require(re.search(r"li\s+t0,\s*0x88\s*\n\s*csrw\s+mstatus", startup) is not None,
            "updater app must retain SDK User-mode startup")
    require(re.search(r"li\s+t0,\s*0x0\s*\n\s*csrw\s+0x804", startup) is not None,
            "software interrupt frames require hardware stacking off")
    require(struct.unpack_from("<I", binary, 4 + 14 * 4)[0] == symbols["SW_Handler"], "M-mode SW handler missing")
    boot = directory / "bootloader_ch32v203"
    if options.get("AFFINE_PER_CHIP_BOOTLOADER") == "ON":
        replacement, identity, geometry = qualified_per_chip(SimpleNamespace(
            target="ch32v203", bin=boot.with_suffix(".bin"), elf=boot.with_suffix(".elf"), variant=variant))
        check_linked_capsule(binary, symbols, 0x6000, replacement, identity, geometry, None)
        print(f"PASS {stem.name}: BIN={len(binary)}, slot=32768, headroom={32768-len(binary)}, SRAM={lo:#x}..{hi:#x}")
        return
    replacement, identity, geometry = inspect(boot.with_suffix(".bin"), boot.with_suffix(".elf"))
    require(identity[3] == {"usbd": 1, "usbfs": 2}[variant], "capsule identity/variant")
    cache = cache_values(directory, "AFFINE_CH32_UPDATER_")
    current_bin = cache.get("AFFINE_CH32_UPDATER_CURRENT_BIN", "")
    current_elf = cache.get("AFFINE_CH32_UPDATER_CURRENT_ELF", "")
    require(bool(current_bin) == bool(current_elf), "incomplete strict reference configuration")
    current = None
    if current_bin:
        current, current_identity, current_geometry = inspect(pathlib.Path(current_bin), pathlib.Path(current_elf))
        require((current_identity, current_geometry) == (identity, geometry), "strict reference identity/layout")
    check_linked_capsule(binary, symbols, 0x6000, replacement, identity, geometry, current)
    policy = "strict reference" if current_bin else "metadata/vector default"
    print(f"PASS {stem.name}: BIN={len(binary)}, slot headroom={32768-len(binary)}, "
          f"RAM worker={lo:#x}..{hi:#x}, U-mode startup/M-mode SW handler, capsule CRC/SHA/IDs/variant, {policy}")


if __name__ == "__main__":
    check(sys.argv[1], sys.argv[2])
