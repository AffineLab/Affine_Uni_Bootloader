# STM32F072 bootloader updaters

## Migration to numeric IDs

Target `3` uses layout `0x00030001`, board `0x00030001` on Monica and board
`0x00030002` on Monica Lite R1. Install the Lite R1 migration app through the
old bootloader with the exact legacy IDs, then use ROM DFU for the first
numeric-ID installation. After DFU, install the regular application again.

The bootloader refuses installed applications with legacy IDs and waits for
a fresh install. Probe for the numeric IDs and reflash the application with
those IDs. Regenerate any signed manifest. The security state under the old
IDs is ignored. The next successful application install rebuilds it from a
rollback floor of zero. Signed installations lose the previous rollback
protection during this transition.

## Provisioned images

Build `stm32f072_bl_updater` with `AFFINE_BUILD_STM32F072=ON`. The per-chip
image supports both transports. The board record at `0x080007C0` selects USB,
UART (USART1 PA9/PA10), or dual at runtime. The factory profiles are
`monica` and `monica_lite_r1`, with the transport selected at provisioning.
Select `--request-gpio pb1-active-high` for wiring that holds PB1 high through
reset to request the bootloader. The factory profiles leave the input disabled.
Unprovisioned units enable USB and leave the UART pins alone. The OTP record
reader is disabled on F072.

The first page contains the immutable guard and the board record. The body
starts at `0x08000800`, with the CRC and its complement in a trailer at
`0x08005FF0`. The guard checks the trailer before remapping the body vectors.
Monica legacy migration verifies a stock image fingerprint as well as the
USB/USART vectors. USART2, ambiguous routes and unknown custom builds are
refused because the vectors do not identify the pin mux or request GPIO.
The initial Monica migration erases entry first and writes it last. A cut
in that interval loses the entry and any board record in its page. Use
BOOT0 and the ST ROM loader to install the stamped Monica factory BIN.

The per-chip loader and updater always use software restart on F072. A board
ID or a missing record cannot establish that NRST works. Factory provisioning
sets a guard profile word outside the record, rejects board-ID overrides for
Lite R1 and refuses to apply a Monica preset to a Lite-tagged guard. Updates
to either already-provisioned profile preserve the full guard page even if
the board name was programmed incorrectly. A mismatched page is refused.

## Monica Lite R1 migration

`stm32f072_lite_r1_migration.bin` is a one-time application for supported
stamped legacy Lite R1 guards. The guard's body-check failure enters ROM DFU
regardless of `AFFINE_BOOT_F072_ROM_LOADER_ESCAPE`. That option gates only
the RAM request. The migration app checks its committed Lite R1 metadata,
the legacy guard and reset code, and the current stamp. It erases only the
last page covered by the stamp when that erase will change the checksum.

1. Have the matching `bootloader_stm32f072_monica_lite_r1_<transport>.bin`
   or its production-policy counterpart ready. Install the migration BIN as
   an application through the legacy bootloader and run it with Uni
   `flash --run`. Use the existing installation's signing policy and its
   exact Lite R1 board and layout IDs.
2. Wait for the board to enumerate in ST ROM DFU. A refused migration leaves
   flash untouched. If the app stays halted, power-cycle and connect within
   the legacy bootloader window.
3. Select the ROM's internal-flash alternate and program only the 24 KiB
   BIN at `0x08000000`. In STM32CubeProgrammer use USB and the download
   address `0x08000000`. With dfu-util the equivalent for alternate 0 is
   `dfu-util -a 0 -s 0x08000000:leave -D bootloader_stm32f072_monica_lite_r1_dual.bin`.
   Select the file for the board's transport. Keep power stable while the
   first page is replaced. A whole-chip erase would discard the app and
   metadata outside the boot region.
4. Confirm the new board record and wait for Uni on the selected transport.
   The legacy migration app's metadata is no longer valid. Install the
   normal application with the numeric board and layout IDs.

Later updates use `stm32f072_bl_updater.bin`. They compare and keep the
complete first page, invalidate the old trailer before writing the body,
and publish the new trailer last. A torn body enters ROM DFU through the
preserved guard. Unrecognized legacy guard fingerprints require a separately
verified migration input or an existing ROM-entry path.

## Legacy migration fixtures

Build `stm32f072_bl_updater_<board>_<transport>` explicitly. Configure with
`AFFINE_PER_CHIP_BOOTLOADER=OFF`, `AFFINE_BUILD_STM32F072=ON`, `AFFINE_BOOT_F072_BOARD=monica` or
`monica_lite_r1`, and `AFFINE_BOOT_TRANSPORT=usb`, `uart` or `dual`.
Install the BIN as a 102 KiB slot application at `0x08006000`. Board and
layout come from committed metadata. The running transport is classified
from USB IRQ 31 and USART IRQs 27 and 28, compared with the default handler.
Unknown or mismatched transport is refused before erase. See
`targets/stm32f072/transport_uart.c:18-25`,
`targets/stm32f072/usb.c:7`, and
`third_party/stm32cube_f0/Core/Startup/startup_stm32f072cbtx.s:168-183`.
Optional strict mode uses matching `AFFINE_F072_UPDATER_CURRENT_BIN` and
`AFFINE_F072_UPDATER_CURRENT_ELF` inputs.

Cortex-M0 fetches vectors through the SRAM remap. The jump copies all
48 vectors to `0x20000000`, and the updater starts its data at
`0x200000C0` and installs its own fault vectors there. The request word at
`0x20003F00` stays reserved. See `boot_platform_stm32f072.c:15-16,162-194`
and `STM32F072CBTX_APP.ld:1-17`. The vendored F0 HAL defines a 2 KiB page
and halfword programming in `Drivers/STM32F0xx_HAL_Driver/Inc/stm32f0xx_hal_flash_ex.h:150`
and `Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_flash.c:601-613`.
Both clock paths leave HSI enabled for flash operations
(`targets/stm32f072/main.c:143-188`). Flash reads stall until erase or
programming completes, so busy polling and its fault path stay in SRAM.
[STM32F0 reference manual, RM0091 §3.2.2](https://www.st.com/web/en/resource/technical/document/reference_manual/DM00031936.pdf#page=59)

Monica erases entry first and publishes it after verifying the body.
Use BOOT0 and the ROM loader to recover a torn bootloader. Monica Lite R1
has neither BOOT0 access nor SWD. Its only recovery path is the first-page
guard, which starts ST system USB when the body fails its stamp check.
The updater compares the complete first page and preserves it across every
erase and halfword write. A differing first page, including a changed body
length or checksum in the stamp, makes the updater refuse before erase.
This limits Lite updates to images compatible with the installed recovery
page. A software update of that page cannot preserve this recovery contract
on this board. Build tooling emits `bootloader_stm32f072_stamped.bin`
separately from the existing BIN. See `boot_guard_stm32f072.c:24-43,98-123`
and `STM32F072CBTX_BOOTLOADER_GUARDED.ld`.
The stamped legacy BIN is a migration fixture. Use the provisioned BIN for
factory installation or recovery after migration.

An updated or already-current image sets the boot request and resets.
Pre-erase refusal resets if entry is recognizable. Failure after flash
mutation halts with interrupts disabled and the watchdog serviced.

## Board test order

1. On Monica, confirm BOOT0 recovery. Run separately for USB, UART and dual.
   Test the per-chip updater twice, then install a distinguishable build
   and restore. Check the installed transport and the boot request.
2. Try the other transports and board ID, then a bad capsule or strict
   reference. Expect pre-erase refusal and the old transport on reset.
3. On Monica, cut power during body erase and while republishing entry.
   Restore through BOOT0 if needed. Check watchdog and handoff timing.
4. Test Monica Lite R1 last, for USB, UART and dual. Use the migration app on
   a supported stamped legacy image, confirm ROM DFU and install the matching
   provisioned BIN. Check that the installed migration app returns to the
   bootloader. Exercise a same-version update, a differing-first-page refusal,
   and a body update with the same first page. Recover torn later-page writes
   via the guard's ROM DFU path. Keep power stable during first-page installation.

The board test must establish typical and worst-case busy times, the inherited
watchdog margin, USB and UART behavior after reset, and Lite guard re-entry.
