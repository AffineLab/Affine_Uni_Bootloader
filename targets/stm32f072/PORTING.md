# STM32F072 bootloader updaters

Build `stm32f072_bl_updater_<board>_<transport>` explicitly. Configure with
`AFFINE_BUILD_STM32F072=ON`, `AFFINE_BOOT_F072_BOARD=monica` or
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
The release package uses the stamped BIN for installing or recovering Lite.

An updated or already-current image sets the boot request and resets.
Pre-erase refusal resets if entry is recognizable. Failure after flash
mutation halts with interrupts disabled and the watchdog serviced.

## Board test order

1. On Monica, confirm BOOT0 recovery. Run separately for USB, UART and dual.
   Test the matching updater twice, then install a distinguishable build
   and restore. Check the installed transport and the boot request.
2. Try the other transports and board ID, then a bad capsule or strict
   reference. Expect pre-erase refusal and the old transport on reset.
3. On Monica, cut power during body erase and while republishing entry.
   Restore through BOOT0 if needed. Check watchdog and handoff timing.
4. Test Monica Lite R1 last, for USB, UART and dual. Verify the existing
   guard is stamped and the guard enters system USB on a known failed
   body fixture. First exercise same-version and differing-stamp refusal.
   Test a body rewrite only with an independently verified equal first page
   and a fixture whose body matches that stamp. Cut power during later-page
   erase and programming. Recover via the unchanged guard's system USB
   path. Never cut power during an external first-page install.

The board test must establish typical and worst-case busy times, the inherited
watchdog margin, USB and UART behavior after reset, and Lite guard re-entry.
