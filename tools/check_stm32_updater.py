#!/usr/bin/env python3
"""Inspect the shared-engine STM32F072 and STM32G431 updater applications."""

import argparse
import pathlib
import re
import struct

from check_arm_updater import check_ram_branches
from check_platform_capsule import cache_values, check_linked_capsule
from elf32 import read_elf, require
from embed_updater_image import bind_image, stm32


def check(directory, target, board, transport):
    f072 = target == "stm32f072"
    name = f"stm32f072_bl_updater_{board}_{transport}" if f072 else "g431_bl_updater"
    prefix = "AFFINE_F072_UPDATER_" if f072 else "AFFINE_G431_UPDATER_"
    slot = 0x19800 if f072 else 0x17000
    request = 0x20003F00 if f072 else 0x20007F00
    stem = directory / name
    elf = stem.with_suffix(".elf")
    data, head, entries, loads = read_elf(elf, 40)
    s = {key: value[0] for key, value in entries.items()}
    image = stem.with_suffix(".bin").read_bytes()
    require(0 < len(image) <= slot and len(image) == s["__updater_image_size"], "updater exceeds slot or ELF size")
    vectors = 192 if f072 else 64
    require(entries["updater_vectors"][:2] == (0x08006000, vectors), "app vector table")
    stack, reset, nmi, fault = struct.unpack_from("<4I", image)
    require(stack == request == s["__boot_request"] and reset == head[4] == s["Reset_Handler"] and reset & 1,
            "entry vectors or request reservation")
    require(nmi == s["NMI_Handler"] and fault == s["fault_halt"], "NMI/fault vectors")
    bind_image(image, data, loads, 0x08006000, len(image))
    lo, hi = s["__ram_flash_start"], s["__ram_flash_end"]
    require((0x200000C0 if f072 else 0x20000000) <= s["_sdata"] <= lo < hi <= s["_edata"] and
            s["_ebss"] <= s["__stack_bottom"] == request - 4096, "RAM boundaries")
    for function in ("wait_idle", "erase_page", "program_page", "updater_watchdog", "NMI_Handler", "fault_halt"):
        addresses = [address for name, address in s.items() if name == function or name.startswith(function + ".")]
        require(addresses and all(lo <= address & ~1 < hi for address in addresses), f"{function} outside SRAM")
    require(not any(k.startswith(("HAL_FLASH_", "FLASH_OB", "rom_loader")) for k in s), "unexpected flash/ROM path")
    startup = check_ram_branches(elf, lo, hi)
    if f072:
        require("40010000" in startup and re.search(r"cmp\s+r\d+, #48\b", startup) and s["_sdata"] == 0x200000C0,
                "startup must install and remap the 48 SRAM vectors")
    else:
        require(s["ram_vectors"] % 512 == 0 and s["ram_vectors"] + 512 <= s["_ebss"] and
                f"{s['ram_vectors']:08x}" in startup and
                ("e000ed08" in startup or "e000ed00" in startup), "startup must install SRAM VTOR")
    cache = cache_values(directory, "AFFINE_")
    override = cache.get("AFFINE_G431_BL_UPDATER_IMAGE")
    boot = directory / f"bootloader_{target}"
    if f072 and board == "monica_lite_r1":
        replacement = (directory / "bootloader_stm32f072_stamped.bin").read_bytes()
    else:
        replacement = (pathlib.Path(override) if override else boot.with_suffix(".bin")).read_bytes()
    identity, geometry = stm32(replacement, None if override else boot.with_suffix(".elf"), target, board, transport)
    current = None
    if cache.get(prefix + "CURRENT_BIN"):
        current = pathlib.Path(cache[prefix + "CURRENT_BIN"]).read_bytes()
        current_elf = cache.get(prefix + "CURRENT_ELF")
        require(stm32(current, pathlib.Path(current_elf) if current_elf else None, target, board, transport) ==
                (identity, geometry), "strict reference identity")
    check_linked_capsule(image, s, 0x08006000, replacement, identity, geometry, current)
    print(f"PASS {name}: BIN={len(image)}, slot={slot}, headroom={slot-len(image)}, SRAM={lo:#x}..{hi:#x}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=pathlib.Path)
    parser.add_argument("target", choices=("stm32g431", "stm32f072"))
    parser.add_argument("--board", choices=("monica", "monica_lite_r1"))
    parser.add_argument("--transport", choices=("usb", "uart", "dual"))
    args = parser.parse_args()
    check(args.directory, args.target, args.board, args.transport)
