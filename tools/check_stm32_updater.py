#!/usr/bin/env python3
"""Inspect the shared-engine STM32F072 and STM32G431 updater applications."""

import argparse
import pathlib
import re
import subprocess
import struct

from check_platform_capsule import cache_values, check_capsule
from embed_platform_updater import stm32
from embed_updater_image import arm_elf, require


def check(directory, target, board, transport):
    f072 = target == "stm32f072"
    name = f"stm32f072_bl_updater_{board}_{transport}" if f072 else "g431_bl_updater"
    prefix = "AFFINE_F072_UPDATER_" if f072 else "AFFINE_G431_UPDATER_"
    slot = 0x19800 if f072 else 0x17000
    request = 0x20003F00 if f072 else 0x20007F00
    stem = directory / name
    elf = stem.with_suffix(".elf")
    data, head, entries, loads = arm_elf(elf)
    s = {key: value[0] for key, value in entries.items()}
    image = stem.with_suffix(".bin").read_bytes()
    require(0 < len(image) <= slot and len(image) == s["__updater_image_size"], "updater exceeds slot or ELF size")
    vectors = 192 if f072 else 64
    require(entries["updater_vectors"][:2] == (0x08006000, vectors), "app vector table")
    stack, reset, nmi, fault = struct.unpack_from("<4I", image)
    require(stack == request == s["__boot_request"] and reset == head[4] == s["Reset_Handler"] and reset & 1,
            "entry vectors or request reservation")
    require(nmi == s["NMI_Handler"] and fault == s["fault_halt"], "NMI/fault vectors")
    for ph in loads:
        offset = ph[3] - 0x08006000
        require(0 <= offset < offset + ph[4] <= len(image) and
                data[ph[1]:ph[1] + ph[4]] == image[offset:offset + ph[4]], "ELF/BIN load mismatch")
    lo, hi = s["__ram_flash_start"], s["__ram_flash_end"]
    require((0x200000C0 if f072 else 0x20000000) <= s["_sdata"] <= lo < hi <= s["_edata"] and
            s["_ebss"] <= s["__stack_bottom"] == request - 4096, "RAM boundaries")
    for function in ("wait_idle", "erase_page", "program_page", "updater_watchdog", "NMI_Handler", "fault_halt"):
        addresses = [address for name, address in s.items() if name == function or name.startswith(function + ".")]
        require(addresses and all(lo <= address & ~1 < hi for address in addresses), f"{function} outside SRAM")
    require(not any(k.startswith(("HAL_FLASH_", "FLASH_OB", "rom_loader")) for k in s), "unexpected flash/ROM path")
    dis = subprocess.check_output(["arm-none-eabi-objdump", "-d", str(elf)], text=True)
    for line in dis.splitlines():
        insn = re.match(r"\s*([0-9a-f]+):\s+(?:[0-9a-f]{4}\s+)+([a-z.]+)\s+(.*)", line)
        if not insn or not lo <= int(insn[1], 16) < hi:
            continue
        mnemonic = insn[2].split(".")[0]
        if mnemonic.startswith("b") and mnemonic not in {"bic", "bics", "bfi", "bfc", "bkpt"}:
            branch = re.match(r"([0-9a-f]+)\s+<", insn[3])
            require((branch and lo <= int(branch[1], 16) < hi) or
                    (mnemonic == "bx" and insn[3] == "lr"), f"unsafe SRAM branch: {line}")
    startup = re.search(r"<Reset_Handler>:(.*?)(?=\n[0-9a-f]+ <|\Z)", dis, re.S)[1]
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
    h, payload = (s[key] - 0x08006000 for key in ("g_updater_header", "g_updater_image"))
    check_capsule(image[h:h + 116], image[payload:payload + geometry[0]], replacement, identity, geometry, current)
    print(f"PASS {name}: BIN={len(image)}, slot={slot}, headroom={slot-len(image)}, SRAM={lo:#x}..{hi:#x}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=pathlib.Path)
    parser.add_argument("target", choices=("stm32g431", "stm32f072"))
    parser.add_argument("--board", choices=("monica", "monica_lite_r1"))
    parser.add_argument("--transport", choices=("usb", "uart", "dual"))
    args = parser.parse_args()
    check(args.directory, args.target, args.board, args.transport)
