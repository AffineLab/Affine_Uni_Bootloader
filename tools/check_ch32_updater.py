#!/usr/bin/env python3
"""Inspect the CH32 updater ELF/BIN/capsule and RAM flash-worker placement."""
import hashlib
import pathlib
import re
import runpy
import struct
import sys
import zlib


def check(directory, variant):
    """variant: usbd or usbfs (WeAct C8), or a Monica V2 board name (F8U6, USBD)."""
    directory = pathlib.Path(directory)
    chip = "f8" if variant in ("monica_lite_v2", "monica_std_v2") else "c8"
    usb = 1 if chip == "f8" else {"usbd": 1, "usbfs": 2}[variant]
    root = pathlib.Path(__file__).resolve().parents[1]
    helpers = runpy.run_path(str(root / "tools/check_ch32.py"))
    require = helpers["require"]
    stem = directory / f"ch32v203_bl_updater_{variant}"
    symbols, loads = helpers["elf_symbols"](stem.with_suffix(".elf"))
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
    payload_offset = symbols["g_updater_image"] - 0x6000
    payload = binary[payload_offset:payload_offset + 24576]
    header_offset = symbols["g_updater_header"] - 0x6000
    raw = binary[header_offset:header_offset + 116]
    fields = struct.unpack("<10I32s2I32sI", raw)
    require(len(payload) == 24576 and fields[:2] == (0x55424641, 2), "capsule header/payload")
    require(zlib.crc32(raw[:-4] + bytes(4)) == fields[-1], "capsule header CRC")
    boot = (directory / "bootloader_ch32v203.bin").read_bytes()
    inspect = runpy.run_path(str(root / "tools/embed_updater_image.py"))["inspect"]
    identity = inspect(
        directory / "bootloader_ch32v203.bin", directory / "bootloader_ch32v203.elf", chip)[1]
    require(fields[2:6] == identity and fields[5] == usb, "capsule identity/variant")
    require(fields[6:9] == (24576, 4096, len(boot)), "capsule geometry")
    require(payload == boot + b"\xff" * (24576 - len(boot)), "embedded bootloader mismatch")
    require(fields[9] == zlib.crc32(payload) and fields[10] == hashlib.sha256(payload).digest(), "payload CRC/SHA")
    cache = dict(re.findall(r"^(AFFINE_CH32_UPDATER_CURRENT_(?:BIN|ELF)):FILEPATH=(.*)$",
                            (directory / "CMakeCache.txt").read_text(encoding="utf-8"), re.M))
    current_bin = cache.get("AFFINE_CH32_UPDATER_CURRENT_BIN", "")
    current_elf = cache.get("AFFINE_CH32_UPDATER_CURRENT_ELF", "")
    require(bool(current_bin) == bool(current_elf), "incomplete strict reference configuration")
    if current_bin:
        current, current_identity, geometry = inspect(pathlib.Path(current_bin), pathlib.Path(current_elf), chip)
        require(current_identity == identity and geometry == (24576, 4096), "strict reference identity/layout")
        require(fields[11:14] == (len(current), zlib.crc32(current), hashlib.sha256(current).digest()),
                "strict reference fingerprint")
    else:
        require(fields[11:14] == (0, 0, bytes(32)), "default policy must omit current fingerprint")
    policy = "strict reference" if current_bin else "metadata/vector default"
    print(f"PASS {stem.name}: BIN={len(binary)}, slot headroom={32768-len(binary)}, "
          f"RAM worker={lo:#x}..{hi:#x}, U-mode startup/M-mode SW handler, capsule CRC/SHA/IDs/variant, {policy}")


if __name__ == "__main__":
    check(sys.argv[1], sys.argv[2])
