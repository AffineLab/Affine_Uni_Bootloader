"""Host checks of guard profiles, Keychip policy and compact record slots."""

import struct

import provision
from patch_boot_guard import body_sum, lite_trailer


def expect_refusal(image, board, **kwargs):
    try:
        provision.stamp(image, board, **kwargs)
    except ValueError:
        return
    raise AssertionError(f"provisioned forbidden {board} profile")


def check_provision_review():
    chip, offset = provision.CHIPS["stm32f072"]
    f072 = bytearray(b"\xff" * 0x6000)
    f072[offset:offset + 64] = provision.placeholder(chip)
    profile = provision.F072_PROFILE
    f072[profile:profile + 4] = b"FRZ2"
    f072[-16:-12] = b"GRD2"
    f072 = lite_trailer(f072)
    expect_refusal(f072, "monica_lite_r1", board_id=0x12345678)
    expect_refusal(f072, "monica", board_id=provision.BOARDS["monica_lite_r1"][1])
    lite = provision.stamp(f072, "monica_lite_r1")
    assert lite[profile:profile + 8] == b"FRZ2LITE"
    expect_refusal(lite, "monica")
    expect_refusal(lite[:offset] + provision.placeholder(chip) + lite[offset + 64:], "monica")
    custom = provision.stamp(f072, "monica", board_id=0x12345678)
    assert custom[profile:profile + 8] == b"FRZ2MONC"
    assert struct.unpack_from("<I", custom, offset + 8)[0] == 0x12345678

    chip, offset = provision.CHIPS["stm32h503"]
    h503 = bytearray(0x800)
    h503[offset:offset + 64] = provision.placeholder(chip)
    h503[offset + 64:offset + 72] = b"KCP1\0\0\0\0"
    expect_refusal(h503, "keychip")
    h503[offset + 68] = 1
    assert provision.record_offset(provision.stamp(h503, "keychip"), "stm32h503", allow_stamped=True) == offset

    chip, _ = provision.CHIPS["stm32g431"]
    start = 0x3b8
    g431 = bytearray(2048)
    g431[start:start + 64] = provision.placeholder(chip)
    struct.pack_into("<III", g431, 0x1d8, 0x44524147, len(g431) - start, body_sum(g431[start:]))
    stamped = provision.stamp(g431, "mai")
    assert provision.record_offset(stamped, "stm32g431", allow_stamped=True) == start
    assert struct.unpack_from("<I", stamped, 0x1e0)[0] == body_sum(stamped[start:])
