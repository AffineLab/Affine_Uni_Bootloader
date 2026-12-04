"""Host access to the firmware ID registry and historical USB identities."""

from pathlib import Path
import re
import struct
import zlib


_header = Path(__file__).resolve().parents[1] / "include" / "boot_target_ids.h"
IDS = {name: int(value, 0) for name, value in re.findall(
    r"^#define ([A-Z0-9_]+) (0x[0-9A-Fa-f]+|[0-9]+)U?L?\b", _header.read_text(encoding="ascii"), re.M)}
USB_VID = IDS["BOOT_USB_VID"]
USB_PID = IDS["BOOT_USB_PID"]

# Preset names also identify the board tuple in inspection/provisioning tools.
# The values are suffixes of names in boot_target_ids.h, rather than ID copies.
PRESETS = {
    "mai": ("stm32g431", "MAI_G431", "G431_A"),
    "linnea": ("stm32h503", "LP_H503", "H503_A"),
    "keychip": ("stm32h503", "KEYCHIP_H503", "H503_KEYCHIP"),
    "monica": ("stm32f072", "MONICA_NFC", "F072_A"),
    "monica_lite_r1": ("stm32f072", "MONICA_LITE_R1", "F072_A"),
    "otgfs1": ("at32f405", "A405_REF", "A405_A"),
    "otghs": ("at32f405", "A405_REF", "A405_A"),
    "pico2": ("rp2350", "R235_PICO2", "R235_A"),
    "rp2354": ("rp2350", "R235_RP2354", "R235_A"),
    "usbd": ("ch32v203", "C203_REF", "C203_A"),
    "usbfs": ("ch32v203", "C203_REF", "C203_A"),
    "monica_lite_v2": ("ch32v203", "MONICA_LITE_V2", "C203_F8"),
    "monica_std_v2": ("ch32v203", "MONICA_STD_V2", "C203_F8"),
    "weact_n16r8": ("esp32s3", "ES3_WEACT_N16R8", "ES3_A"),
    "reserved_f401": ("stm32f401", "F401_REF", "F401_A"),
}
DEFAULTS = ("mai", "linnea", "monica", "otgfs1", "pico2", "usbd", "weact_n16r8")


def target_id(chip, legacy=False):
    return IDS[f"{'LEGACY_' if legacy else ''}BOOT_TARGET_ID_{chip.upper()}"]


def identity(preset, legacy=False):
    chip, board, layout = PRESETS[preset]
    prefix = "LEGACY_" if legacy else ""
    return target_id(chip, legacy), IDS[f"{prefix}BOOT_BOARD_ID_{board}"], IDS[f"{prefix}BOOT_LAYOUT_ID_{layout}"]


LEGACY_PIDS = {chip: IDS[f"LEGACY_BOOT_USB_PID_{chip.upper()}"] for chip, _, _ in
               (PRESETS[preset] for preset in DEFAULTS)}
BOOTLOADER_PIDS = (USB_PID, *LEGACY_PIDS.values())
TARGET_CHIPS = {target_id(chip, legacy): chip for chip in LEGACY_PIDS for legacy in (False, True)}


def wildcard(chip_id):
    chip = TARGET_CHIPS.get(chip_id)
    return None if chip is None else (target_id(chip) << 16) | 0xFFFF


def wildcard_sequence(board_id):
    return board_id is not None and board_id & 0xFFFF == 0xFFFF


def app_role(image, chip_id):
    """Identify a test marker or a valid updater header for this chip."""
    chip = TARGET_CHIPS.get(chip_id)
    if chip is None:
        return None
    numeric = target_id(chip)
    test = struct.pack("<3I", IDS["BOOT_APP_TEST_MAGIC"], IDS["BOOT_APP_TEST_VERSION"], numeric)
    off = image.find(test)
    while off >= 0:
        if off % 4 == 0:
            return "test_app"
        off = image.find(test, off + 1)
    prefix = struct.pack("<3I", IDS["BOOT_APP_UPDATER_MAGIC"], 2, numeric)
    off = image.find(prefix)
    while off >= 0:
        header = image[off:off + 116]
        if off % 4 == 0 and len(header) == 116 and zlib.crc32(header[:112] + bytes(4)) == struct.unpack_from("<I", header, 112)[0]:
            return "updater"
        off = image.find(prefix, off + 1)
    return None
