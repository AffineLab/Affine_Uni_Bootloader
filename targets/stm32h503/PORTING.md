# STM32H503 bootloader updater

## Migration to numeric IDs

Target `2` uses board and layout `0x00020001` on Linnea and `0x00020002`
on Keychip. Keychip still refuses application-based bootloader updates. Use
its signed production factory image and reinstall a signed application.

The bootloader refuses installed applications with legacy IDs and waits for
a fresh install. Probe for the numeric IDs and reflash the application with
those IDs. Regenerate any signed manifest. The security state under the old
IDs is ignored. The next successful application install rebuilds it from a
rollback floor of zero. Signed installations lose the previous rollback
protection during this transition.

## Provisioned images

Build `stm32h503_bl_updater` for Linnea. The record just after the vectors
at `0x08000260` selects the 88 KiB Linnea or 40 KiB Keychip app slot. Both
layouts share the app start and metadata location. The default-key image
supports Linnea only. Keychip factory provisioning requires the production
image with its reviewed keys. That image requires signed updates and
anti-rollback for signed applications, including on the Keychip layout.
The updater refuses an installed Keychip layout before erase because it
cannot verify that its capsule preserves the installed trust root.

The updater publishes entry last. A power cut after erasing the entry
sector and before rewriting it loses the record together with the entry.
Recover with BOOT0 and the ST system loader using the stamped factory BIN
for the board and its policy. OTP reads have no configured record source on H503.

## Legacy migration fixtures

`stm32h503_bl_updater.bin` is an application for the default Linnea layout.
`stm32h503_bl_updater_keychip.bin` uses the Keychip board/layout IDs and its
40 KiB app slot. Both replace the 24 KiB boot region through the existing
application-update path; no protocol command or bootloader binary is changed.

```sh
cmake -S . -B build-h503 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi-gcc.cmake \
  -DAFFINE_BUILD_STM32H503=ON -DAFFINE_PER_CHIP_BOOTLOADER=OFF
cmake --build build-h503 --target stm32h503_bl_updater
python tools/check_stm32h503_updater.py build-h503 linnea
```

For Keychip, use a separate directory with
`AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT=ON`, build target
`stm32h503_bl_updater_keychip`, and inspect with argument `keychip`. Flash the
updater as an app under the running bootloader's signing/encryption and
anti-rollback policy. Production keys are configured as for other app updates.

There is only one H503 USB transport; no USB-variant classifier is invented.
Valid Thumb entry, reserved vector slots and SRAM stack bounds establish a
structurally recognizable old boot region. Default versus Keychip is checked
through the distinct board and layout IDs in CRC-valid committed metadata,
which must describe this running updater's app address, length and CRC.
The capsule header and all embedded bytes are verified with CRC/SHA-256 before
erase. Metadata is firmware identity, not factory attestation, and structural
entry validation is not whole-code integrity verification of the old bootloader.

No historical bootloader files are needed by default. Optional
`AFFINE_H503_UPDATER_CURRENT_BIN` and `AFFINE_H503_UPDATER_CURRENT_ELF` add an
exact old-image size/CRC/SHA check. Both are required together; cross-layout
references fail at build time. CRC/SHA is integrity checking, not an independent
capsule authentication mechanism.

The app links at `0x08006000`. It leaves `0x20007F00..0x20007FFF` free for the
one-shot request and uses a 4 KiB stack below it. The complete 24 KiB capsule
stays in app flash, with a 256-byte aligned RAM staging buffer. Default and
Keychip slots are 88 KiB and 40 KiB respectively. Keychip's protected area at
`0x08010000..0x0801BFFF` and metadata at `0x0801C000` are never erased.

The boot region is three 8 KiB sectors in bank 1. The app starts in that same
64 KiB bank; the default slot also extends into bank 2, and Keychip ends at the
bank boundary. Programming uses four consecutive 32-bit stores per aligned
16-byte quadword, once per erased quadword, including all-FF payload units.
Erase readback is checked against FF. That blank-value expectation is explicit
in this adapter; a separate H503 reference-manual statement was not available
in the supplied subset. Quadword size and sequencing come from the vendored HAL.

All busy polling and its callees run in SRAM. Startup installs an SRAM vector
table; NMI and fatal handlers are also in SRAM. As in the bootloader, an ECC
double-error NMI clears ECCD, increments a counter and returns. Checked reads
reject the data when the counter changes. An ECC error during direct capsule
hashing is caught before erase; ECC during body readback halts the rewrite.
A permanent busy condition stays in SRAM polling with watchdog reload. Exact
same-bank stall/fault and cache behavior is not established from the supplied
SDK, so no instruction fetch from flash is required while busy. These paths
still require silicon qualification.

Sector 0 is erased first; body sectors are written and verified; the body is
rechecked before sector 0 is published last. A final whole-region CRC/SHA check
precedes success. The entire 24 KiB region is normalized, with explicit FF
padding. Only an exact full-region match takes the no-write path.

Updated and already-current outcomes write `0x424F4F54` at `0x20007F00` and reset,
so the bootloader stays up with USB. A pre-erase refusal with recognizable old
vectors likewise returns to the old bootloader. Unrecognizable entry code
halts without erasing. A failure after erase is attempted halts IRQ-off and
feeds an inherited watchdog. No GPIO status pin is assumed and no persistent
error protocol is added; USB presence alone does not identify the refusal code.

There is no boot guard. Power loss during any rewrite, especially first-sector
erase or final publication, may require **BOOT0 plus the ST system bootloader**.
The updater does not jump to ROM or change boot options, protection or OTP.
Neither H503 updater is hardware-qualified yet; reset-to-USB behavior, ECC,
watchdog timing and interrupted-write recovery remain unverified.

| Contract / implementation evidence | Source |
| --- | --- |
| 24 KiB boot, 88/40 KiB app, IDs, 8 KiB erase / 16 B write | `targets/stm32h503/board_config.h:8-42` |
| Request and VTOR/MSP handoff | `targets/stm32h503/boot_platform_stm32h503.c:15-17,216-245` |
| Configured 64 KiB banks / sector mapping | `targets/stm32h503/boot_platform_stm32h503.c:17-39`; vendored `third_party/stm32cube_h5/Drivers/CMSIS/Device/ST/STM32H5xx/Include/stm32h503xx.h:5398-5402` |
| Normal flash unlock, busy flags, quadword stores | Vendored HAL `Src/stm32h5xx_hal_flash.c:565-582,744-862` under `third_party/stm32cube_h5/Drivers/STM32H5xx_HAL_Driver` |
| Sector number / bank selection | Same HAL tree, `Src/stm32h5xx_hal_flash_ex.c:992-1022` |
| ECCD NMI handling | `targets/stm32h503/boot_platform_stm32h503.c:110-130`, `targets/stm32h503/blupdater/flash.c:17-37` |
| SRAM copy, vector installation and flash-busy closure | `targets/common/boot_updater_arm_startup.c`; `tools/check_stm32h503_updater.py` and `tools/check_arm_updater.py` |

## Updater board checks

Run separately on Linnea and Keychip, starting with a working bootloader and
accessible BOOT0 recovery:

1. Record the layout/identity and install the matching same-version updater.
   Expect bootloader USB to return and stay ready. Repeat to exercise the exact
   no-write path after any first-run tail normalization.
2. Install a compatible updater with distinguishable test behavior, verify that
   behavior, then restore the normal build with its matching updater.
3. Try the opposite-layout updater. A manifest/BEGIN carrying the opposite
   board/layout IDs must be rejected by the existing bootloader before launch.
   If the test payload is delivered under the running layout's IDs, the updater
   may launch but must refuse before erase and return to old USB. Also test
   valid-CRC mismatched metadata and a strict-reference mismatch in a controlled
   fixture: no erase, and old USB when the boot entry is recognizable.
4. Exercise corrupted capsule and partially programmed quadword/ECC readback in
   a controlled fixture. Pre-erase refusal should preserve old USB; an error
   after erase must halt. The latter requires BOOT0/system-loader recovery.
5. After proving recovery, cut power in sector-0 erase, each body sector and
   sector-0 publication. BOOT0 recovery may be needed at every point. Confirm
   Keychip's protected area and both metadata sectors remain intact after
   bootloader restoration; then reinstall a normal application.
6. Repeat successful, already-current and failure cases with a running watchdog.
   Verify reload margins, IRQ-off failure halt and no unwanted reset loop.
