#!/usr/bin/env python3
"""Check CH32 ELF/BIN layout, startup vectors, request reservation and safety symbols."""
import pathlib
import re
import struct
import sys

from elf32 import elf_addresses, require


def check_startup(source):
    """Require MPP=M before the SDK startup's mret into main."""
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    require("handle_reset:" in source, "missing SDK reset handler")
    reset = source.split("handle_reset:", 1)[1]
    writes = list(re.finditer(r"^\s*csrw\s+mstatus\s*,.*$", reset, re.M))
    values = list(re.finditer(
        r"^\s*li\s+t0,\s*(0x[0-9a-fA-F]+|[0-9]+)\s*\n\s*csrw\s+mstatus,\s*t0\b",
        reset, re.M))
    mret = re.search(r"^\s*mret\s*$", reset, re.M)
    require(len(writes) == 1 and len(values) == 1 and mret is not None,
            "unexpected startup mstatus/mret sequence")
    require(int(values[0][1], 0) == 0x1888 and values[0].end() < mret.start(),
            "startup must write mstatus=0x1888 (MPP=M) before mret into main")


def check(directory):
    stem = pathlib.Path(directory) / "bootloader_ch32v203"
    check_startup((pathlib.Path(directory) / "ch32-sdk-adapted/startup.S").read_text(encoding="utf-8"))
    symbols, loads = elf_addresses(stem.with_suffix(".elf"), 243)
    binary = stem.with_suffix(".bin").read_bytes()
    base = 0x00000000
    require(symbols["_start"] == base, "entry not at SDK zero alias")
    require(symbols["_vector_base"] == base + 4, "SDK vector offset changed")
    require(struct.unpack_from("<I", binary, 4)[0] == base, "vector 0 is not _start")
    elf_entry = struct.unpack_from("<I", stem.with_suffix(".elf").read_bytes(), 24)[0]
    require(elf_entry == base, "ELF entry mismatch")
    require(0 < len(binary) <= 24576, "24 KiB BIN limit exceeded")
    require(symbols["__flash_end"] == base + len(binary), "load footprint differs from BIN")
    for address, length in loads:
        require(base <= address < address + length <= base + 24576,
                "ELF load outside boot execution alias")
    require(symbols["__boot_request"] == 0x20004F00, "request reservation mismatch")
    require(0x20000000 <= symbols["_ebss"] <= symbols["_susrstack"] <
            symbols["_eusrstack"] == 0x20004F00, "RAM/stack/request overlap")
    forbidden = ("FLASH_OB", "FLASH_ReadOutProtection", "FLASH_EnableWriteProtection",
                 "FLASH_EraseOptionBytes", "FLASH_ProgramOptionByteData",
                 "FLASH_Unlock_Fast", "FLASH_ROM_WRITE")
    require(not any(name.startswith(forbidden) for name in symbols),
            "unexpected option/protection function linked")
    print(f"PASS CH32: entry={base:#010x}, mtvec table={base + 4:#010x}, "
          f"mstatus=0x1888 (MPP=M), BIN={len(binary)}, headroom={24576 - len(binary)}, "
          f"RAM bss end={symbols['_ebss']:#010x}, "
          f"stack={symbols['_susrstack']:#010x}..{symbols['_eusrstack']:#010x}, "
          f"request={symbols['__boot_request']:#010x}")


if __name__ == "__main__":
    check(sys.argv[1])
