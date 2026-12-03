"""Cortex-M capsule identity, layout and USB binding with synthetic ELF/BINs."""
import hashlib
import pathlib
import runpy
import struct
from types import SimpleNamespace
import zlib


def run(root, out):
    module = runpy.run_path(str(root / "tools/embed_updater_image.py"))
    out.mkdir(parents=True, exist_ok=True)

    def fixture(name, target, variant, keychip=False):
        image = bytearray(1024)
        at32 = target == "at32f405"
        ram_end = 0x20019700 if at32 else 0x20007F00
        struct.pack_into("<3I", image, 0, ram_end, 0x08000181, 0x080001A1)
        for index in (83, 93):
            struct.pack_into("<I", image, index * 4, 0x080001A1)
        if at32:
            struct.pack_into("<I", image, (83 if variant == "otgfs1" else 93) * 4, 0x080001C1)
            config = (0x08000000, 262144, 0x08006000, 233472, 0x0803F000, 4096,
                      0x20000000, 104448, 2048, 4, 256, 0x41343035, 0x41343052, 1, 0x41343041)
        else:
            config = (0x08000000, 131072, 0x08006000, 40960 if keychip else 90112,
                      0x0801C000, 16384, 0x20000000, 32768, 8192, 16, 256,
                      0x48353033, 0x4B434835 if keychip else 0x4C504835, 1,
                      0x48354B43 if keychip else 0x48353041)
        struct.pack_into("<15I", image, 512, *config)
        names = b"\0g_target_config\0Reset_Handler\0OTGFS1_IRQHandler\0OTGHS_IRQHandler\0"
        syms = bytes(16)
        for symbol, value, size in ((b"g_target_config", 0x08000200, 60),
                                    (b"Reset_Handler", 0x08000181, 16),
                                    (b"OTGFS1_IRQHandler", struct.unpack_from("<I", image, 83 * 4)[0], 16),
                                    (b"OTGHS_IRQHandler", struct.unpack_from("<I", image, 93 * 4)[0], 16)):
            syms += struct.pack("<IIIBBH", names.index(symbol), value, size, 0x12, 0, 1)
        data = bytearray(256) + image
        sym_offset = len(data)
        data += syms
        str_offset = len(data)
        data += names
        data += bytes(-len(data) % 4)
        shoff = len(data)
        data += bytes(40)
        data += struct.pack("<10I", 0, 1, 6, 0x08000000, 256, len(image), 0, 0, 4, 0)
        data += struct.pack("<10I", 0, 2, 0, 0, sym_offset, len(syms), 3, 1, 4, 16)
        data += struct.pack("<10I", 0, 3, 0, 0, str_offset, len(names), 0, 0, 1, 0)
        ident = b"\x7fELF\x01\x01\x01" + bytes(9)
        struct.pack_into("<16sHHIIIIIHHHHHH", data, 0, ident, 2, 40, 1, 0x08000181,
                         52, shoff, 0, 52, 32, 1, 40, 4, 0)
        struct.pack_into("<8I", data, 52, 1, 256, 0x08000000, 0x08000000, len(image), len(image), 5, 4)
        binary, elf = out / (name + ".bin"), out / (name + ".elf")
        binary.write_bytes(image)
        elf.write_bytes(data)
        return SimpleNamespace(target=target, variant=variant, bin=binary, elf=elf,
                               current_bin=None, current_elf=None, out=out / name)

    fs = fixture("fs", "at32f405", "otgfs1")
    hs = fixture("hs", "at32f405", "otghs")
    linnea = fixture("linnea", "stm32h503", "linnea")
    keychip = fixture("keychip", "stm32h503", "keychip", True)
    for args in (fs, hs, linnea, keychip):
        raw = module["emit"](args)
        fields = struct.unpack("<10I32s2I32sI", raw)
        assert fields[11:14] == (0, 0, bytes(32))
        args.current_bin, args.current_elf = args.bin, args.elf
        fields = struct.unpack("<10I32s2I32sI", module["emit"](args))
        image = args.bin.read_bytes()
        assert fields[11:14] == (len(image), zlib.crc32(image), hashlib.sha256(image).digest())
    for args, other in ((fs, hs), (linnea, keychip), (keychip, linnea), (fs, linnea)):
        args.current_bin, args.current_elf = other.bin, other.elf
        try:
            module["emit"](args)
        except ValueError:
            pass
        else:
            raise AssertionError("accepted incompatible current reference")
    keychip.current_bin = keychip.current_elf = None
    keychip.variant = "linnea"
    try:
        module["emit"](keychip)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted Keychip payload under Linnea name")
    broken = bytearray(fs.bin.read_bytes())
    broken[700] ^= 1
    fs.bin.write_bytes(broken)
    try:
        module["inspect_arm"](fs.bin, fs.elf, fs.target)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted unrelated ELF/BIN")
    print("ALL PASS: Arm capsules, default/strict, IRQ variants, board/layout refusal, ELF/BIN binding")
