# AT32F405 xC bring-up

This target uses the external Artery AT32F402/405 firmware library v2.1.5,
commit `5dd9d55a2ce9ffa8fe0cb2652ac142920f2094a3`:

```sh
cmake -S . -B build-a405 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi-gcc.cmake \
  -DAFFINE_BUILD_AT32F405=ON \
  -DAFFINE_AT32_SDK_DIR=/path/to/AT32F402_405_Firmware_Library \
  -DAFFINE_BOOT_AT32_USB=otgfs1
ninja -C build-a405 bootloader_at32f405
```

For legacy fixtures, set `AFFINE_PER_CHIP_BOOTLOADER=OFF` and use a separate
build directory with `AFFINE_BOOT_AT32_USB=otghs` for the
on-chip HS PHY. The SDK remains outside the repository and is not modified.
CMake checks its files, version macros and (for Git checkouts) commit.
`tools/fetch_at32_sdk.sh <build-directory>/at32-sdk` performs CI's shallow,
SHA-pinned fetch. A supplied `AFFINE_AT32_SDK_DIR` is read without fetching.

## Migration to numeric IDs

The bootloader refuses installed applications with legacy IDs and waits for
a fresh install. Probe for the numeric IDs and reflash the application with
those IDs. Regenerate any signed manifest. The security state under the old
IDs is ignored. The next successful application install rebuilds it from a
rollback floor of zero. Signed installations lose the previous rollback
protection during this transition.

## Hardware decisions and SDK evidence

All paths below are relative to the pinned SDK. No reference manual was
available for this port; these are SDK-derived values, not hardware measurements.

| Value used | SDK source |
| --- | --- |
| Cortex-M4F, hard-float `fpv4-sp-d16`; xC selection `AT32F405CCT7` | `libraries/cmsis/cm4/device_support/at32f402_405.h`: device selection, `__CORTEX_M`, `__FPU_PRESENT` |
| Flash `0x08000000`, 256 KiB; SRAM `0x20000000`, 102 KiB, end `0x20019800` | `libraries/cmsis/cm4/device_support/startup/gcc/linker/AT32F405xC_FLASH.ld`: MEMORY and `_estack` |
| Erase sector 2048 bytes on xC (128 sectors) | `project/at_start_f405/examples/flash/flash_write_read/src/flash.c`: `AT32F402_405xC` / `SECTOR_SIZE` |
| Program 32-bit words, alignment 4 | `libraries/drivers/src/at32f402_405_flash.c`: `flash_word_program()`; halfword and byte operations also exist |
| No flash ECC counter, return 0 | `libraries/drivers/inc/at32f402_405_flash.h`: FLASH flags/register definitions; `flash_operation_status_get()` in the driver reports busy/program/protection errors without ECC |
| Independent WDT reload `0xAAAA`; bootloader does not start WDT | `libraries/drivers/inc/at32f402_405_wdt.h`: `WDT_CMD_RELOAD`; corresponding driver `wdt_counter_reload()` |
| FS: HICK48 for USB with USB SOF trimming; core/AHB/APB2 216 MHz, APB1 108 MHz via HICK8 * 108 / 4 | `project/at_start_f405/examples/acc/calibration/src/at32f402_405_clock.c`; `libraries/drivers/src/at32f402_405_crm.c`: HICK selection and PLL functions |
| FS ACC thresholds 7980 / 8000 / 8020, HICKTRIM mode | `project/at_start_f405/examples/usb_device/virtual_comport/src/main.c`: `usb_clock48m_select(USB_CLK_HICK)` |
| HS: HEXT 12 MHz required; PLL * 72 / 4 gives core 216 MHz, PLLU / 18 gives USB 48 MHz, PHY input HEXT / 1 | `project/at_start_f405/examples/usb_device/virtual_comport/inc/at32f402_405_conf.h` and `src/at32f402_405_clock.c`; `libraries/drivers/inc/at32f402_405_crm.h`: `CRM_USB_PHY12_CLOCK_HEXT_DIV_1` is the only PHY12 selection |
| LDO 1.3 V, six flash wait cycles for 216 MHz | Both clock examples above |
| FS1 = OTG1, IRQ OTGFS1; HS = OTG2, IRQ OTGHS, dedicated on-chip PHY | `project/at_start_f405/examples/usb_device/two_otg_device_demo/inc/usb_conf.h` and `src/main.c`; `middlewares/usb_drivers/src/usbd_core.c`: HS PHY detection/init |
| CDC bulk FS 64 bytes, HS 512 bytes; EP IN 0x81, OUT 0x01, notification 0x82 | `middlewares/usbd_class/cdc/cdc_class.h`; speed-dependent endpoint opening in `cdc_class.c` |
| FS FIFO 1280 bytes; HS FIFO 4096 bytes available; allocations in words | `project/at_start_f405/examples/usb_device/virtual_comport/inc/usb_conf.h` |
| USB data pins owned by USB; ignore VBUS/ID, no low-power USB or DMA | GPIO setup and `USB_VBUS_IGNORE` in the USB examples |
| FS-only unused HS PHY power workaround | `libraries/cmsis/cm4/device_support/system_at32f402_405.c`: `reduce_power_consumption()` and its PLL/HEXT precondition (FAQ0148) |

The layout uses the SDK's 102 KiB SRAM map. SRAM parity does not change it:
an erased user system data byte leaves parity off (`USD_RAM_PRT_CHK_DISABLE`
is bit 0x80 set), and the SDK's `sram/sram_parity_check` example, which turns
parity on, still maps 102 KiB. `flash_ssb_status_get()` reads the setting.

## Layout and identities

- Boot: `0x08000000`–`0x08005FFF` (24 KiB), enforced by the linker.
- App: `0x08006000`–`0x0803EFFF` (228 KiB).
- Metadata: two independent 2 KiB sectors at `0x0803F000` and `0x0803F800`.
- Boot request: word `0x424F4F54` at `0x20019700` (SRAM end minus `0x100`);
  the linker reserves the last `0x100` bytes from the bootloader's RAM.
- Target `4` uses board and layout `0x00040001`, board revision 1, and USB
  VID:PID `AFF1:52BF`. OTGFS1 and OTGHS share these identities.

The adapter uses the SDK's device stack and CDC endpoint definitions with
Affine-authored descriptors and CDC callbacks. RX is packet-based with OUT
NAKing until the main loop consumes the data; the existing core reassembles
frames up to 532 bytes. TX keeps each core frame alive through completion,
including a terminating ZLP for an exact multiple of the negotiated packet
size. Control requests are bounded before passing buffers to the SDK.

Jump follows the G431 sequence: mask interrupts, disconnect/reset USB and
ACC, reset clocks, stop SysTick, disable/clear NVIC interrupts, set VTOR,
then call `boot_jump_with_stack()`. The board uses its ROM loader for recovery
if the bootloader entry is interrupted.

## Board test checklist (not performed)

1. Confirm the part is an AT32F405 xC, supplies and USB wiring match the SDK, and the HS build has a 12 MHz HEXT oscillator
   and the required OTGHS_R connection. Keep SWD/recovery access available.
2. Flash only the selected bootloader at `0x08000000`. With no committed
   application, verify CDC enumeration as `AFF1:52BF`. Inspect FS/HS speed
   and endpoint sizes, including an FS host/hub with the HS build.
3. Run `py tools/boot_test.py COMx probe`, then `diag`. Confirm target,
   board, layout, 4-byte programming, 2 KiB erase units and metadata addresses.
4. Link an application at `0x08006000`, with stack below `0x20019700`, and
   reserve the boot request word in the application's linker script too.
   Flash a small unsigned image, verify it, then test signed, encrypted and
   anti-rollback flows with reviewed test keys. Do not use development keys
   for production releases.
5. Check short/final chunks, USB-packet boundary crossings, exact 64/512-byte
   transfers, the largest 532-byte frame, retries and unplug/reconnect. Check
   diagnostic queue drops/overflows and repeat over both USB ports.
6. Verify both metadata copies and preservation of the bootloader region.
   Interrupt power during app erase/write and metadata commit; confirm an
   invalid image stays in the bootloader and a surviving valid copy is used.
7. Confirm one-second automatic boot, explicit run, application interrupt
   handling after the jump, USB reinitialization, reset, and entry via
   `0x424F4F54` at `0x20019700`. Repeat with an already-running WDT, using a
   timeout long enough for erase and signature verification.
8. Repeat cold starts and USB attach/detach across expected supply and
   temperature conditions to validate HICK/SOF trimming. Confirm HS operation
   on the intended cable/host and board PHY wiring.

Host fakes test the adapter's descriptors, FS/HS packet buffering, full-size
frames, ZLP completion, reset/suspend and control bounds. They do not execute
SDK code, initialize clocks or demonstrate USB or flash hardware behavior.

## Bootloader updater

`at32f405_bl_updater_otgfs1.bin` and `at32f405_bl_updater_otghs.bin` are
applications that replace the bootloader through its existing app-update path.
Build the matching target explicitly in the bootloader's build directory:

```sh
cmake --build build-a405 --target at32f405_bl_updater_otgfs1
python tools/check_at32f405_updater.py build-a405 otgfs1
```

Use the `otghs` target and inspector argument in a separate HS build. Flash the
updater as an application through the currently running bootloader, with the
same signing/encryption policy as other applications. The updater does not
provide USB itself. A completed update, or an already-current region, requests
and resets into the bootloader with USB. Flash the real application afterwards.

Before erasing, the updater checks its capsule CRC/SHA-256, committed metadata
IDs and the metadata size/CRC of the running updater. It classifies the current
bootloader using the SDK NMI/default vector and IRQ slots 67 and 77 (vector
indices 83 and 93). Exactly one USB handler must differ from the default. Wrong
IDs or USB variant are refused; a pre-erase refusal returns to the untouched
old bootloader when its vectors are classifiable. Unknown conventions and
invalid vectors halt without erasing. This structural check is not a hash or
signature check of the old executable body.

By default no historical bootloader BIN/ELF is needed. Optional
`AFFINE_AT32_UPDATER_CURRENT_BIN` and `AFFINE_AT32_UPDATER_CURRENT_ELF` add an
exact old-image size/CRC/SHA restriction. Both must be supplied together and
must have matching IDs and USB variant. A full-region already-current match
still returns without erasing. CRC/SHA integrity does not authenticate the
capsule independently of the existing application's update policy.

The app links at `0x08006000`, reserves `0x20019700..0x200197FF` for the
one-shot request, and has a 4 KiB stack below it. Boot vectors/MSP follow the
normal Cortex-M handoff. The complete 24 KiB capsule stays in app flash; only
256-byte units are staged in RAM. Erase is 2 KiB and programming is one 4-byte
word at a time. Erase readback is checked against FF. Erase/program polling,
its callees, exception handlers and the active vector table are in SRAM.
No whole-image SRAM copy is used. The inspector checks the RAM call closure.
The physical same-bank read-while-write/stall behavior is not established by
the supplied SDK, so no flash instruction fetch is needed while busy.

There is no guard: sector 0 is erased first; all body sectors are written and
verified, then rechecked; sector 0 is written last. The whole 24 KiB region is
verified afterwards. A failure after erase is attempted halts with interrupts
off and feeds an inherited watchdog. A permanently busy controller stays in
its SRAM polling loop with watchdog reload, rather than returning to flash.
Unused capsule bytes are explicitly programmed FF; programmed words are never
revisited before erase.

Power loss during sector 0 erase or its final publication can leave partial
entry code. Power loss anywhere during rewriting may require **BOOT0 plus the
Artery ROM loader**. This board has been flashed through ROM DFU with dfu-util.
The updater does not jump to ROM, change boot configuration or write option
bytes. Physical recovery access is required before testing interrupted writes.
Timing, power-cut recovery, both USB variants and watchdog margins are not yet
validated on hardware for these updater apps.

| Contract / implementation evidence | Source |
| --- | --- |
| App/metadata bounds and request reservation | `targets/at32f405/board_config.h:7-28`; `boot_platform_at32f405.c:103-126` |
| 2 KiB xC erase sectors; erased halfword FFFF | SDK `project/at_start_f405/examples/flash/flash_write_read/src/flash.c:32-36,104-108` |
| Normal unlock, sector erase and word program sequences | SDK `libraries/drivers/src/at32f402_405_flash.c:150-185,272-285` |
| USB IRQ numbers and default aliases | SDK `libraries/cmsis/cm4/device_support/at32f402_405.h:262,271`; `startup/gcc/startup_at32f402_405.s:437-465` relative to that device directory |
| SRAM busy code, blank/readback checks, watchdog reload | `targets/at32f405/blupdater/flash.c`, `targets/common/boot_updater_arm_startup.c` |
| Entry-first invalidation / entry-last publication | `targets/common/boot_updater.c:123-157` |

### Updater board checks

Run on each wiring/peripheral combination, starting with a known working
bootloader and available BOOT0 recovery:

1. Save the bootloader identity/status, then install the matching same-version
   updater. Expect USB to return and the bootloader to stay ready. A first run
   may normalize the unused boot tail to FF; a repeat should perform no writes.
2. Install an updater carrying a visibly distinguishable compatible test build.
   Expect the changed behavior after USB returns. Restore the normal build with
   its updater and confirm the original behavior.
3. Install the opposite USB-variant updater. Expect refusal and the original
   USB bootloader to return. Test a strict-reference mismatch the same way.
4. Test wrong board/layout metadata or a damaged capsule in a controlled fixture.
   Expect no erase and old USB when its vectors remain classifiable. Invalid
   boot vectors instead leave the updater halted; use BOOT0 recovery if it
   cannot be re-entered normally.
5. Only after recovery has been proven, cut power during first-sector erase,
   body programming and first-sector publication. Expect BOOT0/ROM DFU recovery
   may be needed in every case. Restore the bootloader through ROM, then repeat
   normal update and application installation.
6. With an already-running watchdog, repeat normal and interrupted/error cases.
   Successful runs must return to USB; failure halts must keep feeding it.

## Provisioned AT32F405 images

Build `at32f405_bl_updater` for the default per-chip image. The record at
`0x080001E0` immediately follows the vectors and selects OTGFS1 with HICK or
OTGHS with the 12 MHz crystal and on-chip PHY. Factory profiles are `otgfs1`
and `otghs`. With an absent or rejected record, the loader enables both USB
cores on the common PLLU clock if the supported HEXT source becomes ready.
The two ports have independent decoders and reply queues. If the SDK's
bounded readiness check times out, only OTGFS1 runs on HICK. Readiness
does not measure crystal frequency. OTGHS recovery requires the supported
12 MHz source, and this path still needs hardware validation.

Legacy migration detects the controller from the two IRQ vectors. A power
cut after erasing the entry sector and before rewriting it loses both the
entry and its record. Recover with BOOT0 and the Artery ROM loader using the
stamped factory BIN for the actual controller. The OTP reader is disabled.
