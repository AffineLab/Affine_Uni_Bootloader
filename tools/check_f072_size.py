"""Check the flash body allowance independently of trailer BIN padding."""

import pathlib
import sys

from elf32 import elf_addresses, require


def check(elf):
    symbols, loads = elf_addresses(elf, 40)
    body_end = symbols["__guard_body_end"]
    trailer = symbols["__guard_trailer_start"]
    require(0x08000800 < body_end <= trailer == 0x08005FF0, "F072 body overlaps or misplaces the guard trailer")
    for base, length in loads:
        require(base + length <= body_end or (base, length) == (trailer, 16),
                "unexpected F072 load beyond the declared body")
    free = trailer - body_end
    print(f"F072 body headroom: {free} bytes ({body_end:#010x}..{trailer:#010x})")
    if free < 1024:
        print("F072 body headroom is below 1024 bytes", file=sys.stderr)


if __name__ == "__main__":
    check(pathlib.Path(sys.argv[1]))
