"""Common Cortex-M updater ELF, capsule and SRAM busy-code inspection."""
import pathlib
import re
import shutil
import struct
import subprocess
from types import SimpleNamespace

from check_platform_capsule import cache_values, check_linked_capsule
from elf32 import read_elf, require
from embed_updater_image import bind_image, inspect_arm, qualified_per_chip


def check_ram_branches(elf, lo, hi):
    objdump = shutil.which("arm-none-eabi-objdump")
    require(objdump is not None, "arm-none-eabi-objdump is required for RAM closure check")
    disassembly = subprocess.check_output([objdump, "-d", str(elf)], text=True)
    for line in disassembly.splitlines():
        insn = re.match(r"\s*([0-9a-f]+):\s+(?:[0-9a-f]{4}\s+)+([a-z.]+)\s+(.*)", line)
        if not insn or not lo <= int(insn[1], 16) < hi:
            continue
        mnemonic, operand = insn[2].split(".")[0], insn[3]
        if mnemonic.startswith("b") and mnemonic not in ("bic", "bics", "bfi", "bfc", "bkpt"):
            direct = re.match(r"([0-9a-f]+)\s+<", operand)
            if direct:
                require(lo <= int(direct[1], 16) < hi, f"SRAM branch leaves SRAM: {line.strip()}")
            else:
                require(mnemonic == "bx" and operand == "lr", f"unresolved SRAM branch: {line.strip()}")
    # Reset must actually install ram_vectors in VTOR, not merely allocate it.
    reset_body = re.search(r"<Reset_Handler>:(.*?)(?=\n[0-9a-f]+ <|\Z)", disassembly, re.S)
    return reset_body[1] if reset_body is not None else ""



def check(directory, target, variant):
    directory = pathlib.Path(directory)
    at32 = target == "at32f405"
    per_chip = cache_values(directory, "AFFINE_").get("AFFINE_PER_CHIP_BOOTLOADER") == "ON"
    name = f"at32f405_bl_updater_{variant}" if at32 else "stm32h503_bl_updater" + ("_keychip" if variant == "keychip" else "")
    if per_chip and at32:
        name = "at32f405_bl_updater"
    stem = directory / name
    data, header, entries, loads = read_elf(stem.with_suffix(".elf"), 40)
    symbols = {name: entry[0] for name, entry in entries.items()}
    binary = stem.with_suffix(".bin").read_bytes()
    request = 0x20019700 if at32 else 0x20007F00
    limit = 233472 if at32 else 40960 if per_chip or variant == "keychip" else 90112
    require(0 < len(binary) <= limit and len(binary) % 16 == 0, "slot/write alignment")
    require(symbols["updater_vectors"] == 0x08006000, "app vector base")
    sp, reset, nmi = struct.unpack_from("<3I", binary)
    require(sp == request == symbols["_estack"] == symbols["__boot_request"], "stack/request reservation")
    require(reset == header[4] == symbols["Reset_Handler"] and reset & 1, "entry/reset vector")
    require(symbols["__updater_image_size"] == len(binary), "BIN extent")
    bind_image(binary, data, loads, 0x08006000, len(binary))
    lo, hi = symbols["__ram_flash_start"], symbols["__ram_flash_end"]
    require(0x20000000 <= symbols["_sdata"] <= lo < hi <= symbols["_edata"], "RAM worker not copied")
    require(0x08006000 <= symbols["_sidata"] < symbols["__updater_load_end"], "RAM worker LMA")
    require(symbols["_ebss"] <= symbols["__stack_bottom"] == request - 4096, "stack overlaps data")
    require(symbols["ram_vectors"] % 512 == 0 and hi <= symbols["ram_vectors"] and
            symbols["ram_vectors"] + 512 <= symbols["_ebss"], "SRAM vector table")
    busy = ("flash_wait", "flash_open", "updater_watchdog", "updater_erase", "updater_program",
            "updater_lock", "NMI_Handler", "fault_halt")
    for function in busy:
        require(lo <= (symbols[function] & ~1) < hi, f"busy/ECC callee outside SRAM: {function}")
    require(nmi == symbols["NMI_Handler"], "NMI vector does not use SRAM handler")
    forbidden = ("HAL_FLASH_", "FLASH_OB", "flash_usd_", "flash_epp_", "flash_fap_", "flash_otp_")
    require(not any(name.startswith(forbidden) for name in symbols), "option/OTP/protection or broad HAL flash code linked")
    body = check_ram_branches(stem.with_suffix(".elf"), lo, hi)
    vtor_store = "e000ed08" in body or ("e000ed00" in body and
                 re.search(r"str\s+r\d+, \[r\d+, #8\]", body) is not None)
    require(vtor_store and f"{symbols['ram_vectors']:08x}" in body,
            "startup does not install SRAM VTOR")
    boot = directory / f"bootloader_{target}"
    if per_chip:
        replacement, identity, geometry = qualified_per_chip(SimpleNamespace(
            target=target, bin=boot.with_suffix(".bin"), elf=boot.with_suffix(".elf"), variant=variant))
        check_linked_capsule(binary, symbols, 0x08006000, replacement, identity, geometry, None)
        print(f"PASS {name}: BIN={len(binary)}, slot={limit}, headroom={limit-len(binary)}, SRAM={lo:#x}..{hi:#x}")
        return
    replacement, identity, geometry = inspect_arm(boot.with_suffix(".bin"), boot.with_suffix(".elf"), target)
    require(identity[3] == (2 if variant == "otghs" else 1), "USB variant")
    if not at32:
        require((identity[2] == 0x48354B43) == (variant == "keychip"), "H503 layout/name")
    prefix = "AFFINE_AT32_UPDATER_" if at32 else "AFFINE_H503_UPDATER_"
    cache = cache_values(directory, prefix)
    current_bin, current_elf = (cache.get(prefix + "CURRENT_" + suffix, "") for suffix in ("BIN", "ELF"))
    require(bool(current_bin) == bool(current_elf), "incomplete strict configuration")
    current = None
    if current_bin:
        current, current_ids, current_geometry = inspect_arm(pathlib.Path(current_bin), pathlib.Path(current_elf), target)
        require((current_ids, current_geometry) == (identity, geometry), "strict reference identity")
    check_linked_capsule(binary, symbols, 0x08006000, replacement, identity, geometry, current)
    print(f"PASS {name}: BIN={len(binary)}, headroom={limit-len(binary)}, "
          f"RAM busy/NMI closure={lo:#x}..{hi:#x}, SRAM vectors={symbols['ram_vectors']:#x}, "
          f"capsule CRC/SHA/IDs/layout/variant, {'strict' if current_bin else 'default'}")
