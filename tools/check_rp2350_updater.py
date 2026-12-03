#!/usr/bin/env python3
"""Check RP2350 updater slot, image definition, recovery block and SRAM workers."""

import argparse
import pathlib

from check_platform_capsule import cache_values, check_linked_capsule
from check_rp2350 import check
from elf32 import elf_addresses, require
from embed_updater_image import rp2350


def inspect(directory, board):
    base, end = 0x10008000, 0x101FE000
    stem = directory / "blupdater" / f"rp2350_bl_updater_{board}"
    check(stem, base, end, 0x10007F00)
    symbols, _ = elf_addresses(stem.with_suffix(".elf"), 40)
    lo, hi = symbols["__data_start__"], symbols["__data_end__"]
    for function in ("erase_sector", "program_page", "flash_range_erase", "flash_range_program"):
        require(lo <= (symbols[function] & ~1) < hi, f"{function} is outside copied SRAM")
    original = directory / "bootloader_rp2350"
    replacement = original.with_suffix(".bin").read_bytes()
    identity, geometry = rp2350(replacement, original.with_suffix(".elf"), board)
    cache = cache_values(directory, "AFFINE_RP2350_UPDATER_")
    current = None
    if cache.get("AFFINE_RP2350_UPDATER_CURRENT_BIN"):
        current = pathlib.Path(cache["AFFINE_RP2350_UPDATER_CURRENT_BIN"]).read_bytes()
        current_elf = pathlib.Path(cache["AFFINE_RP2350_UPDATER_CURRENT_ELF"])
        require(rp2350(current, current_elf, board) == (identity, geometry), "strict reference identity")
    image = stem.with_suffix(".bin").read_bytes()
    check_linked_capsule(image, symbols, base, replacement, identity, geometry, current)
    print(f"PASS {stem.name}: BIN={len(image)}, slot={end-base}, headroom={end-base-len(image)}, SRAM={lo:#x}..{hi:#x}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=pathlib.Path)
    parser.add_argument("board", choices=("pico2", "rp2354"))
    args = parser.parse_args()
    inspect(args.directory, args.board)
