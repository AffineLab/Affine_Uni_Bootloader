"""Registry and USB discovery checks with fake ports only."""

from types import SimpleNamespace
import struct
from unittest.mock import patch

import boot_test
from boot_ids import IDS, LEGACY_PIDS, USB_PID, USB_VID, app_role, identity, target_id, wildcard


def check_ids():
    new, board, _ = identity("monica")
    old = identity("monica", True)[0]
    ports = [SimpleNamespace(pid=pid, vid=USB_VID, serial_number="demo")
             for pid in (USB_PID, *LEGACY_PIDS.values())]
    assert all(boot_test.port_matches(port, USB_VID, boot_test.matching_bootloader_pids(None), "demo")
               for port in ports)
    assert {p.pid for p in ports if boot_test.port_matches(p, USB_VID, boot_test.matching_bootloader_pids(new), None)} == {
        USB_PID, LEGACY_PIDS["stm32f072"]}
    assert LEGACY_PIDS["stm32f072"] in boot_test.matching_bootloader_pids(target_id("ch32v203"))
    assert boot_test.same_chip(new, old) and not boot_test.same_chip(new, target_id("stm32h503"))
    scoped = wildcard(new)
    assert boot_test.flash_board_id(new, board, scoped, boot_test.BOOT_CAP_BOARD_RECORD) == scoped
    assert boot_test.flash_board_id(old, identity("monica", True)[1], scoped, 0) == identity("monica", True)[1]
    marker = struct.pack("<3I", IDS["BOOT_APP_TEST_MAGIC"], IDS["BOOT_APP_TEST_VERSION"], new)
    assert app_role(marker, new) == "test_app" and app_role(marker, target_id("ch32v203")) is None
    boot_test.check_wildcard_role(marker, new, scoped)
    for target, content, request in ((new, marker, 0xffffffff), (new, bytes(12), scoped),
                                     (target_id("rp2350"), marker, wildcard(target_id("rp2350")))):
        try:
            boot_test.check_wildcard_role(content, target, request)
        except RuntimeError:
            continue
        raise AssertionError("accepted an invalid wildcard request")

    pico = target_id("rp2350")
    devices = {"new-monica": new, "new-pico": pico, "legacy-f8": target_id("ch32v203", True)}
    visible = [SimpleNamespace(device=name, vid=USB_VID, pid=pid, serial_number=None)
               for name, pid in zip(devices, (USB_PID, USB_PID, LEGACY_PIDS["stm32f072"]))]
    expected_pids = boot_test.matching_bootloader_pids(pico)
    with patch.object(boot_test, "list_ports", SimpleNamespace(comports=lambda: visible)), \
            patch.object(boot_test, "require_pyserial"), \
            patch.object(boot_test, "probe_chip", side_effect=lambda name, expected: boot_test.same_chip(
                expected, devices[name])) as probe, patch("builtins.print") as output:
        assert boot_test.wait_for_usb_port(USB_VID, expected_pids, None, 1, "bootloader", pico).device == "new-pico"
        boot_test.wait_after_reboot(USB_VID, expected_pids, 0x52A5, None, 0, pico)
        assert "new-pico" in output.call_args.args[0]
        expected = target_id("ch32v203")
        assert boot_test.wait_for_usb_port(USB_VID, boot_test.matching_bootloader_pids(expected), None, 1,
                                           "bootloader", expected).device == "legacy-f8"
        assert probe.call_count == 7
