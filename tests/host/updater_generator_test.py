"""Synthetic ELF/BIN pairs exercise capsule identity/variant binding without SDKs."""
import pathlib
import runpy
import struct
import hashlib
import zlib
from types import SimpleNamespace


def run(root, out):
    module = runpy.run_path(str(root / "tools/embed_updater_image.py"))
    inspect = module["inspect"]
    write = module["write_capsule"]
    out.mkdir(parents=True, exist_ok=True)

    c8_layout = (0x08000000, 65536, 0x08006000, 32768, 0x0800E000, 8192, 0x20000000, 0x4F00, 4096, 2)
    f8_layout = (0x08000000, 225280, 0x08006000, 192512, 0x08035000, 8192, 0x20000000, 0x4F00, 4096, 2)

    def fixture(name, variant, board=0x43323052, layout=c8_layout, layout_id=0x43323041):
        image = bytearray(1024)
        struct.pack_into("<I", image, 0, 0x2000006F)
        struct.pack_into("<I", image, 12, 256)
        struct.pack_into("<I", image, 4 + 36 * 4, 300 if variant == 1 else 256)
        struct.pack_into("<I", image, 4 + 59 * 4, 300 if variant == 2 else 256)
        struct.pack_into("<15I", image, 512, *layout, 256, 0x43323033, board, 1, layout_id)
        names = b"\0g_target_config\0USB_LP_CAN1_RX0_IRQHandler\0USBFS_IRQHandler\0"
        syms = bytes(16) + struct.pack("<IIIBBH", 1, 512, 60, 0x11, 0, 1)
        for symbol, is_active in ((b"USB_LP_CAN1_RX0_IRQHandler", variant == 1), (b"USBFS_IRQHandler", variant == 2)):
            syms += struct.pack("<IIIBBH", names.index(symbol), 300 if is_active else 256,
                                20 if is_active else 0, 0x12 if is_active else 0x22, 0, 1)
        data = bytearray(256) + image
        sym_offset = len(data)
        data += syms
        strings_offset = len(data)
        data += names
        data += bytes((-len(data)) % 4)
        shoff = len(data)
        sections = [bytes(40), struct.pack("<10I", 0, 1, 6, 0, 256, len(image), 0, 0, 4, 0),
                    struct.pack("<10I", 0, 2, 0, 0, sym_offset, len(syms), 3, 1, 4, 16),
                    struct.pack("<10I", 0, 3, 0, 0, strings_offset, len(names), 0, 0, 1, 0)]
        data += b"".join(sections)
        ident = b"\x7fELF\x01\x01\x01" + bytes(9)
        struct.pack_into("<16sHHIIIIIHHHHHH", data, 0, ident, 2, 243, 1, 0, 52, shoff, 0, 52, 32, 1, 40, 4, 0)
        struct.pack_into("<8I", data, 52, 1, 256, 0, 0, len(image), len(image), 5, 4)
        binary, elf = out / (name + ".bin"), out / (name + ".elf")
        binary.write_bytes(image)
        elf.write_bytes(data)
        return binary, elf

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
    assert module["emit"](args) == raw
    args.current_bin, args.current_elf = usbd
    fields = struct.unpack("<10I32s2I32sI", module["emit"](args))
    assert fields[11:14] == (len(a[0]), zlib.crc32(a[0]), hashlib.sha256(a[0]).digest())
    classify = module["classify"]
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
            module["emit"](args)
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
        module["emit"](args)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted incomplete strict reference")
    # CH32V203F8U6 (Monica V2): its own layout tuple and ID, USBD only, and an
    # updater build for one chip refuses the other's bootloader.
    def refused(*call):
        try:
            call[0](*call[1:])
        except ValueError:
            return True
        return False

    lite = fixture("f8-lite", 1, 0x4D4C5632, f8_layout, 0x43323046)
    assert inspect(*lite, "f8")[1] == (0x43323033, 0x4D4C5632, 0x43323046, 1)
    assert inspect(*lite)[2] == (24576, 4096)
    assert refused(inspect, *lite, "c8") and refused(inspect, *fixture("c8-again", 1), "f8")
    assert refused(inspect, *fixture("f8-usbfs", 2, 0x4D4C5632, f8_layout, 0x43323046))
    assert refused(inspect, *fixture("f8-c20a", 1, 0x4D4C5632, f8_layout, 0x43323041))
    assert refused(inspect, *fixture("c8-c20f", 1, 0x43323052, c8_layout, 0x43323046))
    args = SimpleNamespace(bin=lite[0], elf=lite[1], current_bin=None, current_elf=None,
                           variant="usbd", chip="f8", out=out / "f8")
    fields = struct.unpack("<10I32s2I32sI", module["emit"](args))
    assert fields[2:6] == (0x43323033, 0x4D4C5632, 0x43323046, 1) and fields[6:8] == (24576, 4096)
    standard = fixture("f8-std", 1, 0x4D535632, f8_layout, 0x43323046)
    args.current_bin, args.current_elf = standard
    assert refused(module["emit"], args)
    args.current_bin = args.current_elf = None
    args.chip = "c8"
    assert refused(module["emit"], args)
    print("ALL PASS: updater generator default/strict policies, D6 classifier, ELF/BIN, IDs and USB variant refusals, "
          "C8/F8 layouts")
