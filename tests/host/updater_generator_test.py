"""Synthetic ELF/BIN pairs for capsule identity, layout and variant checks."""

import hashlib
import struct
import zlib
from types import SimpleNamespace

import embed_updater_image as capsule
from boot_ids import identity as ids


def elf_fixture(stem, image, machine, base, entry, symbols):
    strings = bytearray(1)
    table = bytearray(16)
    for name, value, size, info in symbols:
        table += struct.pack("<IIIBBH", len(strings), value, size, info, 0, 1)
        strings += name + b"\0"
    data = bytearray(256) + image
    sym_offset = len(data)
    data += table
    str_offset = len(data)
    data += strings
    data += bytes(-len(data) % 4)
    shoff = len(data)
    data += bytes(40)
    data += struct.pack("<10I", 0, 1, 6, base, 256, len(image), 0, 0, 4, 0)
    data += struct.pack("<10I", 0, 2, 0, 0, sym_offset, len(table), 3, 1, 4, 16)
    data += struct.pack("<10I", 0, 3, 0, 0, str_offset, len(strings), 0, 0, 1, 0)
    ident = b"\x7fELF\x01\x01\x01" + bytes(9)
    struct.pack_into("<16sHHIIIIIHHHHHH", data, 0, ident, 2, machine, 1, entry,
                     52, shoff, 0, 52, 32, 1, 40, 4, 0)
    struct.pack_into("<8I", data, 52, 1, 256, base, base, len(image), len(image), 5, 4)
    binary, elf = stem.with_suffix(".bin"), stem.with_suffix(".elf")
    binary.write_bytes(image)
    elf.write_bytes(data)
    return binary, elf


def check_ch32(out):
    inspect = capsule.inspect
    write = capsule.write_capsule
    out.mkdir(parents=True, exist_ok=True)

    def fixture(name, variant, board=ids("usbd", True)[1]):
        image = bytearray(1024)
        struct.pack_into("<I", image, 0, 0x2000006F)
        struct.pack_into("<I", image, 12, 256)
        struct.pack_into("<I", image, 4 + 36 * 4, 300 if variant == 1 else 256)
        struct.pack_into("<I", image, 4 + 59 * 4, 300 if variant == 2 else 256)
        struct.pack_into("<15I", image, 512, 0x08000000, 65536, 0x08006000, 32768,
                         0x0800E000, 8192, 0x20000000, 0x4F00, 4096, 2, 256,
                         ids("usbd", True)[0], board, 1, ids("usbd", True)[2])
        symbols = [(b"g_target_config", 512, 60, 0x11)]
        for symbol, active in ((b"USB_LP_CAN1_RX0_IRQHandler", variant == 1),
                               (b"USBFS_IRQHandler", variant == 2)):
            symbols.append((symbol, 300 if active else 256, 20 if active else 0, 0x12 if active else 0x22))
        return elf_fixture(out / name, image, 243, 0, 0, symbols)

    usbd = fixture("usbd", 1)
    usbfs = fixture("usbfs", 2)
    a = inspect(*usbd)
    b = inspect(*usbfs)
    assert a[1][3] == 1 and b[1][3] == 2
    raw = write(a[0], None, a[1], a[2], out / "capsule")
    fields = struct.unpack("<10I32s2I32sI", raw)
    assert fields[1] == 2 and fields[11:14] == (0, 0, bytes(32))
    assert zlib.crc32(raw[:-4] + bytes(4)) == fields[-1]
    args = SimpleNamespace(bin=usbd[0], elf=usbd[1], current_bin=None, current_elf=None,
                           variant="usbd", out=out / "default")
    assert capsule.emit(args) == raw
    args.current_bin, args.current_elf = usbd
    fields = struct.unpack("<10I32s2I32sI", capsule.emit(args))
    assert fields[11:14] == (len(a[0]), zlib.crc32(a[0]), hashlib.sha256(a[0]).digest())
    classify = capsule.classify
    assert classify(a[0]) == 1 and classify(b[0]) == 2
    for garbage in (bytes(256), b"\xff" * 256, b"\x39\xe3" * 128):
        assert classify(garbage) == 0
    for index, value in ((0, 0xFFFFFFFF), (2, 1), (3, 0xFFFFFFFF), (37, 256), (60, 302)):
        broken = bytearray(a[0])
        struct.pack_into("<I", broken, index * 4, value)
        assert classify(broken) == 0
    compressed = bytearray(a[0])
    struct.pack_into("<I", compressed, 0, 0xA201)
    assert classify(compressed) == 1
    # emit must refuse a current reference of another variant or identity.
    args = SimpleNamespace(bin=usbd[0], elf=usbd[1], current_bin=usbfs[0], current_elf=usbfs[1], variant="usbd", out=out / "bad")
    for current in (usbfs, fixture("wrong-board", 1, 123)):
        args.current_bin, args.current_elf = current
        try:
            capsule.emit(args)
        except ValueError:
            pass
        else:
            raise AssertionError("accepted mismatched current identity/variant")
    bad = bytearray(usbd[0].read_bytes())
    bad[700] ^= 1
    usbd[0].write_bytes(bad)
    try:
        inspect(*usbd)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted mismatched ELF/BIN")
    args.current_bin, args.current_elf = usbd[0], None
    try:
        capsule.emit(args)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted incomplete strict reference")
    print("ALL PASS: updater generator default/strict policies, D6 classifier, ELF/BIN, IDs and USB variant refusals")


def check_arm(out):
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
                      0x20000000, 104448, 2048, 4, 256, *ids("otgfs1", True)[:2], 1, ids("otgfs1", True)[2])
        else:
            config = (0x08000000, 131072, 0x08006000, 40960 if keychip else 90112,
                      0x0801C000, 16384, 0x20000000, 32768, 8192, 16, 256,
                      *ids("keychip" if keychip else "linnea", True)[:2], 1,
                      ids("keychip" if keychip else "linnea", True)[2])
        struct.pack_into("<15I", image, 512, *config)
        symbols = [
            (b"g_target_config", 0x08000200, 60, 0x12),
            (b"Reset_Handler", 0x08000181, 16, 0x12),
            (b"OTGFS1_IRQHandler", struct.unpack_from("<I", image, 83 * 4)[0], 16, 0x12),
            (b"OTGHS_IRQHandler", struct.unpack_from("<I", image, 93 * 4)[0], 16, 0x12),
        ]
        binary, elf = elf_fixture(out / name, image, 40, 0x08000000, 0x08000181, symbols)
        return SimpleNamespace(target=target, variant=variant, bin=binary, elf=elf,
                               current_bin=None, current_elf=None, out=out / name)

    fs = fixture("fs", "at32f405", "otgfs1")
    hs = fixture("hs", "at32f405", "otghs")
    linnea = fixture("linnea", "stm32h503", "linnea")
    keychip = fixture("keychip", "stm32h503", "keychip", True)
    for args in (fs, hs, linnea, keychip):
        raw = capsule.emit(args)
        fields = struct.unpack("<10I32s2I32sI", raw)
        assert fields[11:14] == (0, 0, bytes(32))
        args.current_bin, args.current_elf = args.bin, args.elf
        fields = struct.unpack("<10I32s2I32sI", capsule.emit(args))
        image = args.bin.read_bytes()
        assert fields[11:14] == (len(image), zlib.crc32(image), hashlib.sha256(image).digest())
    for args, other in ((fs, hs), (linnea, keychip), (keychip, linnea), (fs, linnea)):
        args.current_bin, args.current_elf = other.bin, other.elf
        try:
            capsule.emit(args)
        except ValueError:
            pass
        else:
            raise AssertionError("accepted incompatible current reference")
    keychip.current_bin = keychip.current_elf = None
    keychip.variant = "linnea"
    try:
        capsule.emit(keychip)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted Keychip payload under Linnea name")
    broken = bytearray(fs.bin.read_bytes())
    broken[700] ^= 1
    fs.bin.write_bytes(broken)
    try:
        capsule.inspect_arm(fs.bin, fs.elf, fs.target)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted unrelated ELF/BIN")
    print("ALL PASS: Arm capsules, default/strict, IRQ variants, board/layout refusal, ELF/BIN binding")
