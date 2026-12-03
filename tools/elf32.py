"""Read symbols and file-backed load segments from little-endian ELF32."""

import struct


def require(ok, message):
    if not ok:
        raise ValueError(message)


def read_elf(path, machine):
    data = path.read_bytes()
    require(data[:7] == b"\x7fELF\x01\x01\x01", "expected little-endian ELF32")
    header = struct.unpack_from("<16sHHIIIIIHHHHHH", data)
    require(header[2] == machine, f"expected ELF machine {machine}")
    sections = [struct.unpack_from("<10I", data, header[6] + i * header[11])
                for i in range(header[12])]
    symbols = {}
    for section in sections:
        if section[1] != 2:  # SHT_SYMTAB
            continue
        strings = sections[section[6]]
        names = data[strings[4]:strings[4] + strings[5]]
        for offset in range(section[4], section[4] + section[5], section[9]):
            name, value, size, info, _, _ = struct.unpack_from("<IIIBBH", data, offset)
            symbols[names[name:].split(b"\0", 1)[0].decode()] = (value, size, info)
    loads = [struct.unpack_from("<8I", data, header[5] + i * header[9])
             for i in range(header[10])]
    return data, header, symbols, [p for p in loads if p[0] == 1 and p[4]]


def elf_addresses(path, machine):
    _, _, symbols, loads = read_elf(path, machine)
    return {name: entry[0] for name, entry in symbols.items()}, [(p[3], p[4]) for p in loads]
