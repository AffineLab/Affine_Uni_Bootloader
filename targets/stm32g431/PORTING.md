# STM32G431 bootloader updater

Build `g431_bl_updater` explicitly in a build configured with
`AFFINE_BUILD_STM32G431=ON`. Install its BIN as an application at
`0x08006000` through Uni. The app slot is 92 KiB. The updater rewrites
`[0x08000000, 0x08006000)`. The settings page
`[0x0801D000, 0x0801E000)` and the two metadata pages are outside that
interval. See `targets/stm32g431/board_config.h:7-25`.

The default capsule carries the stamped bootloader from the same build.
In legacy fixture builds (`AFFINE_PER_CHIP_BOOTLOADER=OFF`),
`AFFINE_G431_BL_UPDATER_IMAGE` selects another stamped BIN.
`AFFINE_G431_UPDATER_CURRENT_BIN` optionally pins the exact old image.
Supply `AFFINE_G431_UPDATER_CURRENT_ELF` to check that pair against its
build layout. The default checks capsule CRC/SHA-256, committed metadata
bound to the running updater, and recognizable entry vectors. G431 has
one USB transport, so there is no transport comparison.

The first 2 KiB page contains the reset vectors, guard, NMI and stamp
at `0x080001D8`. Erase and program it first. Once it has been verified
the rest of the bootloader can be erased and programmed. At reset the
guard validates the body and starts ST system DFU on a failed check.
Power loss while the first page itself is being erased or written can
still require BOOT0 and the ROM loader. See
`targets/stm32g431/boot_guard_stm32g431.c:17-42,113-131` and
`tools/patch_boot_guard.py:69-80`.

The vendored STM32G4 HAL defines 2 KiB pages on G431 in
`Drivers/STM32G4xx_HAL_Driver/Inc/stm32g4xx_hal_flash.h:869-885` and uses
two ordered 32-bit stores per doubleword in
`Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_flash.c:725-739`.
Busy polling and the ECC/NMI handler run in SRAM. Each staging buffer is
256 bytes. Flash caches are disabled before programming and readback.
On success or an already-matching region the updater writes `0x424F4F54`
to `0x20007F00` and resets. A recognizable untouched image can also receive
the request after a refusal. After possible damage the updater halts with
interrupts disabled and services the watchdog.

## Migration to numeric IDs

Target `1` uses board and layout `0x00010001` on Mai.

The bootloader refuses installed applications with legacy IDs and waits for
a fresh install. Probe for the numeric IDs and reflash the application with
those IDs. Regenerate any signed manifest. The security state under the old
IDs is ignored. The next successful application install rebuilds it from a
rollback floor of zero. Signed installations lose the previous rollback
protection during this transition.

## Board test order

1. Confirm BOOT0 recovery and capture the settings page and identity.
2. Install the matching same-version updater twice. Expect bootloader
   re-entry and zero erase/program operations on the second run.
3. Install a distinguishable compatible stamp, verify it, and restore.
   Confirm that the settings page and metadata outside the boot region
   survived the rewrite.
4. Try a wrong identity, an unstamped replacement, and a mismatched strict
   reference. Expect pre-erase refusal.
5. On a recoverable board, cut power during first-page erase and programming,
   then during body erase and programming. Use BOOT0 if the first page is
   incomplete. Once the guard page is complete, an incomplete body should
   enter ST system DFU through the guard. Repeat with an inherited watchdog.

The cache and ECC behavior during interrupted doubleword programming,
same-bank flash stalls, watchdog margin and reset-to-USB need a board test.

## Provisioned G431 images

Provision the default per-chip factory BIN with
`--board mai`. The record immediately follows the aligned guard and is covered by its
stamp. Provisioning and the updater recompute the stamp before writing the
first page. The updater still writes the guard first, preserves the settings
page and uses BOOT0 for recovery if the guard page itself is incomplete.
The OTP record reader is disabled on G431.
